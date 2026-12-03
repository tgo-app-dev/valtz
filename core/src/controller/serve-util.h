// The server's small helpers, shared by serve.cc (the listener, MCP)
// and serve-provider.cc (chat, media). A private header.

#ifndef VALTZ_CONTROLLER_SERVE_UTIL_H
#define VALTZ_CONTROLLER_SERVE_UTIL_H

#include "valtz/base/json.h"
#include "valtz/base/result.h"
#include "valtz/base/text.h"
#include "valtz/serve/http.h"
#include "valtz/serve/wire.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace valtz::serve_detail {

namespace fs = std::filesystem;

constexpr std::size_t kKeptDone = 512;
constexpr std::size_t kKeptRaw = 1024;
// Conversations whose contexts the helper keeps at once: a harness's
// main one and its side requests (a title, a "new topic?"), each its own.
constexpr std::size_t kKeptKeys = 3;
// The reply's budget where a request names none, and at most.
constexpr int kReplyTokens = 32768;

inline std::int64_t
unix_now()
{
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

inline std::string
random_hex(std::size_t bytes)
{
  std::string s;
  for (std::size_t i = 0; i < bytes; ++i) {
    s += std::format("{:02x}", arc4random_uniform(256));
  }
  return s;
}

inline Json
read_owned(const fs::path& f)
{
  std::ifstream in(f);
  const Json j = in ? Json::parse(in, nullptr, false) : Json();
  return j.is_object() ? j : Json::object();
}

// Written for its owner alone: it holds the token.
inline Status
write_owned(const fs::path& f, const Json& j)
{
  std::error_code ec;
  fs::create_directories(f.parent_path(), ec);
  const fs::path tmp = f.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << to_text(j, 2) << "\n";
    if (!out) {
      return make_error(Code::Io, std::format("cannot write {}",
                                              tmp.string()));
    }
  }
  ::chmod(tmp.c_str(), 0600);
  fs::rename(tmp, f, ec);
  if (ec) {
    return make_error(Code::Io, std::format("cannot write {}", f.string()));
  }
  return ok_status();
}

inline void
send_json(serve::HttpResponder& r, int status, const Json& j,
          serve::Headers extra = {})
{
  extra.emplace("Access-Control-Allow-Origin", "*");
  r.send(status, "application/json", to_text(j), extra);
}

// An error in the API's shape: OpenAI's unless the request is
// Anthropic's.
inline void
send_error(serve::HttpResponder& r, std::string_view api, int status,
           std::string_view type, const std::string& message,
           std::string_view code = {})
{
  send_json(r, status, serve::api_error(api, type, message, code));
}

inline int
status_of(Code c)
{
  switch (c) {
  case Code::InvalidArgument: return 400;
  case Code::NotFound: return 404;
  case Code::Busy: return 409;
  case Code::Unsupported: return 422;
  case Code::OutOfMemory: return 503;
  case Code::Cancelled: return 400;
  default: return 500;
  }
}

inline std::string_view
type_of(Code c)
{
  switch (c) {
  case Code::InvalidArgument:
  case Code::Unsupported: return "invalid_request_error";
  case Code::NotFound: return "not_found_error";
  case Code::Busy:
  case Code::OutOfMemory: return "overloaded_error";
  default: return "api_error";
  }
}

inline void
send_failure(serve::HttpResponder& r, std::string_view api, const Error& e)
{
  send_error(r, api, status_of(e.code), type_of(e.code), e.message);
}

// A name compared loosely: letters and digits alone, lower case.
inline std::string
squash(std::string_view s)
{
  std::string o;
  for (char c : s) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
  }
  return o;
}

inline std::string
mime_ext(std::string_view mime)
{
  if (mime.find("png") != std::string_view::npos) return "png";
  if (mime.find("jpeg") != std::string_view::npos ||
      mime.find("jpg") != std::string_view::npos) return "jpg";
  if (mime.find("webp") != std::string_view::npos) return "webp";
  if (mime.find("gif") != std::string_view::npos) return "gif";
  if (mime.find("heic") != std::string_view::npos) return "heic";
  if (mime.find("wav") != std::string_view::npos) return "wav";
  if (mime.find("mpeg") != std::string_view::npos ||
      mime.find("mp3") != std::string_view::npos) return "mp3";
  if (mime.find("mp4") != std::string_view::npos) return "mp4";
  if (mime.find("m4a") != std::string_view::npos ||
      mime.find("aac") != std::string_view::npos) return "m4a";
  if (mime.find("flac") != std::string_view::npos) return "flac";
  if (mime.find("quicktime") != std::string_view::npos) return "mov";
  return "bin";
}

inline std::string
ext_mime(const fs::path& p)
{
  std::string e = p.extension().string();
  for (auto& c : e) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  if (e == ".png") return "image/png";
  if (e == ".jpg" || e == ".jpeg") return "image/jpeg";
  if (e == ".wav") return "audio/wav";
  if (e == ".m4a") return "audio/mp4";
  if (e == ".mp4") return "video/mp4";
  if (e == ".mov") return "video/quicktime";
  if (e == ".txt" || e == ".md") return "text/plain; charset=utf-8";
  return "application/octet-stream";
}

inline Result<std::string>
read_file(const fs::path& p)
{
  std::ifstream in(p, std::ios::binary);
  if (!in) {
    return make_error(Code::NotFound, std::format("cannot read {}",
                                                  p.filename().string()));
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

inline std::string
b64(std::string_view bytes)
{
  return base64(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()));
}

// "1024x1536" into its sides (0 0: "auto" or none).
inline std::pair<int, int>
size_of(const std::string& s)
{
  const std::size_t x = s.find_first_of("xX*");
  if (x == std::string::npos) {
    return {0, 0};
  }
  return {std::atoi(s.substr(0, x).c_str()),
          std::atoi(s.substr(x + 1).c_str())};
}

// A JSON body, or a form's fields as one (OpenAI's uploads).
struct Body {
  Json                          json = Json::object();
  std::vector<serve::FormPart>  parts;
  bool                          form = false;
};

inline Result<Body>
body_of(const serve::HttpRequest& req)
{
  Body b;
  const std::string ct = req.header("content-type");
  if (ct.find("multipart/") != std::string::npos) {
    VALTZ_ASSIGN(b.parts, serve::parse_multipart(ct, req.body));
    b.form = true;
    for (const auto& p : b.parts) {
      if (p.filename.empty()) {
        b.json[p.name] = p.data;
      }
    }
    return b;
  }
  if (req.body.empty()) {
    return b;
  }
  b.json = Json::parse(req.body, nullptr, false);
  if (b.json.is_discarded() || !b.json.is_object()) {
    return make_error(Code::InvalidArgument, "the body is not a JSON "
                                             "object");
  }
  return b;
}

// A form field or JSON field as text, a number as its text.
inline std::string
field(const Body& b, const char* k, std::string fallback = {})
{
  if (!b.json.contains(k)) {
    return fallback;
  }
  const Json& v = b.json[k];
  if (v.is_string()) {
    return v.get<std::string>();
  }
  if (v.is_number()) {
    return to_text(v);
  }
  return fallback;
}

inline double
number(const Body& b, const char* k, double fallback)
{
  const std::string s = field(b, k);
  if (s.empty()) {
    return fallback;
  }
  char* end = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  return end == s.c_str() ? fallback : v;
}


}  // namespace valtz::serve_detail

#endif
