#include "valtz/serve/http.h"

#include "valtz/base/log.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <format>
#include <list>
#include <mutex>
#include <thread>

namespace valtz::serve {

namespace {

std::string
lower(std::string_view s)
{
  std::string o(s);
  for (auto& c : o) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return o;
}

std::string_view
trim(std::string_view s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' ||
                        s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

// Every byte of `data` sent; false when the peer is gone. Never SIGPIPE.
bool
send_all(int fd, std::string_view data)
{
  while (!data.empty()) {
    const ssize_t n = ::send(fd, data.data(), data.size(), 0);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN) {
        pollfd p{fd, POLLOUT, 0};
        if (::poll(&p, 1, 30000) <= 0) {
          return false;
        }
        continue;
      }
      return false;
    }
    data.remove_prefix(static_cast<std::size_t>(n));
  }
  return true;
}

void
no_sigpipe(int fd)
{
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

// A connection's bytes read with a deadline: what is left past what a
// request took is the next one's.
class Reader {
public:
  Reader(int fd, int idle_ms) : _fd(fd), _idle(idle_ms) {}

  // More bytes into the buffer; false at the end, on an error or idle.
  bool
  more(const std::atomic<bool>& stop)
  {
    char b[64 * 1024];
    for (int waited = 0; !stop.load();) {
      pollfd p{_fd, POLLIN, 0};
      const int r = ::poll(&p, 1, 200);
      if (r < 0 && errno == EINTR) {
        continue;
      }
      if (r < 0) {
        return false;
      }
      if (r == 0) {
        waited += 200;
        if (waited >= _idle) {
          return false;
        }
        continue;
      }
      const ssize_t n = ::recv(_fd, b, sizeof b, 0);
      if (n < 0 && errno == EINTR) {
        continue;
      }
      if (n <= 0) {
        return false;
      }
      buf.append(b, static_cast<std::size_t>(n));
      return true;
    }
    return false;
  }

  std::string buf;

private:
  int _fd;
  int _idle;
};

// The header block's lines into a request (or a reply's headers).
void
parse_headers(std::string_view block, Headers& out)
{
  std::size_t at = 0;
  while (at < block.size()) {
    std::size_t e = block.find("\r\n", at);
    if (e == std::string_view::npos) {
      e = block.size();
    }
    const std::string_view line = block.substr(at, e - at);
    at = e + 2;
    const std::size_t c = line.find(':');
    if (c == std::string_view::npos) {
      continue;
    }
    std::string k = lower(trim(line.substr(0, c)));
    std::string v(trim(line.substr(c + 1)));
    auto [it, fresh] = out.emplace(k, v);
    if (!fresh) {
      it->second += ", " + v;
    }
  }
}

// A chunked body read from `r` (its buffer at the body's start): the
// body, the buffer left with what follows. False: cut short, too long.
bool
read_chunked(Reader& r, const std::atomic<bool>& stop, std::size_t limit,
             std::string& body,
             const std::function<bool(std::string_view)>& on_piece = {})
{
  for (;;) {
    std::size_t e;
    while ((e = r.buf.find("\r\n")) == std::string::npos) {
      if (!r.more(stop)) {
        return false;
      }
    }
    const std::size_t size =
        std::strtoull(r.buf.substr(0, e).c_str(), nullptr, 16);
    r.buf.erase(0, e + 2);
    if (size == 0) {
      // Trailers, to the blank line.
      for (;;) {
        while ((e = r.buf.find("\r\n")) == std::string::npos) {
          if (!r.more(stop)) {
            return true;  // a stream ended without its last CRLF
          }
        }
        const bool blank = e == 0;
        r.buf.erase(0, e + 2);
        if (blank) {
          return true;
        }
      }
    }
    if (!on_piece && body.size() + size > limit) {
      return false;
    }
    while (r.buf.size() < size + 2) {
      if (!r.more(stop)) {
        return false;
      }
    }
    if (on_piece) {
      if (!on_piece(std::string_view(r.buf).substr(0, size))) {
        return true;
      }
    } else {
      body.append(r.buf, 0, size);
    }
    r.buf.erase(0, size + 2);
  }
}

}  // namespace

std::string
percent_decode(std::string_view s)
{
  std::string o;
  o.reserve(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() &&
        std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      o += static_cast<char>(
          std::strtol(std::string(s.substr(i + 1, 2)).c_str(), nullptr, 16));
      i += 2;
    } else if (s[i] == '+') {
      o += ' ';
    } else {
      o += s[i];
    }
  }
  return o;
}

std::string
HttpRequest::header(std::string_view name) const
{
  const auto it = headers.find(lower(name));
  return it == headers.end() ? std::string() : it->second;
}

std::string
HttpRequest::param(std::string_view name) const
{
  std::size_t at = 0;
  while (at <= query.size()) {
    std::size_t e = query.find('&', at);
    if (e == std::string::npos) {
      e = query.size();
    }
    const std::string_view kv = std::string_view(query).substr(at, e - at);
    const std::size_t eq = kv.find('=');
    if (percent_decode(kv.substr(0, eq)) == name) {
      return eq == std::string_view::npos ? std::string()
                                          : percent_decode(kv.substr(eq + 1));
    }
    at = e + 1;
  }
  return {};
}

std::string_view
status_text(int status)
{
  switch (status) {
  case 100: return "Continue";
  case 200: return "OK";
  case 201: return "Created";
  case 202: return "Accepted";
  case 204: return "No Content";
  case 400: return "Bad Request";
  case 401: return "Unauthorized";
  case 403: return "Forbidden";
  case 404: return "Not Found";
  case 405: return "Method Not Allowed";
  case 409: return "Conflict";
  case 413: return "Payload Too Large";
  case 422: return "Unprocessable Entity";
  case 429: return "Too Many Requests";
  case 500: return "Internal Server Error";
  case 501: return "Not Implemented";
  case 503: return "Service Unavailable";
  default: return "Status";
  }
}

// ---- the server ------------------------------------------------------------

struct HttpServer::Impl {
  std::vector<int>       listeners;
  int                    port = 0;
  HttpHandler            handler;
  HttpLimits             limits;
  std::atomic<bool>      stop{false};
  std::thread            acceptor;
  std::mutex             mu;
  struct Conn {
    int         fd = -1;
    std::thread thread;
    bool        done = false;
  };
  std::list<Conn>        conns;

  void accept_loop();
  void serve(int fd, std::string peer, Conn* self);
  // Finished connections' threads joined.
  void reap();
};

namespace {

class Responder final : public HttpResponder {
public:
  Responder(int fd, bool head, bool keep)
    : _fd(fd), _head(head), _keep(keep) {}

  void
  send(int status, std::string_view type, std::string body,
       const Headers& extra = {}) override
  {
    if (_sent) {
      return;
    }
    _sent = true;
    std::string h = std::format("HTTP/1.1 {} {}\r\n", status,
                                status_text(status));
    if (!type.empty()) {
      h += std::format("Content-Type: {}\r\n", type);
    }
    h += std::format("Content-Length: {}\r\n", body.size());
    for (const auto& [k, v] : extra) {
      h += k + ": " + v + "\r\n";
    }
    h += _keep ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    h += "\r\n";
    _ok = send_all(_fd, h) && (_head || send_all(_fd, body));
  }

  void
  begin(int status, std::string_view type,
        const Headers& extra = {}) override
  {
    if (_sent) {
      return;
    }
    _sent = true;
    _streaming = true;
    std::string h = std::format("HTTP/1.1 {} {}\r\n", status,
                                status_text(status));
    if (!type.empty()) {
      h += std::format("Content-Type: {}\r\n", type);
    }
    h += "Transfer-Encoding: chunked\r\nCache-Control: no-cache\r\n";
    for (const auto& [k, v] : extra) {
      h += k + ": " + v + "\r\n";
    }
    h += _keep ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    h += "\r\n";
    _ok = send_all(_fd, h);
  }

  bool
  write(std::string_view piece) override
  {
    if (!_streaming || !_ok) {
      return false;
    }
    if (piece.empty()) {
      return true;
    }
    std::string c = std::format("{:x}\r\n", piece.size());
    c.append(piece);
    c += "\r\n";
    _ok = send_all(_fd, c);
    return _ok;
  }

  void
  end() override
  {
    if (_streaming && _ok && !_ended) {
      _ended = true;
      _ok = send_all(_fd, "0\r\n\r\n");
    }
  }

  bool
  gone() override
  {
    if (!_ok) {
      return true;
    }
    pollfd p{_fd, POLLIN, 0};
    if (::poll(&p, 1, 0) <= 0) {
      return false;
    }
    if (p.revents & (POLLHUP | POLLERR)) {
      return true;
    }
    char c;
    const ssize_t n = ::recv(_fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
    return n == 0;
  }

  bool sent() const { return _sent; }
  bool ok() const { return _ok; }
  bool streaming_unfinished() const { return _streaming && !_ended; }

private:
  int  _fd;
  bool _head;
  bool _keep;
  bool _sent = false;
  bool _streaming = false;
  bool _ended = false;
  bool _ok = true;
};

}  // namespace

void
HttpServer::Impl::reap()
{
  std::list<Conn> done;
  {
    std::lock_guard lk(mu);
    for (auto it = conns.begin(); it != conns.end();) {
      if (it->done) {
        auto next = std::next(it);
        done.splice(done.end(), conns, it);
        it = next;
      } else {
        ++it;
      }
    }
  }
  for (auto& c : done) {
    if (c.thread.joinable()) {
      c.thread.join();
    }
  }
}

void
HttpServer::Impl::accept_loop()
{
  std::vector<pollfd> ps;
  for (int fd : listeners) {
    ps.push_back({fd, POLLIN, 0});
  }
  while (!stop.load()) {
    const int r = ::poll(ps.data(), ps.size(), 250);
    reap();
    if (r <= 0) {
      continue;
    }
    for (auto& p : ps) {
      if (!(p.revents & POLLIN)) {
        continue;
      }
      sockaddr_storage a{};
      socklen_t len = sizeof a;
      const int fd = ::accept(p.fd, reinterpret_cast<sockaddr*>(&a), &len);
      if (fd < 0) {
        continue;
      }
      // Blocking, whatever the listener is: reads wait in poll().
      ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);
      no_sigpipe(fd);
      char host[NI_MAXHOST] = {};
      ::getnameinfo(reinterpret_cast<sockaddr*>(&a), len, host, sizeof host,
                    nullptr, 0, NI_NUMERICHOST);
      std::lock_guard lk(mu);
      conns.emplace_back();
      Conn* c = &conns.back();
      c->fd = fd;
      c->thread = std::thread([this, fd, peer = std::string(host), c] {
        serve(fd, peer, c);
      });
    }
  }
}

void
HttpServer::Impl::serve(int fd, std::string peer, Conn* self)
{
  Reader r(fd, limits.idle_ms);
  for (bool keep = true; keep && !stop.load();) {
    std::size_t end;
    while ((end = r.buf.find("\r\n\r\n")) == std::string::npos) {
      if (r.buf.size() > limits.max_header_bytes || !r.more(stop)) {
        end = std::string::npos;
        break;
      }
    }
    if (end == std::string::npos) {
      break;
    }
    HttpRequest req;
    req.peer = peer;
    {
      const std::string_view head = std::string_view(r.buf).substr(0, end);
      const std::size_t le = head.find("\r\n");
      const std::string_view line = head.substr(0, le);
      const std::size_t s1 = line.find(' ');
      const std::size_t s2 = line.rfind(' ');
      if (s1 == std::string_view::npos || s2 <= s1) {
        break;
      }
      req.method = std::string(line.substr(0, s1));
      req.target = std::string(line.substr(s1 + 1, s2 - s1 - 1));
      const bool http10 = line.substr(s2 + 1) == "HTTP/1.0";
      if (le != std::string_view::npos) {
        parse_headers(head.substr(le + 2), req.headers);
      }
      const std::string conn = lower(req.header("connection"));
      keep = http10 ? conn == "keep-alive" : conn != "close";
    }
    r.buf.erase(0, end + 4);
    const std::size_t q = req.target.find('?');
    req.path = percent_decode(req.target.substr(0, q));
    if (q != std::string::npos) {
      req.query = req.target.substr(q + 1);
    }
    // The body: its length, or chunked; `Expect: 100-continue` first.
    const std::string te = lower(req.header("transfer-encoding"));
    const std::string cl = req.header("content-length");
    const std::size_t want = cl.empty() ? 0 : std::strtoull(cl.c_str(),
                                                            nullptr, 10);
    if ((want > 0 || te.find("chunked") != std::string::npos) &&
        lower(req.header("expect")) == "100-continue") {
      if (want > limits.max_body_bytes) {
        Responder too(fd, false, false);
        too.send(413, "text/plain", "too large\n");
        break;
      }
      if (!send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n")) {
        break;
      }
    }
    bool body_ok = true;
    if (te.find("chunked") != std::string::npos) {
      body_ok = read_chunked(r, stop, limits.max_body_bytes, req.body);
    } else if (want > 0) {
      if (want > limits.max_body_bytes) {
        Responder too(fd, false, false);
        too.send(413, "text/plain", "too large\n");
        break;
      }
      while (r.buf.size() < want) {
        if (!r.more(stop)) {
          body_ok = false;
          break;
        }
      }
      if (body_ok) {
        req.body = r.buf.substr(0, want);
        r.buf.erase(0, want);
      }
    }
    if (!body_ok) {
      break;
    }
    Responder resp(fd, req.method == "HEAD", keep);
    try {
      handler(req, resp);
    } catch (const std::exception& e) {
      VALTZ_LOG_WARN("serve", "{} {}: {}", req.method, req.path, e.what());
      if (!resp.sent()) {
        resp.send(500, "text/plain", std::string(e.what()) + "\n");
      }
    }
    if (!resp.sent()) {
      resp.send(204, "", "");
    }
    resp.end();
    if (!resp.ok()) {
      break;
    }
  }
  ::shutdown(fd, SHUT_RDWR);
  ::close(fd);
  std::lock_guard lk(mu);
  self->fd = -1;
  self->done = true;
}

HttpServer::HttpServer(std::unique_ptr<Impl> i) : _impl(std::move(i)) {}

HttpServer::~HttpServer()
{
  stop();
}

int
HttpServer::port() const
{
  return _impl->port;
}

void
HttpServer::stop()
{
  if (!_impl || _impl->stop.exchange(true)) {
    return;
  }
  if (_impl->acceptor.joinable()) {
    _impl->acceptor.join();
  }
  for (int fd : _impl->listeners) {
    ::close(fd);
  }
  {
    std::lock_guard lk(_impl->mu);
    for (auto& c : _impl->conns) {
      if (c.fd >= 0) {
        ::shutdown(c.fd, SHUT_RDWR);
      }
    }
  }
  for (;;) {
    std::list<Impl::Conn> all;
    {
      std::lock_guard lk(_impl->mu);
      all.splice(all.end(), _impl->conns);
    }
    if (all.empty()) {
      break;
    }
    for (auto& c : all) {
      if (c.thread.joinable()) {
        c.thread.join();
      }
    }
  }
}

namespace {

Result<int>
listen_on(int family, const std::string& host, int port)
{
  const int fd = ::socket(family, SOCK_STREAM, 0);
  if (fd < 0) {
    return make_error(Code::Io, std::format("socket: {}",
                                            std::strerror(errno)));
  }
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  int rc = -1;
  if (family == AF_INET) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<std::uint16_t>(port));
    ::inet_pton(AF_INET, host.c_str(), &a.sin_addr);
    rc = ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
  } else {
    int v6only = host == "::" ? 0 : 1;
    ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof v6only);
    sockaddr_in6 a{};
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(static_cast<std::uint16_t>(port));
    ::inet_pton(AF_INET6, host.c_str(), &a.sin6_addr);
    rc = ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
  }
  if (rc != 0 || ::listen(fd, 64) != 0) {
    const int err = errno;
    ::close(fd);
    return make_error(err == EADDRINUSE ? Code::Busy : Code::Io,
                      std::format("port {} on {}: {}", port, host,
                                  std::strerror(err)));
  }
  return fd;
}

int
bound_port(int fd)
{
  sockaddr_storage a{};
  socklen_t len = sizeof a;
  ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
  if (a.ss_family == AF_INET6) {
    return ntohs(reinterpret_cast<sockaddr_in6*>(&a)->sin6_port);
  }
  return ntohs(reinterpret_cast<sockaddr_in*>(&a)->sin_port);
}

}  // namespace

Result<std::unique_ptr<HttpServer>>
HttpServer::listen(std::string host, int port, HttpHandler handler,
                   HttpLimits limits)
{
  auto impl = std::make_unique<Impl>();
  impl->handler = std::move(handler);
  impl->limits = limits;
  if (host == "0.0.0.0" || host == "::") {
    // One dual-stack socket: every interface, IPv4 and IPv6.
    VALTZ_ASSIGN(const int fd, listen_on(AF_INET6, "::", port));
    impl->listeners.push_back(fd);
  } else {
    // This Mac alone: 127.0.0.1, and ::1 at the same port where it can
    // (a client resolving "localhost" to ::1 first).
    VALTZ_ASSIGN(const int fd, listen_on(AF_INET, "127.0.0.1", port));
    impl->listeners.push_back(fd);
    if (auto six = listen_on(AF_INET6, "::1", bound_port(fd)); six.ok()) {
      impl->listeners.push_back(*six);
    }
  }
  impl->port = bound_port(impl->listeners.front());
  for (int fd : impl->listeners) {
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
  }
  Impl* raw = impl.get();
  impl->acceptor = std::thread([raw] { raw->accept_loop(); });
  return std::unique_ptr<HttpServer>(new HttpServer(std::move(impl)));
}

// ---- the client ------------------------------------------------------------

Result<HttpReply>
http_call(const std::string& host, int port, const std::string& method,
          const std::string& target, const Headers& headers,
          std::string_view body,
          const std::function<bool(std::string_view)>& on_body,
          int timeout_ms)
{
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints,
                    &res) != 0 ||
      res == nullptr) {
    return make_error(Code::NotFound, std::format("no address for {}",
                                                  host));
  }
  int fd = -1;
  for (addrinfo* a = res; a != nullptr; a = a->ai_next) {
    fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) {
      continue;
    }
    if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
      break;
    }
    ::close(fd);
    fd = -1;
  }
  ::freeaddrinfo(res);
  if (fd < 0) {
    return make_error(Code::Network,
                      std::format("cannot connect to {}:{}: {}", host, port,
                                  std::strerror(errno)));
  }
  no_sigpipe(fd);
  struct Closer {
    int fd;
    ~Closer() { ::close(fd); }
  } closer{fd};
  std::string req = std::format("{} {} HTTP/1.1\r\nHost: {}:{}\r\n", method,
                                target, host, port);
  for (const auto& [k, v] : headers) {
    req += k + ": " + v + "\r\n";
  }
  req += std::format("Content-Length: {}\r\nConnection: close\r\n\r\n",
                     body.size());
  if (!send_all(fd, req) || !send_all(fd, body)) {
    return make_error(Code::Io, "the request could not be sent");
  }
  const std::atomic<bool> never{false};
  Reader r(fd, timeout_ms);
  std::size_t end;
  HttpReply out;
  for (;;) {
    while ((end = r.buf.find("\r\n\r\n")) == std::string::npos) {
      if (!r.more(never)) {
        return make_error(Code::Io, "no answer");
      }
    }
    // An interim answer (100 Continue): the real one follows.
    if (r.buf.starts_with("HTTP/1.1 1") || r.buf.starts_with("HTTP/1.0 1")) {
      r.buf.erase(0, end + 4);
      continue;
    }
    break;
  }
  {
    const std::string_view head = std::string_view(r.buf).substr(0, end);
    const std::size_t le = head.find("\r\n");
    const std::string_view line = head.substr(0, le);
    const std::size_t s1 = line.find(' ');
    out.status = s1 == std::string_view::npos
                     ? 0
                     : std::atoi(std::string(line.substr(s1 + 1, 3)).c_str());
    if (le != std::string_view::npos) {
      parse_headers(head.substr(le + 2), out.headers);
    }
  }
  r.buf.erase(0, end + 4);
  const auto te = out.headers.find("transfer-encoding");
  if (te != out.headers.end() &&
      lower(te->second).find("chunked") != std::string::npos) {
    if (!read_chunked(r, never, std::size_t(-1), out.body, on_body)) {
      return make_error(Code::Io, "the answer was cut short");
    }
    return out;
  }
  const auto cl = out.headers.find("content-length");
  if (cl != out.headers.end()) {
    const std::size_t want = std::strtoull(cl->second.c_str(), nullptr, 10);
    while (r.buf.size() < want) {
      if (!r.more(never)) {
        return make_error(Code::Io, "the answer was cut short");
      }
    }
    r.buf.resize(want);
  } else {
    while (r.more(never)) {
    }
  }
  if (on_body) {
    on_body(r.buf);
  } else {
    out.body = std::move(r.buf);
  }
  return out;
}

// ---- multipart -------------------------------------------------------------

Result<std::vector<FormPart>>
parse_multipart(std::string_view content_type, std::string_view body)
{
  std::string boundary;
  {
    const std::string ct = lower(content_type);
    const std::size_t b = ct.find("boundary=");
    if (ct.find("multipart/") == std::string::npos ||
        b == std::string::npos) {
      return make_error(Code::InvalidArgument, "not a multipart form");
    }
    // The boundary as sent (its case kept).
    boundary = std::string(content_type.substr(b + 9));
    const std::size_t semi = boundary.find(';');
    if (semi != std::string::npos) {
      boundary.resize(semi);
    }
    if (boundary.size() >= 2 && boundary.front() == '"') {
      boundary = boundary.substr(1, boundary.size() - 2);
    }
  }
  const std::string delim = "--" + boundary;
  std::vector<FormPart> parts;
  std::size_t at = body.find(delim);
  while (at != std::string_view::npos) {
    at += delim.size();
    if (body.substr(at, 2) == "--") {
      break;
    }
    if (body.substr(at, 2) == "\r\n") {
      at += 2;
    }
    const std::size_t he = body.find("\r\n\r\n", at);
    if (he == std::string_view::npos) {
      break;
    }
    Headers h;
    parse_headers(body.substr(at, he - at), h);
    const std::size_t data = he + 4;
    const std::size_t next = body.find("\r\n" + delim, data);
    if (next == std::string_view::npos) {
      return make_error(Code::InvalidArgument, "a form part is cut short");
    }
    FormPart p;
    p.data = std::string(body.substr(data, next - data));
    p.content_type = h.count("content-type") ? h["content-type"] : "";
    const std::string cd = h.count("content-disposition")
                               ? h["content-disposition"]
                               : "";
    auto attr = [&](std::string_view key) {
      // name="..." -- not filename's "name" inside it.
      std::size_t k = 0;
      while ((k = cd.find(key, k)) != std::string::npos) {
        if (k == 0 || cd[k - 1] == ' ' || cd[k - 1] == ';') {
          std::size_t v = k + key.size();
          if (v < cd.size() && cd[v] == '"') {
            const std::size_t e = cd.find('"', v + 1);
            return cd.substr(v + 1, e == std::string::npos ? std::string::npos
                                                          : e - v - 1);
          }
          const std::size_t e = cd.find(';', v);
          return std::string(trim(cd.substr(v, e == std::string::npos
                                                   ? std::string::npos
                                                   : e - v)));
        }
        k += key.size();
      }
      return std::string();
    };
    p.name = attr("name=");
    p.filename = attr("filename=");
    parts.push_back(std::move(p));
    at = next + 2;
  }
  return parts;
}

const FormPart*
form_field(const std::vector<FormPart>& parts, std::string_view name)
{
  for (const auto& p : parts) {
    if (p.name == name) {
      return &p;
    }
  }
  return nullptr;
}

}  // namespace valtz::serve
