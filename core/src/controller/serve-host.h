// The controller's SERVER (DESIGN §9e): Valtz as an MCP server an
// external agent operates it through, and as an inference provider a
// harness thinks on -- one HTTP listener (serve/http.h), its routes,
// the MCP clients' sessions (each an external session of the agent host),
// the provider's chat turns on this Mac's helpers and its media made on
// Valtz's models.
//
// A private header: serve.cc alone.

#ifndef VALTZ_CONTROLLER_SERVE_HOST_H
#define VALTZ_CONTROLLER_SERVE_HOST_H

#include "valtz/controller/controller.h"
#include "valtz/serve/http.h"
#include "valtz/serve/settings.h"
#include "valtz/serve/wire.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace valtz {

class Controller::ServeHost {
public:
  explicit ServeHost(Controller& c);
  ~ServeHost();

  Json settings() const;
  Status set_settings(const Json&);
  Json state() const;
  Result<std::string> new_token();
  void front_project(ProjectId);
  // Started as the settings say (the app's launch); `overrides` laid on
  // them for this run alone (valtzctl serve run).
  Status open(const Json& overrides);
  void close();
  void start_from_settings();
  // A job's event (Controller::post_): the server's own jobs waited for,
  // its clips' progress followed.
  void on_event(const std::string& kind, JobId job, const Json& data);
  void shutdown();

private:
  // ---- the listener
  // What runs: the saved settings with this run's overrides.
  serve::ServeSettings effective_() const;
  // Listening as they say -- started, moved, or stopped.
  Status apply_();
  void handle_(const serve::HttpRequest&, serve::HttpResponder&);
  bool authorized_(const serve::HttpRequest&) const;

  // ---- MCP (DESIGN §9e)
  struct Mcp {
    std::string id;
    std::string client;
    std::string agent;          // its external agent session; "" none yet
    ProjectId   project;
    std::chrono::steady_clock::time_point last;
    std::mutex  mu;
    std::map<std::string, std::shared_ptr<std::atomic<bool>>> calls;
  };
  class McpSession;
  void mcp_(const serve::HttpRequest&, serve::HttpResponder&);
  std::shared_ptr<Mcp> mcp_find_(const std::string& id);
  void mcp_end_(const std::shared_ptr<Mcp>&);
  // The project an MCP client works on: the window in front's, else the
  // server's own.
  Result<ProjectId> mcp_project_();

  // ---- the provider (DESIGN §9e)
  void models_(const serve::HttpRequest&, serve::HttpResponder&);
  void chat_(const serve::HttpRequest&, serve::HttpResponder&,
             std::string_view api);
  void count_tokens_(const serve::HttpRequest&, serve::HttpResponder&);
  // GET / DELETE /v1/responses/{id}: a stored response (the Responses
  // API's `store`).
  void response_(const serve::HttpRequest&, serve::HttpResponder&);
  // The chat model a request's name resolves to (a helper here).
  Result<const models::ModelEntry*> chat_model_(const std::string& asked);
  std::vector<serve::ListedModel> listed_() const;
  // A request's pictures written where the helper reads them.
  serve::SaveImage saver_();

  // ---- media (DESIGN §9e)
  void images_(const serve::HttpRequest&, serve::HttpResponder&, bool edit);
  void speech_(const serve::HttpRequest&, serve::HttpResponder&);
  void music_(const serve::HttpRequest&, serve::HttpResponder&);
  void transcribe_(const serve::HttpRequest&, serve::HttpResponder&);
  void videos_(const serve::HttpRequest&, serve::HttpResponder&);
  void file_(const serve::HttpRequest&, serve::HttpResponder&);
  // Where what the media endpoints make goes (ServeSettings::results).
  Result<ProjectId> results_project_();
  // The server's own project, opened (made the first time).
  Result<ProjectId> server_project_();
  // An upload made an asset of `pid` (copied in).
  Result<AssetId> import_(ProjectId, std::string_view bytes,
                          const std::string& ext);
  // A job of the server's waited for to its end: the asset it made.
  // Stopped (cancelled) when the client goes, where `resp` is given.
  Result<AssetId> made_(JobId, serve::HttpResponder* resp);
  // An asset written in `format` (export_formats) into the server's
  // files: its path.
  Result<std::filesystem::path> exported_(ProjectId, AssetId,
                                          const std::string& format,
                                          serve::HttpResponder* resp);
  // A file served at a capability URL ("/v1/files/<random>"): its path
  // under the server's, without the token.
  std::string capability_(const std::filesystem::path&);
  std::filesystem::path dir_() const;   // <support>/serve

  Controller&                    _c;
  mutable std::mutex             _mu;
  serve::ServeSettings           _saved;
  Json                           _overrides = Json::object();
  std::unique_ptr<serve::HttpServer> _http;
  int                            _port = 0;
  bool                           _lan = false;
  std::string                    _error;
  ProjectId                      _front;
  std::optional<ProjectId>       _server_project;
  std::atomic<bool>              _stop{false};
  // It LISTENS in this process: the app's (ControllerConfig::serve), or
  // once opened (valtzctl serve run). Elsewhere -- valtzctl serve set --
  // a change is saved alone, for the app to listen as it says.
  bool                           _live = false;
  std::atomic<std::uint64_t>     _requests{0};
  std::string                    _last_client;
  std::map<std::string, std::shared_ptr<Mcp>> _mcp;

  // The jobs waited for: their terminal events, kept a while for one
  // asked after it ended.
  struct Done {
    std::string kind;
    Json        data;
  };
  mutable std::mutex             _jobs_mu;
  std::condition_variable        _jobs_cv;
  std::map<JobId, Done>          _done;
  std::deque<JobId>              _done_order;

  // Each reply's words as the helper wrote them (agent::Message::raw),
  // by what the harness sends back of it: the context kept matched.
  std::mutex                     _raw_mu;
  std::map<std::string, std::string> _raw;
  std::deque<std::string>        _raw_order;
  // The conversations' contexts kept, most recent last.
  std::deque<std::string>        _keys;
  // RESPONSES stored (the Responses API's `store`): each one's
  // conversation -- without its system messages, which a request's
  // `instructions` give afresh -- for a later previous_response_id, and
  // the response object for GET.
  struct Stored {
    std::vector<agent::Message> messages;
    Json                        object;
  };
  std::map<std::string, Stored>  _responses;
  std::deque<std::string>        _responses_order;

  // Clips asked of /v1/videos.
  struct Video {
    std::string  id;
    std::string  model;
    std::string  prompt;
    std::string  size;
    double       seconds = 0;
    std::int64_t created = 0;
    std::string  status = "queued";   // queued | in_progress | completed
                                      // | failed
    double       progress = 0;
    std::string  error;
    ProjectId    project;
    JobId        job;
    std::optional<AssetId>  asset;
    std::filesystem::path   mp4;
  };
  std::map<std::string, std::shared_ptr<Video>> _videos;
  // Capability URLs' files.
  std::map<std::string, std::filesystem::path> _files;
  // Clips followed to their end, then written as MP4: joined at
  // shutdown.
  std::mutex                     _bg_mu;
  std::vector<std::thread>       _bg;
  // A job's end waited for: its terminal event's data.
  Result<Json> ended_(JobId, serve::HttpResponder* resp);
};

}  // namespace valtz

#endif
