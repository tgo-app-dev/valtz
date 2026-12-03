// A small HTTP/1.1 SERVER (and client) for Valtz as a server (DESIGN
// §9e): what an external agent's MCP client and a harness's inference
// calls reach Valtz through. Plain sockets -- no TLS: it listens on this
// Mac's loopback, or, asked, the local network, and every request but a
// capability URL's carries the server's bearer token (serve/settings.h).
//
// Why our own, and this small: the requests are JSON (and an upload's
// multipart), the answers JSON, bytes, or a STREAM -- server-sent events
// a model's words at a time, chunked. A thread a connection, keep-alive,
// `Expect: 100-continue` answered (curl asks it of any body past 1 KB),
// a chunked request body read. The client half is the stdio bridge's
// (valtzctl mcp) and the tests'.

#ifndef VALTZ_SERVE_HTTP_H
#define VALTZ_SERVE_HTTP_H

#include "valtz/base/result.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::serve {

// Header names are kept lower-case.
using Headers = std::map<std::string, std::string>;

struct HttpRequest {
  std::string method;   // GET, POST, ...
  std::string target;   // as sent: path and query
  std::string path;     // the target's path, percent-decoded
  std::string query;    // after '?', as sent
  Headers     headers;
  std::string body;
  std::string peer;     // the client's address

  // A header's value ("" none); `name` in any case.
  std::string header(std::string_view name) const;
  // A query parameter, percent-decoded ("" none).
  std::string param(std::string_view name) const;
};

// One request's answer: sent whole, or STREAMED (chunked) a piece at a
// time. A responder is used from the handler's thread alone.
class HttpResponder {
public:
  virtual ~HttpResponder() = default;
  virtual void send(int status, std::string_view content_type,
                    std::string body, const Headers& extra = {}) = 0;
  // A chunked answer begun; then write() pieces, end().
  virtual void begin(int status, std::string_view content_type,
                     const Headers& extra = {}) = 0;
  // False once the client has gone.
  virtual bool write(std::string_view piece) = 0;
  virtual void end() = 0;
  // Has the client gone (closed its end)? Polled by a long answer, which
  // then stops its work.
  virtual bool gone() = 0;
};

using HttpHandler = std::function<void(const HttpRequest&, HttpResponder&)>;

struct HttpLimits {
  std::size_t max_header_bytes = 64 * 1024;
  // An upload's: a picture to edit, a sound to transcribe, a clip.
  std::size_t max_body_bytes = std::size_t(2) << 30;
  int         idle_ms = 120000;  // a kept-alive connection let go
};

class HttpServer {
public:
  // Listening on `host` ("127.0.0.1" -- with "::1" beside it -- or "0.0.0.0"
  // for every interface, IPv4 and IPv6), `port` (0: one the system
  // picks). Refused: the port taken.
  static Result<std::unique_ptr<HttpServer>> listen(std::string host,
                                                    int port, HttpHandler,
                                                    HttpLimits = {});
  ~HttpServer();
  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;

  int port() const;
  // Stops listening, closes every connection, waits for their threads.
  void stop();

  struct Impl;

private:
  explicit HttpServer(std::unique_ptr<Impl>);
  std::unique_ptr<Impl> _impl;
};

// The reason phrase of a status ("OK", "Not Found").
std::string_view status_text(int status);

// ---- the client ----------------------------------------------------------

struct HttpReply {
  int         status = 0;
  Headers     headers;
  std::string body;   // empty when streamed to on_body
};

// One request to `host`:`port`. The answer's body to `on_body` a piece
// at a time as it comes, where given (a stream: return false to stop),
// else whole in the reply. `timeout_ms`: no byte for that long, failed.
Result<HttpReply> http_call(const std::string& host, int port,
                            const std::string& method,
                            const std::string& target,
                            const Headers& headers, std::string_view body,
                            const std::function<bool(std::string_view)>&
                                on_body = {},
                            int timeout_ms = 600000);

// ---- multipart/form-data (an upload's: OpenAI's audio and image APIs) --

struct FormPart {
  std::string name;
  std::string filename;      // "" a plain field
  std::string content_type;
  std::string data;
};
// The parts of a multipart body; its boundary from `content_type`.
Result<std::vector<FormPart>> parse_multipart(std::string_view content_type,
                                              std::string_view body);
// A form's field (the first part of that name), or nullptr.
const FormPart* form_field(const std::vector<FormPart>&,
                           std::string_view name);

std::string percent_decode(std::string_view);

}  // namespace valtz::serve

#endif
