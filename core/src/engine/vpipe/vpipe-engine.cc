// The in-process libvpipe engine.
//
// ONE vpipe Session for the life of the app. That is not a convenience:
// vpipe's model manager -- weight sharing, the wired pool, the memory
// plan that decides whether a DiT streams -- is per Session, so an LLM
// and a DiT in two sessions would each size the machine as if the other
// did not exist.
//
// Jobs run in three LANES, each a queue and a control thread taking its
// jobs one at a time. The WORK lane runs every graph that loads a model
// and a quantize: one at a time, as vpipe's own worker pool does the
// parallel work inside a graph -- serializing those graphs is the memory
// policy for now (on a 16 GB Mac a DiT and a 9B LLM do not both fit).
// Its queue is the app's TASK QUEUE (DESIGN §3a): in the order asked,
// but a chat -- someone waiting at the prompt -- goes before the work
// still queued. The EXPORT lane runs exports (2026-10-13): a decoder and
// an encoder, no model, so an export no longer waits for a generation
// queued before it -- it runs beside it, exports in their own order. The
// DOWNLOAD lane runs model fetches: the network and the disk, no model
// loaded, so a download no longer holds up a generation (nor one a
// download). Each lane waits for its own graph
// (SessionIntf::wait_pipeline): waiting for every pipeline, a lane never
// saw its own end while another ran, and could find another's unloaded
// under it.
//
// They share the session's progress list and log. A download's reports
// are named by its files, an export writer's kExportReport, a stage's by
// what it does (job-progress.h); a fetch's errors name ModelFetchStage,
// an export's stages its ids (kExportStage), and an error while one lane
// alone runs is that lane's.
//
// Data crosses through the valtz-vpipe PLUGIN (vpipe-plugin/), which
// vpipe loads into this process from the session config: its
// `valtz-sink` stages hand every beat over in place, read here by one
// SinkReader thread per sink (host-exchange.h). Without the plugin the
// engine cannot see a single result, so a plugin that does not load
// makes the engine unavailable, with the reason in the log.

#include "valtz/models/hardware.h"
#include "valtz/engine/engine.h"

#include "valtz/assist/transcript.h"
#include "valtz/assist/video-summary.h"
#include "valtz/base/log.h"
#include "valtz/base/text.h"
#include "valtz/base/url-fetch.h"
#include "valtz/base/version.h"
#include "valtz/fleet/model-share.h"
#include "valtz/models/model-check.h"
#include "valtz/cache/cache-store.h"
#include "valtz/media/beats.h"
#include "valtz/media/cutout.h"
#include "valtz/media/shots.h"
#include "valtz/media/exif.h"
#include "valtz/media/frame-read.h"
#include "valtz/media/layers.h"
#include "valtz/media/mesh3d.h"
#include "valtz/media/model-input.h"
#include "valtz/media/movie.h"
#include "valtz/media/pdf.h"
#include "valtz/media/probe.h"
#include "valtz/media/refmod.h"
#include "valtz/media/sound.h"
#include "valtz/media/stamp.h"
#include "engine/vpipe/checkpoint-reader.h"
#include "engine/vpipe/encoding-cache.h"
#include "engine/vpipe/flex-json.h"
#include "engine/vpipe/flops-hold.h"
#include "engine/vpipe/graph-builder.h"
#include "engine/vpipe/guide-clean.h"
#include "engine/vpipe/host-exchange.h"
#include "engine/vpipe/job-progress.h"
#include "engine/vpipe/moving-cloud.h"
#include "engine/vpipe/photo-views.h"

#include "valtz-vpipe/exchange.h"

#include "common/perf-flops.h"
#include "generative-models/far-memory.h"
#include "generative-models/tensor-parallel.h"
#include "plugin/plugin-abi.h"
#include "plugin/plugin-context.h"
#include "stages/model-catalog.h"
#include "stages/model-source.h"
#include "vpipe/system-monitor.h"
#include "vpipe/vpipe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <dlfcn.h>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

// A standard lens for a picture whose camera recorded none, for a model
// that guesses none (DA3 Mono / Metric): 55 degrees across its long side.
static constexpr double kStandardLensDeg = 55;

namespace valtz::engine {

namespace {

namespace fs = std::filesystem;

struct Queued {
  JobSpec spec;
  JobSink sink;
};

// The FLOP/s reading (throughput()): an average over two seconds, which
// stands past the newest credit as long as FlopsHold says (flops-hold.h:
// three seconds, longer while a job's blocks retire further apart). The
// peak looks back an hour at most (the meter's ring holds minutes).
constexpr std::uint64_t kFlopsWindowNs = 2'000'000'000;
constexpr std::size_t   kFlopsScanWindows = 1800;

// A queue of jobs and the control thread that runs them, one at a time.
struct Lane {
  explicit Lane(const char* n) : name(n) {}
  const char*         name;
  std::thread         worker;
  std::deque<Queued>  queue;     // under the engine's _mu
  JobId               running;   // under _mu
  std::atomic<bool>   busy{false};
  std::atomic<bool>   cancel{false};
  // The first error vpipe logged while its graph ran (under _err_mu):
  // the log listener writes it, on whichever thread reports.
  std::string         run_error;
  // The first line in which a stage GAVE UP -- an error, or a warning
  // ending "; skipping": vpipe's stages drop the beat they refuse with
  // a warning, and nothing after them runs. A job that wrote no file
  // names it (a Ref2VA reference too short to read ended a clip's graph
  // in 4.5 s as "see the log", 2026-11-07).
  std::string         run_refusal;
};

class VpipeEngine final : public Engine {
public:
  explicit VpipeEngine(const EngineConfig& cfg)
  {
    // Until the session says otherwise, no backend is loaded.
    for (const auto& b : cfg.backends) {
      _backends.push_back({{"extension", b.extension},
                           {"file", b.file.string()},
                           {"state", "not-loaded"}, {"why", "engine"},
                           {"args", Json::object()}});
    }
    std::error_code ec;
    fs::create_directories(cfg.state_dir, ec);
    fs::create_directories(cfg.temp_dir, ec);
    // Encodings kept between jobs (DESIGN §4l); VALTZ_ENCODING_CACHE=0
    // turns it off, to time a job without.
    if (const char* k = std::getenv("VALTZ_ENCODING_CACHE");
        !k || std::string_view(k) != "0") {
      _cache = cfg.cache;
    }
    // A picture's models kept BUILT between jobs (DESIGN §4n): ten minutes
    // on a Mac with the memory for them (64 GB or more) -- vpipe keeps
    // them only where its plan has room, and gives them up when a launch
    // needs the room -- none on a smaller one, where they would sit beside
    // other apps' work. VALTZ_KEEP_MODELS=<s> either way.
    _keep_models = models::probe_hardware().ram_gb() >= 64 ? 600.0 : 0.0;
    if (const char* k = std::getenv("VALTZ_KEEP_MODELS")) {
      _keep_models = std::max(0.0, std::atof(k));
    }
    // vpipe resolves its scratch root from the CWD unless told; a GUI
    // app's CWD is "/", which is not writable.
    setenv("VPIPE_TMPDIR", cfg.temp_dir.c_str(), /*overwrite=*/0);

    const fs::path plugin = cfg.vpipe_plugin.empty() ? vp::find_plugin()
                                                     : cfg.vpipe_plugin;
    _plugin_path = plugin;
    if (plugin.empty()) {
      VALTZ_LOG_ERROR("engine", "{} not found (looked in the app "
                      "bundle, beside the executable and in the build "
                      "tree; set VALTZ_VPIPE_PLUGIN)",
                      valtz::exchange::kPluginFile);
      return;
    }
    // The session config goes in as a document: no JSON text (flex-json.h).
    vpipe::FlexData plugins = vpipe::FlexData::make_array();
    plugins.as_array().push_back(vp::flex_str(plugin.string()));
    // The extensions' backends this vpipe would load, beside it; each one
    // it would refuse named here and kept out.
    for (std::size_t i = 0; i < _backends.size(); ++i) {
      const auto& b = cfg.backends[i];
      Json detail;
      const std::string why = vp::backend_refusal(b.abi, b.required,
                                                  &detail);
      if (!why.empty()) {
        _backends[i]["state"] = "refused";
        _backends[i]["why"] = why;
        _backends[i]["args"] = detail;
        VALTZ_LOG_WARN("engine", "extension {}: {} not loaded ({}: {})",
                       b.extension, b.file.string(), why,
                       to_text(detail));
        continue;
      }
      plugins.as_array().push_back(vp::flex_str(b.file.string()));
    }
    const std::string db = (cfg.state_dir / "vpipe-db").string();
    // The kernel tuners' answers kept for the session (DESIGN §15 0zd):
    // every job's models are given back as its graph goes
    // (release_idle_models_), so each load measured its kernels again --
    // an H3 clip's GEMM routes 2.8 s on the M5 Pro, the helper's attention
    // half a second.
    // vpipe keeps them by default; said here so Valtz's runs stay so.
    const vpipe::FlexData scfg = vp::flex_object({
      {"db", vp::flex_object({{"path", vp::flex_str(db)}})},
      {"log", vp::flex_object({{"level", vp::flex_str(cfg.log_level)}})},
      {"plugins", std::move(plugins)},
      {"kernel_tuning",
       vp::flex_object({{"cache", vpipe::FlexData::make_bool(true)}})},
    });
    auto& mgr = vpipe::SessionManager::get();
    _session = const_cast<vpipe::SessionIntf*>(mgr.create_session(scfg));
    if (!_session) {
      VALTZ_LOG_ERROR("engine", "vpipe refused the session config");
      return;
    }
    // vpipe's log, to the host as well as to stdout (the Log view); its
    // first error in a graph kept, for the job it fails (Lane::run_error),
    // and the first line a stage gave up in (Lane::run_refusal).
    _session->set_log_listener(
        [this, on_log = cfg.on_log](int level, std::string_view text) {
          const std::string_view line = text.substr(0, text.find('\n'));
          if (level == 0 || (level == 1 && vp::is_refusal(line))) {
            std::lock_guard lk(_err_mu);
            Lane& l = error_lane_(text);
            if (level == 0 && l.run_error.empty()) {
              l.run_error = utf8_prefix(line, 400);
            }
            if (l.run_refusal.empty()) {
              l.run_refusal = utf8_prefix(line, 400);
            }
          }
          if (on_log) {
            on_log(level, text);
          }
        });
    if (!plugin_loaded_()) {
      VALTZ_LOG_ERROR("engine", "vpipe did not load {} (its reason is in "
                      "the vpipe log)", plugin.string());
      mgr.destroy_session(_session);
      _session = nullptr;
      return;
    }
    // Open-H3-Regenerate-2K's refine (DESIGN §4q) needs vpipe's latent
    // upscaler (§15 0zzj): an older libvpipe has no such stage.
    _regenerates = has_stage_("latent-upscale");
    // ...and IN CONTEXT (Open-H3-Regenerate-2K-IC, §15 0zzzi: a flow map
    // run under a refine, references kept in one, `attach_latent`): no
    // stage tells it -- an older one takes the new keys as no error and
    // fails the run -- so the catalogue does: vpipe c8fc15e5 added the
    // release's records with it.
    _regenerates_ic =
        _regenerates &&
        !vpipe::catalog_all_by_path(
             "Efficient-Large-Model/Open-H3-Regenerate-2K-IC")
             .empty();
    // MiniMax H3's ControlNet (vpipe 09df9cab: generate-video's
    // `control_latent`, the config's `controlnet`): no stage tells it --
    // an older one takes the key as no error and runs without it -- so
    // the catalogue does, which gained the release's records with it.
    _controlnet = !vpipe::catalog_all_by_path(
                       "alibaba-pai/MiniMax-H3-Fun-Controlnet-Union-2.0")
                       .empty();
    // RIFE (DESIGN §4u, §15 0zzzh): temporal-resample's `rife` method --
    // an older stage refuses the method by name.
    _interpolates = has_stage_(
        "temporal-resample",
        R"({"output_fps": 48, "method": "rife", "hf_dir": "probe"})");
    // GUIDES (DESIGN §4e Guides, §15 0zzzzzzzzzzzz): Depth Pro 2's
    // depth-estimate -- its inverse depth drawn grey by the plugin's
    // valtz-depth-map -- and pose-estimate with the detector, the tracker
    // and skeleton-to-video (vpipe c14ce551).
    _depth = has_stage_("depth-estimate", R"({"hf_dir": "probe"})") &&
             has_stage_("depth-pro2-model-config") &&
             has_stage_(valtz::exchange::kDepthMapType);
    _pose = has_stage_("pose-estimate", R"({"hf_dir": "probe"})") &&
            has_stage_("skeleton-to-video") &&
            has_stage_("yolo-detection",
                       R"({"model_path": "probe"})") &&
            has_stage_("byte-track");
    // ...and EDGES (vpipe 40f687ab): edge-detect's Canny, no model.
    _edges = has_stage_("edge-detect", R"({"method": "canny"})");
    // ...and a CLAY MODEL: the plugin's valtz-clay over vpipe f0ed438f's
    // normal-estimate (Sapiens 2), or over depth-estimate alone.
    _normals = has_stage_("normal-estimate", R"({"hf_dir": "probe"})");
    _clay = has_stage_(valtz::exchange::kClayType) && (_normals || _depth);
    // TO 3D (DESIGN §6c): a picture's object a mesh (generate-mesh,
    // save-mesh) or a cloud of Gaussians (generate-gaussians, its
    // TripoSplat config, save-gaussians), each read by load-image.
    _mesh = has_stage_("generate-mesh", R"({"hf_dir": "probe"})") &&
            has_stage_("save-mesh");
    _gaussians =
        has_stage_("generate-gaussians", R"({"hf_dir": "probe"})") &&
        has_stage_("triposplat-model-config") &&
        has_stage_("save-gaussians");
    // ...and a REMUX (vpipe's media-remux): a Matroska or an AVI's streams
    // copied into a QuickTime file, for the import to read.
    _remux = has_stage_("media-remux");
    // A sound's beats (DESIGN §4v, §15 0zzzj): vpipe's beat-track.
    _tracks_beats = has_stage_("beat-track");
    _trains_loras = has_stage_("train-lora");
    // RelayVSR (DESIGN §4f, §15 0zzzq): vpipe's relayvsr-upscale.
    _relays = has_stage_("relayvsr-upscale");
    // SeedVR2 (vpipe d6072790): seedvr2-upscale.
    _seedvr2 = has_stage_("seedvr2-upscale", R"({"hf_dir": "probe"})");
    // Kandinsky ImageSR 2.0 (DESIGN §4f, §15 0zzzzu): kandinsky-image-sr.
    _kandinsky_sr = has_stage_("kandinsky-image-sr");
    _scene_gaussians = _gaussians &&
                       has_stage_("depth-anything-3-model-config");
    // A moving scene (NoPo4D, vpipe 5312e37a): its config stage.
    _moving_gaussians = _gaussians && has_stage_("nopo4d-model-config");
    // ESRGAN (4x-UltraSharp): vpipe 2673a4e0's esrgan-upscale.
    _esrgan = has_stage_("esrgan-upscale", R"({"hf_dir": "probe"})");
    // Vidu S3 Pro (DESIGN §4y, §15 0zzzzzzz): vidu-s3-generate.
    _vidu = has_stage_("vidu-s3-generate", R"({"hf_dir": "probe"})");
    // ...and its live preview (its third port, "preview"): an older stage
    // has two, and a sink on a port it lacks would fail the graph.
    _vidu_previews =
        _vidu && stage_oports_("vidu-s3-generate",
                               R"({"hf_dir": "probe"})") > 2;
    // A MiniMax H3 partition's text encoder and VAEs read from folders of
    // their own (vpipe's minimax-h3-parts/1): without it, from its folder
    // alone.
#ifdef VPIPE_FEATURE_MINIMAX_H3_PARTS
    _parts_apart = vpipe::host_has_feature(VPIPE_FEATURE_MINIMAX_H3_PARTS);
#endif
    // Its keyframes and guide beside references (vpipe's
    // minimax-h3-keyframes-with-references/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_KEYFRAMES_WITH_REFERENCES
    _kf_with_refs = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_KEYFRAMES_WITH_REFERENCES);
#endif
    // Its ControlNet beside keyframes, references or a guide (vpipe's
    // minimax-h3-control-beside-conditions/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_CONTROL_BESIDE_CONDITIONS
    _ctl_beside = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_CONTROL_BESIDE_CONDITIONS);
#endif
    // Several control clips at once (minimax-h3-several-controls/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_SEVERAL_CONTROLS
    _ctl_several = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_SEVERAL_CONTROLS);
#endif
    // Pictures pinned at frames and a soundtrack held
    // (minimax-h3-pins/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_PINS
    _pins = vpipe::host_has_feature(VPIPE_FEATURE_MINIMAX_H3_PINS);
#endif
    // UltraFrame's draft enlarged in pixel space
    // (minimax-h3-pixel-upscale/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_PIXEL_UPSCALE
    _pixel_drafts = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_PIXEL_UPSCALE);
#endif
    // A clip's second pass on any adapters (minimax-h3-second-pass/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_SECOND_PASS
    _second_passes = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_SECOND_PASS);
#endif
    // ...under a method with a step grid of its own.
#ifdef VPIPE_FEATURE_MINIMAX_H3_SECOND_PASS_GRID
    _second_pass_grids = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_SECOND_PASS_GRID);
#endif
    // Spark-Attn on H3's generate-video (minimax-h3-spark-attn/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_SPARK_ATTN
    _spark = vpipe::host_has_feature(VPIPE_FEATURE_MINIMAX_H3_SPARK_ATTN);
#endif
    // A given focal length taken by Depth Anything 3's depth-estimate,
    // the backbone conditioned on it (depth-anything3-picture/1; by
    // name: an older header has no macro).
    _da3_picture = vpipe::host_has_feature("depth-anything3-picture/1");
    // A video token attention map (minimax-h3-video-attention/1).
#ifdef VPIPE_FEATURE_MINIMAX_H3_VIDEO_ATTENTION
    _video_attention = vpipe::host_has_feature(
        VPIPE_FEATURE_MINIMAX_H3_VIDEO_ATTENTION);
#endif
    // A DiT split with another Mac (DESIGN §11c, §15 0zzzm): vpipe's
    // tensor-parallel/1 (weakly imported: an older libvpipe has none) and
    // the plugin's transport registered in it.
    _splits_dit = vpipe::genai::tp_transports_available() &&
                  vpipe::genai::find_tp_transport(
                      valtz::exchange::kTpTransport) != nullptr;
    // ...and the clip's decode alike (§15 0zzzo: vae-decode's
    // tensor_parallel), on a vpipe that says so.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_DECODE
    _splits_decode = _splits_dit &&
                     vpipe::host_has_feature(
                         VPIPE_FEATURE_TENSOR_PARALLEL_DECODE);
#endif
    // ...and the picture families (generate-image's tensor_parallel),
    // each by its own feature.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FLUX3
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_FLUX3)) {
      _split_families.emplace_back("flux3");
    }
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_QI21
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_QI21)) {
      _split_families.emplace_back("qwen-image-21");
    }
#endif
    // A picture family whose rank reads a band floor (`min_band_rows`:
    // its blocks' rows in bands, each band's partials crossing under the
    // next band's work) says so as "<family>-bands": FLUX.3's and
    // Qwen-Image-2.1's from their /2, the families below from their /1.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FLUX3_2
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_FLUX3_2)) {
      _split_families.emplace_back("flux3-bands");
    }
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_QI21_2
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_QI21_2)) {
      _split_families.emplace_back("qwen-image-21-bands");
    }
#endif
    // ...Krea 2, Z-Image, MOSS-Image and Fibo 2.0 alike (§15 0zzzv).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_KREA2
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_KREA2)) {
      _split_families.emplace_back("krea2");
      _split_families.emplace_back("krea2-bands");
    }
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_Z_IMAGE
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_Z_IMAGE)) {
      _split_families.emplace_back("z-image");
      _split_families.emplace_back("z-image-bands");
    }
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_MOSS_IMAGE
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_MOSS_IMAGE)) {
      _split_families.emplace_back("moss-image");
      _split_families.emplace_back("moss-image-bands");
    }
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FIBO2
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_FIBO2)) {
      _split_families.emplace_back("fibo2");
      _split_families.emplace_back("fibo2-bands");
    }
#endif
    // ...and Ideogram 4.6 (vpipe's tensor-parallel-ideogram46/1: two
    // partials a block, banded under `min_band_rows`).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_IDEOGRAM46
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_IDEOGRAM46)) {
      _split_families.emplace_back("ideogram46");
      _split_families.emplace_back("ideogram46-bands");
    }
#endif
    // ...and a MiniMax H3 rank under the Neural Engine's share (§15
    // 0zzzu: its modules the share's), said as a family of its own.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_ANE
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_ANE)) {
      _split_families.emplace_back("h3-ane");
    }
#endif
    // ...and an H3 rank that bands a prompt longer than its band (§15
    // 0zzzw: Ref2VA's and an in-context refine's presentations -- a long
    // video reference read by the conditioner -- pass a rank's band of
    // 1-2k rows), when both ranks are told `prompt_bands`.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_PROMPT_BANDS
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_PROMPT_BANDS)) {
      _split_families.emplace_back("h3-long-prompts");
    }
#endif
    // ...and an H3 rank that binds TaoMate-H3's adapter as a plain LoRA
    // (its streaming still a whole clip's).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_TAOMATE_LORA
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_TAOMATE_LORA)) {
      _split_families.emplace_back("h3-taomate-lora");
    }
#endif
    // ...and MAGI-2-preview (§15 0zzzzn: its preview DiT by heads and
    // experts, its refiner at the same fractions), a family of its own.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_MAGI2
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_MAGI2)) {
      _split_families.emplace_back("magi2");
    }
#endif
    // ...and Vidu S3 (vpipe's tensor-parallel-vidu-s3/1: the backbone and
    // the refiner by heads, the feed-forward following -- Pro in whole
    // quarters, Mini at any head -- each rank making the whole clip),
    // its checkpoint checked across the ranks.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_VIDU_S3
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_VIDU_S3)) {
      _split_families.emplace_back("vidu-s3");
    }
#endif
    // ...and a rank of its COMPRESSED copy (vpipe's
    // tensor-parallel-magi2-packs/1: projections widened and cut, the
    // experts each part's run).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_MAGI2_PACKS
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_MAGI2_PACKS)) {
      _split_families.emplace_back("magi2-packs");
    }
#endif
    // ...and a MAGI-2 rank that checks every rank runs one checkpoint
    // (`checkpoint_id`, vpipe's tensor-parallel-checkpoint-id/1).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_CHECKPOINT_ID
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_CHECKPOINT_ID)) {
      _split_families.emplace_back("magi2-checkpoint-id");
    }
#endif
    // ...and an H3 rank that binds pi-H3's adapter, its overwrites cut to
    // the share, over the pruned DiT (bf16, or int8 ConvRot on the Per
    // Token tier).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_PI_H3
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_PI_H3)) {
      _split_families.emplace_back("h3-pi");
    }
#endif
    // ...and an H3 rank of HyperFlow H3 Flash's DiT: its low-rank pairs
    // cut to the share as an adapter's factors are, its int8 ConvRot read
    // on the Per Token tier.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FLASH
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_FLASH)) {
      _split_families.emplace_back("h3-flash");
    }
#endif
    // ...and an H3 rank that masks its share of the heads by a video
    // token attention map (tensor-parallel-video-attention/1: the map is
    // each head's own, so a rank runs it as the whole DiT does -- a rank
    // without it attends densely beside one masked, with no error).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_VIDEO_ATTENTION
    if (_splits_dit && _video_attention &&
        vpipe::host_has_feature(
            VPIPE_FEATURE_TENSOR_PARALLEL_VIDEO_ATTENTION)) {
      _split_families.emplace_back("h3-video-attention");
    }
#endif
    // ...and one that runs Spark-Attn on its share's heads, whole and
    // banded (tensor-parallel-spark-attn/1: each head reblocks and routes
    // as the unsplit model's same head does).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_SPARK_ATTN
    if (_splits_dit && _spark &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_SPARK_ATTN)) {
      _split_families.emplace_back("h3-spark");
    }
#endif
    // ...and a rank that reads a schedule as run -- scheduler-select's
    // `sigmas`, H3's `audio_sigmas` (vpipe's sigmas-as-run/1): without it
    // a rank ignores Custom's Sigmas and runs another grid.
#ifdef VPIPE_FEATURE_SIGMAS_AS_RUN
    if (_splits_dit && vpipe::host_has_feature(VPIPE_FEATURE_SIGMAS_AS_RUN)) {
      _split_families.emplace_back("sigmas-as-run");
    }
#endif
    // ...and a MiniMax H3 LoRA TRAINED split (train-lora's
    // `tensor_parallel`): rank 0 encodes and hands its dataset over, each
    // rank trains its share, the adapter saved whole by rank 0.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_TRAIN
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_TRAIN)) {
      _split_families.emplace_back("h3-train");
    }
#endif
    // ...and a LoRA of any family trained DATA-PARALLEL (train-lora's
    // `data_parallel`): each Mac the whole model and its samples of every
    // step, the gradients summed between them.
    // ...and a picture model's LoRA trained split (Qwen-Image 2.1,
    // MiniMax-H3-Image).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_TRAIN_IMAGES
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_TENSOR_PARALLEL_TRAIN_IMAGES)) {
      _split_families.emplace_back("image-train");
    }
#endif
#ifdef VPIPE_FEATURE_DATA_PARALLEL_TRAIN
    if (_splits_dit &&
        vpipe::host_has_feature(VPIPE_FEATURE_DATA_PARALLEL_TRAIN)) {
      _split_families.emplace_back("train-dp");
    }
#endif
    // Each backend vpipe was given: loaded when every stage it says it
    // registers is there.
    for (std::size_t i = 0; i < _backends.size(); ++i) {
      if (_backends[i]["state"] == "refused") {
        continue;
      }
      std::string missing;
      for (const auto& type : cfg.backends[i].stages) {
        if (!has_stage_(type)) {
          missing = type;
          break;
        }
      }
      if (missing.empty()) {
        _backends[i]["state"] = "loaded";
        _backends[i]["why"] = "";
        VALTZ_LOG_INFO("engine", "extension {}: {} loaded",
                       cfg.backends[i].extension,
                       cfg.backends[i].file.string());
      } else {
        _backends[i]["why"] = "stage";
        _backends[i]["args"] = {{"stage", missing}};
        VALTZ_LOG_WARN("engine", "extension {}: vpipe did not load {} "
                       "(no stage {}; its reason is in the vpipe log)",
                       cfg.backends[i].extension,
                       cfg.backends[i].file.string(), missing);
      }
    }
    // vpipe renders its own user-facing messages in the UI language when
    // it has them (en, zh-cn, zh-tw; it maps zh-Hans / zh-Hant itself);
    // any other language keeps its English.
    if (!cfg.language.empty() &&
        _session->set_language(cfg.language).code != 0) {
      VALTZ_LOG_DEBUG("engine", "vpipe has no '{}' messages; English",
                      cfg.language);
    }
    _desc = std::format("vpipe {} ({})", vpipe::vpipe_version_number(),
                        vpipe::vpipe_build_hash());
    VALTZ_LOG_INFO("engine", "{} ready, plugin {}", _desc, plugin.string());
    // The wired limit (DESIGN §15 0zzc): vpipe's own first -- what
    // Automatic is here -- then the one chosen, before any graph runs.
    _wired_auto_mb = _session->wired_pool_mb();
    if (cfg.wired_limit_mb > 0) {
      _wired_asked = cfg.wired_limit_mb;
      apply_wired_();
    }
    for (Lane* l : lanes_()) {
      l->worker = std::thread([this, l] { run_loop_(*l); });
    }
  }

  ~VpipeEngine() override { shutdown(); }

  std::string description() const override { return _desc; }
  std::string software() const override { return linked_engine_software(); }
  bool available() const override { return _session != nullptr; }
  Json backends() const override { return _backends; }

  Json
  machine_status() override
  {
    // Its IOReport subscription is made on first use: a status bar that
    // is never shown costs nothing.
    std::call_once(_monitor_once, [this] {
      _monitor = std::make_unique<vpipe::SystemMonitor>();
    });
    return vp::from_flex(_monitor->status());
  }

  Json
  memory_held() override
  {
    // Under _mu, as `_stop` is set: the session is destroyed only after
    // it, so it is never read while it goes.
    std::lock_guard lk(_mu);
    if (_stop || _session == nullptr) {
      return Json::object();
    }
    return vp::from_flex(_session->memory_report());
  }

  void
  set_wired_limit_mb(std::uint64_t mb) override
  {
    std::lock_guard lk(_mu);
    if (_stop || _session == nullptr) {
      return;
    }
    _wired_asked = mb;
    apply_wired_();
  }

  Json
  wired_limit() const override
  {
    std::lock_guard lk(_mu);
    if (_stop || _session == nullptr) {
      return Json::object();
    }
    return {{"asked_mb", _wired_asked},
            {"auto_mb", _wired_auto_mb},
            {"limit_mb", _session->wired_pool_mb()},
            {"pending", _wired_pending}};
  }

  // vpipe's own reader (pread_into), on the file alone: no session.
  std::unique_ptr<models::CheckpointReader>
  checkpoint_reader(const fs::path& file) const override
  {
    return vp::open_checkpoint(file);
  }

  // vpipe's own tables (stages/model-source.h, model-sources/1): no
  // session asked. Weak imports: a libvpipe without them offers none, and
  // its fetch reads from Hugging Face.
  Json
  download_sources() const override
  {
    Json out = Json::array();
    if (!vpipe::model_sources_available()) {
      return out;
    }
    const auto names = vpipe::model_source_names();
    // The one vpipe fetches from unless told: $VPIPE_MODEL_SOURCE where
    // it names one, else Hugging Face -- model-fetch's own rule, which
    // the installed header does not export.
    std::string fallback = "huggingface";
    if (const char* env = std::getenv("VPIPE_MODEL_SOURCE");
        env && std::ranges::find(names, env) != names.end()) {
      fallback = env;
    }
    for (const auto& name : names) {
      out.push_back({{"name", name},
                     {"label", vpipe::model_source_label(name)},
                     {"default", name == fallback}});
    }
    return out;
  }

  std::string
  source_path(std::string_view source, std::string_view repo) const override
  {
    if (!vpipe::model_sources_available()) {
      return std::string(repo);
    }
    std::string there;
    switch (vpipe::mirror_repo(std::string(source), std::string(repo),
                               there)) {
    case vpipe::MirrorStatus::Absent:
      return {};
    case vpipe::MirrorStatus::Renamed:
      return there.empty() ? std::string(repo) : there;
    default:
      // Same -- or a value a later vpipe adds, read as Same.
      return std::string(repo);
    }
  }

  Json
  gpu_thermal(int window_ms) override
  {
    return vp::from_flex(vpipe::SystemMonitor::gpu_thermal(window_ms));
  }

  Json
  throughput() override
  {
    namespace pf = vpipe::perf_flops;
    if (!pf::available()) {
      return Json::object();
    }
    std::lock_guard lk(_flops_mu);
    const std::uint64_t now = pf::now_ns();
    // A unit's window ends where its credits reach -- the newest work is
    // credited when it retires -- but never further back than the hold,
    // so a unit that stopped falls to zero.
    const bool running = _work.busy.load() || _exports.busy.load();
    auto end_of = [&](pf::Unit u) {
      const std::uint64_t latest = pf::totals(u).latest_ns;
      FlopsHold& h = _flops_hold[u == pf::kAne ? 1 : 0];
      h.note(latest);
      const std::uint64_t hold = h.hold(running);
      const std::uint64_t floor = now > hold ? now - hold : 0;
      return std::clamp(latest, floor, now);
    };
    const double per = 1e12 * (double)kFlopsWindowNs / 1e9;
    auto rate = [&](pf::Unit u, std::uint64_t end) {
      double f = 0;
      pf::series(u, end, kFlopsWindowNs, 1, &f);
      return f / per;
    };
    const std::uint64_t gpu_end = end_of(pf::kGpu);
    const std::uint64_t ane_end = end_of(pf::kAne);
    const double gpu = rate(pf::kGpu, gpu_end);
    const double ane = rate(pf::kAne, ane_end);
    // The peak: every window since the last reading, on a grid both
    // units have settled -- so one reached while nobody looked counts.
    const std::uint64_t grid =
        std::min(gpu_end, ane_end) / kFlopsWindowNs * kFlopsWindowNs;
    if (grid > _flops_scanned) {
      const std::uint64_t span = kFlopsWindowNs * kFlopsScanWindows;
      const std::uint64_t from =
          std::max(_flops_scanned, grid > span ? grid - span : 0);
      const std::size_t n = (grid - from) / kFlopsWindowNs;
      std::vector<double> g(n), a(n);
      pf::series(pf::kGpu, grid, kFlopsWindowNs, n, g.data());
      pf::series(pf::kAne, grid, kFlopsWindowNs, n, a.data());
      for (std::size_t i = 0; i < n; ++i) {
        _flops_peak = std::max(_flops_peak, (g[i] + a[i]) / per);
      }
      _flops_scanned = grid;
    }
    _flops_peak = std::max(_flops_peak, gpu + ane);
    auto r3 = [](double x) { return std::round(x * 1000) / 1000; };
    return {{"gpu_tflops", r3(gpu)},
            {"ane_tflops", r3(ane)},
            {"peak_tflops", r3(_flops_peak)}};
  }

  // The plugin's counter, found once: the plugin is loaded by vpipe,
  // so it is looked up in place (RTLD_NOLOAD), never loaded again here.
  Json
  split_traffic() override
  {
    std::call_once(_traffic_once, [this] {
      if (_plugin_path.empty()) { return; }
      void* h = ::dlopen(_plugin_path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
      if (h == nullptr) { return; }
      _traffic = reinterpret_cast<valtz::exchange::TpTrafficFn>(
          ::dlsym(h, valtz::exchange::kTpTrafficSymbol));
      ::dlclose(h);  // vpipe's own reference keeps it loaded
    });
    if (_traffic == nullptr) { return Json::object(); }
    unsigned long long t[3] = {0, 0, 0};
    _traffic(t);
    return {{"sent_bytes", t[0]}, {"received_bytes", t[1]},
            {"channels", t[2]}};
  }

  bool
  splits_dit() const override
  {
    return _splits_dit;
  }

  bool
  splits_decode() const override
  {
    return _splits_decode;
  }

  bool
  reads_parts_apart() const override
  {
    return _parts_apart;
  }

  bool
  keyframes_with_references() const override
  {
    return _kf_with_refs;
  }

  bool
  control_beside_conditions() const override
  {
    return _ctl_beside;
  }

  bool
  pins_pictures() const override
  {
    return _pins;
  }

  bool
  several_controls() const override
  {
    return _ctl_several;
  }

  bool
  second_pass_grids() const override
  {
    return _second_pass_grids;
  }

  bool
  spark_attention() const override
  {
    return _spark;
  }

  bool
  video_attention() const override
  {
    return _video_attention;
  }

  bool
  second_passes() const override
  {
    return _second_passes;
  }

  bool
  pixel_upscaled_drafts() const override
  {
    return _pixel_drafts;
  }

  std::vector<std::string>
  split_families() const override
  {
    return _split_families;
  }

  Result<Json>
  far_bench(const Json& params, const std::vector<std::size_t>& sizes,
            int rounds, int parallel) override
  {
    namespace g = vpipe::genai;
    if (!g::far_memory_available()) {
      return make_error(Code::Unsupported, "vpipe has no far-memory/1");
    }
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    std::string err;
    const Json bag = {{"transport", "valtz-far"}, {"params", params}};
    std::shared_ptr<g::FarMemory> far = g::open_far_memory(vp::to_flex(bag),
                                                           &err);
    if (!far) { return make_error(Code::Engine, "valtz-far: " + err); }
    Json out = Json::object();
    out["setup_ms"] = std::chrono::duration<double, std::milli>(
                          Clock::now() - t0).count();
    out["bytes"] = far->bytes();
    out["describe"] = far->describe();
    parallel = std::max(1, parallel);
    std::size_t most = 0;
    for (std::size_t b : sizes) { most = std::max(most, b); }
    // Each reader its own region, written first: `parallel` regions of the
    // largest size at the start of the memory lent.
    if ((std::uint64_t)most * (std::uint64_t)parallel > far->bytes()) {
      return make_error(Code::InvalidArgument,
                        "the sizes asked do not fit the memory lent");
    }
    std::vector<std::vector<std::uint8_t>> src((std::size_t)parallel),
        dst((std::size_t)parallel);
    for (int p = 0; p < parallel; ++p) {
      src[(std::size_t)p].resize(most);
      dst[(std::size_t)p].resize(most);
      for (std::size_t i = 0; i < most; i += 4096) {
        src[(std::size_t)p][i] = static_cast<std::uint8_t>(i / 4096 + p);
      }
    }
    Json rows = Json::array();
    for (std::size_t b : sizes) {
      // Written by every region at once, timed.
      std::atomic<bool> bad{false};
      std::string why;
      std::mutex why_mu;
      auto run = [&](bool write, int reps) {
        std::vector<std::thread> ts;
        for (int p = 0; p < parallel; ++p) {
          ts.emplace_back([&, p] {
            for (int r = 0; r < reps && !bad.load(); ++r) {
              g::FarPiece pc{(std::uint64_t)p * most,
                             write ? src[(std::size_t)p].data()
                                   : dst[(std::size_t)p].data(),
                             b};
              std::string e;
              const bool ok = write ? far->write(&pc, 1, &e)
                                    : far->read(&pc, 1, &e);
              if (!ok) {
                bad.store(true);
                std::lock_guard<std::mutex> lk(why_mu);
                why = e;
              }
            }
          });
        }
        for (std::thread& t : ts) { t.join(); }
      };
      const auto w0 = Clock::now();
      run(true, 1);
      const double wus = std::chrono::duration<double, std::micro>(
                             Clock::now() - w0).count();
      run(false, 1);   // unmeasured
      // VALTZ_FAR_BENCH_GAP_MS: idle between rounds, not counted -- as a
      // model's reads come, a few at a time with the GPU's work between.
      const char* gv = std::getenv("VALTZ_FAR_BENCH_GAP_MS");
      const int gap = gv != nullptr ? std::atoi(gv) : 0;
      double rus = 0;
      if (gap > 0) {
        for (int r = 0; r < rounds; ++r) {
          std::this_thread::sleep_for(std::chrono::milliseconds(gap));
          const auto r0 = Clock::now();
          run(false, 1);
          rus += std::chrono::duration<double, std::micro>(
                     Clock::now() - r0).count();
        }
      } else {
        const auto r0 = Clock::now();
        run(false, rounds);
        rus = std::chrono::duration<double, std::micro>(
                  Clock::now() - r0).count();
      }
      if (bad.load()) { return make_error(Code::Engine, "valtz-far: " + why); }
      for (int p = 0; p < parallel; ++p) {
        if (std::memcmp(src[(std::size_t)p].data(),
                        dst[(std::size_t)p].data(), b) != 0) {
          return make_error(Code::Corrupt,
                            "valtz-far: a read did not return what was "
                            "written");
        }
      }
      const double total = (double)b * parallel;
      rows.push_back(Json{
          {"bytes", b},
          {"write_gbs", total / (wus * 1e3)},
          {"read_gbs", total * rounds / (rus * 1e3)},
          {"read_us", rus / rounds},
      });
    }
    out["sizes"] = std::move(rows);
    return out;
  }

  Result<Json>
  tp_bench(const Json& tp, const std::vector<std::size_t>& sizes,
           int rounds) override
  {
    namespace g = vpipe::genai;
    if (!_splits_dit) {
      return make_error(Code::Unsupported,
                        "vpipe has no tensor-parallel/1 or no valtz-tp");
    }
    g::TpTransport* tr = g::find_tp_transport(valtz::exchange::kTpTransport);
    g::TpShare share;
    std::string err;
    // Any widths: the bench moves bytes, it holds no model.
    if (tr == nullptr ||
        !g::TpShare::from_flex(vp::to_flex(tp), 56, 14336, &share, &err)) {
      return make_error(Code::InvalidArgument, "tensor_parallel: " + err);
    }
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    std::shared_ptr<g::TpChannel> ch;
    try {
      ch = tr->open(vp::to_flex(jget(tp, "params", Json::object())), share,
                    &err);
    } catch (...) {
      err = "the transport threw";
    }
    if (!ch) {
      return make_error(Code::Engine, "valtz-tp: " + err);
    }
    std::size_t most = 0;
    for (std::size_t b : sizes) { most = std::max(most, b); }
    // Two buffers, kept for the channel's life (the exchange buffers'
    // contract), forgotten before they go.
    std::vector<std::uint8_t> mine(most), theirs(most);
    for (std::size_t i = 0; i < most; ++i) {
      mine[i] = static_cast<std::uint8_t>(i * 7 + share.rank);
    }
    std::uint64_t seq = 0;
    Json out = Json::object();
    Json rows = Json::array();
    // The largest first, unmeasured: the buffers registered whole once,
    // as a split's are (valtz-tp keeps a device's registrations; a
    // larger one later registers the pages again), and the link made --
    // its time the setup.
    if (!ch->exchange(mine.data(), theirs.data(), most, g::TpDType::kBF16,
                      seq++, &err)) {
      ch->forget(mine.data(), most);
      ch->forget(theirs.data(), most);
      return make_error(Code::Engine, "valtz-tp: " + err);
    }
    out["setup_ms"] = std::chrono::duration<double, std::milli>(
                          Clock::now() - t0).count();
    bool first = false;
    for (std::size_t b : sizes) {
      for (int r = -1; r < rounds; ++r) {
        if (r == 0) { rows.push_back(Json{{"bytes", b}}); }
        const auto s0 = Clock::now();
        if (!ch->exchange(mine.data(), theirs.data(), b,
                          g::TpDType::kBF16, seq++, &err)) {
          ch->forget(mine.data(), most);
          ch->forget(theirs.data(), most);
          return make_error(Code::Engine, "valtz-tp: " + err);
        }
        if (first) {
          // The first exchange waits for the link to be made.
          out["setup_ms"] = std::chrono::duration<double, std::milli>(
                                Clock::now() - t0).count();
          first = false;
        }
        if (r >= 0) {
          Json& row = rows.back();
          const double us = std::chrono::duration<double, std::micro>(
                                Clock::now() - s0).count();
          row["rounds"] = r + 1;
          row["total_us"] = jget(row, "total_us", 0.0) + us;
        }
      }
      Json& row = rows.back();
      const double us = jget(row, "total_us", 0.0) / std::max(1, rounds);
      row["us"] = us;
      row["gbs"] = us > 0 ? static_cast<double>(b) / (us * 1e3) : 0.0;
      row.erase("total_us");
    }
    ch->forget(mine.data(), most);
    ch->forget(theirs.data(), most);
    ch.reset();
    out["sizes"] = std::move(rows);
    return out;
  }

  Result<Json>
  job_command(JobId job, std::string_view name, const Json& args) override
  {
    vpipe::CommandHandle cmd;
    {
      std::lock_guard lk(_cmd_mu);
      if (job.is_nil() || job != _cmd_job || !_cmd_stage.valid()) {
        return make_error(Code::NotFound,
                          "that job is not running, or takes no commands");
      }
      cmd = _cmd_stage.command(name, vp::to_flex(args.is_object()
                                                     ? args
                                                     : Json::object()));
    }
    // Served between optimizer steps: a step of a large picture takes
    // seconds, a preview's sampling longer. A batch's (stop_images,
    // batch_status) within a DiT block: not waited on for long.
    const bool batch = name == "stop_images" || name == "batch_status";
    const auto st = cmd.wait(batch ? 60 * 1000 : 10 * 60 * 1000);
    if (st != vpipe::CommandState::Replied) {
      return make_error(Code::Engine, std::format(
          "{}: {} ({})", name, cmd.error(), vpipe::command_state_name(st)));
    }
    vpipe::FlexData r = cmd.result();
    return vp::from_flex(r.is_object() ? r : vpipe::FlexData::make_object());
  }

  bool
  supports(std::string_view op) const override
  {
    return op == kOpGenerateImage || op == kOpEditImage ||
           op == kOpGenerateVideo || op == kOpGenerateAudio ||
           op == kOpGenerateSpeech || op == kOpQuantizeModel ||
           op == kOpChat || op == kOpAgentTurn || op == kOpFetchModel ||
           op == kOpExportMedia ||
           op == kOpUpscaleVideo || op == kOpUpscaleImage ||
           op == kOpTranscribeAudio || op == kOpSummarizeVideo ||
           op == kOpSeparateAudio || op == kOpMakeRefMod ||
           (op == kOpRegenerateVideo && _regenerates) ||
           (op == kOpRegenerateInContext && _regenerates_ic) ||
           (op == kOpFollowControl && _controlnet) ||
           (op == kOpInterpolateVideo && _interpolates) ||
           (op == kOpEstimateDepth && _depth) ||
           (op == kOpEstimatePose && _pose) ||
           (op == kOpExtractEdges && _edges) ||
           (op == kOpExtractClay && _clay) ||
           (op == kOpMakeMesh && _mesh) ||
           (op == kOpMakeGaussians && _gaussians) ||
           (op == kOpRemuxMedia && _remux) ||
           (op == kOpTrackBeats && _tracks_beats) ||
           op == kOpDetectShots ||
           (op == kOpTrainLora && _trains_loras) ||
           (op == kOpUpscaleRelay && _relays) ||
           (op == kOpUpscaleSeedVR2 && _seedvr2) ||
           (op == kOpUpscaleKandinsky && _kandinsky_sr) ||
           (op == kOpSceneGaussians && _scene_gaussians) ||
           (op == kOpMovingGaussians && _moving_gaussians) ||
           (op == kOpScenePicture && _da3_picture) ||
           (op == kOpUpscaleEsrgan && _esrgan) ||
           (op == kOpGenerateVidu && _vidu);
  }

  Status
  submit(JobSpec spec, JobSink sink) override
  {
    if (!_session) {
      return make_error(Code::Unsupported, "vpipe engine is not running");
    }
    if (!supports(spec.op)) {
      return make_error(Code::Unsupported, std::format(
          "vpipe engine cannot run '{}'", spec.op));
    }
    {
      std::lock_guard lk(_mu);
      if (_stop) {
        return make_error(Code::Cancelled, "engine is shutting down");
      }
      // An enhance or an intent is the person waiting at the prompt: it
      // goes before the TASKS still queued (DESIGN §3a), after the one
      // running -- a graph does not share the machine.
      std::deque<Queued>& queue = lane_for_(spec.op).queue;
      auto at = queue.end();
      if (spec.op == kOpChat) {
        at = std::ranges::find_if(queue, [](const Queued& q) {
          return q.spec.op != kOpChat;
        });
      }
      queue.insert(at, {std::move(spec), std::move(sink)});
    }
    _cv.notify_all();
    return ok_status();
  }

  void
  drop_context(const std::string& key) override
  {
    if (_session) {
      (void)_session->drop_chat_context(key);
    }
  }

  Status
  cancel(JobId id) override
  {
    Queued dropped;
    bool found = false;
    {
      std::lock_guard lk(_mu);
      for (Lane* l : lanes_()) {
        if (l->running == id) {
          l->cancel.store(true);
          return ok_status();
        }
        for (auto it = l->queue.begin(); it != l->queue.end(); ++it) {
          if (it->spec.id == id) {
            dropped = std::move(*it);
            l->queue.erase(it);
            found = true;
            break;
          }
        }
        if (found) {
          break;
        }
      }
    }
    if (!found) {
      return make_error(Code::NotFound, "no such job");
    }
    JobEvent ev;
    ev.job = id;
    ev.kind = JobEventKind::Cancelled;
    dropped.sink(ev);
    return ok_status();
  }

  void
  shutdown() override
  {
    {
      std::lock_guard lk(_mu);
      if (_stop) {
        return;
      }
      _stop = true;
      for (Lane* l : lanes_()) {
        l->cancel.store(true);
      }
    }
    _cv.notify_all();
    for (Lane* l : lanes_()) {
      if (l->worker.joinable()) {
        l->worker.join();
      }
    }
    if (_session) {
      _session->set_log_listener({});
      vpipe::SessionManager::get().destroy_session(_session);
      _session = nullptr;
    }
  }

private:
  // The session config names the plugin, but vpipe reports a plugin that
  // fails to load only in its log. Ask for its stage instead.
  bool
  plugin_loaded_()
  {
    return has_stage_(valtz::exchange::kSourceType);
  }

  // How many output ports a stage of `type` has (0: none made).
  unsigned
  stage_oports_(const std::string& type, const std::string& config = "")
  {
    vpipe::PipelineHandle p = _session->create_pipeline("valtz-probe");
    if (!p) {
      return 0;
    }
    vpipe::StageHandle st = p.insert_stage(type, "probe", {}, config);
    const unsigned n = st.valid() ? st.num_oports() : 0;
    _session->unload_pipeline(p);
    return n;
  }

  // Whether a stage of `type` can be made: what a loaded plugin
  // registered.
  bool
  has_stage_(const std::string& type, const std::string& config = "")
  {
    vpipe::PipelineHandle p = _session->create_pipeline("valtz-probe");
    if (!p) {
      return false;
    }
    const bool ok = static_cast<bool>(p.insert_stage(type, "probe", {},
                                                     config));
    _session->unload_pipeline(p);
    return ok;
  }

  std::array<Lane*, 3> lanes_() { return {&_work, &_exports, &_downloads}; }

  // The lane a job runs in: a download in its own, an export in its own,
  // all else in the work.
  Lane&
  lane_for_(std::string_view op)
  {
    return op == kOpFetchModel   ? _downloads
           : op == kOpExportMedia || op == kOpRemuxMedia ? _exports
                                                         : _work;
  }

  // Why the job on `lane` wrote no `what`: the line a stage gave up in
  // (Lane::run_refusal), else the log to read.
  std::string
  no_file_(Lane& lane, std::string_view what)
  {
    std::string why;
    {
      std::lock_guard lk(_err_mu);
      why = lane.run_refusal;
    }
    return vp::no_file_reason(what, why);
  }

  // Whose an error in vpipe's log is: a fetch's names its stage, an
  // export's its stage's id; any other is the work lane's -- or, while
  // the work lane is idle, the one other lane running's (whatever its
  // graph logs beside its stages).
  Lane&
  error_lane_(std::string_view text)
  {
    if (text.find("ModelFetch") != std::string_view::npos) {
      return _downloads;
    }
    if (text.find(vp::kExportStage) != std::string_view::npos) {
      return _exports;
    }
    if (_work.busy.load()) {
      return _work;
    }
    return _exports.busy.load()     ? _exports
           : _downloads.busy.load() ? _downloads
                                    : _work;
  }

  void
  run_loop_(Lane& lane)
  {
    for (;;) {
      Queued q;
      {
        std::unique_lock lk(_mu);
        _cv.wait(lk, [&] { return _stop || !lane.queue.empty(); });
        if (_stop) {
          break;
        }
        q = std::move(lane.queue.front());
        lane.queue.pop_front();
        lane.running = q.spec.id;
        lane.cancel.store(false);
        lane.busy.store(true);
      }
      run_job_(lane, q);
      std::lock_guard lk(_mu);
      lane.running = JobId{};
      lane.busy.store(false);
      // A lower wired limit waited for the work under way: the last lane
      // done, nothing runs to hold more than it.
      if (_wired_pending &&
          std::ranges::none_of(lanes_(), [](const Lane* l) {
            return l->busy.load();
          })) {
        apply_wired_();
      }
    }
    // Fail whatever is still queued.
    std::deque<Queued> rest;
    {
      std::lock_guard lk(_mu);
      rest.swap(lane.queue);
    }
    for (auto& q : rest) {
      JobEvent ev;
      ev.job = q.spec.id;
      ev.kind = JobEventKind::Cancelled;
      q.sink(ev);
    }
  }

  void
  fail_(const Queued& q, Code code, std::string msg, Json data = {})
  {
    JobEvent ev;
    ev.job = q.spec.id;
    ev.kind = JobEventKind::Failed;
    ev.error = code;
    ev.text = std::move(msg);
    ev.data = std::move(data);
    q.sink(ev);
  }

  // The wired limit asked made vpipe's (SessionIntf::set_wired_pool_mb),
  // or left waiting: vpipe refuses to LOWER it while a graph runs (its
  // Status 3) -- the bytes wired already would have to be unwired under
  // the model reading them. Raised, or with nothing running, it is made
  // at once. Under _mu.
  void
  apply_wired_()
  {
    const bool was = _wired_pending;
    // Lower while a lane works: waiting, unasked -- vpipe would refuse it
    // with a warning in the Log at every change.
    const std::uint64_t next =
        _wired_asked == 0 ? _wired_auto_mb : _wired_asked;
    const bool busy = std::ranges::any_of(lanes_(), [](const Lane* l) {
      return l->busy.load();
    });
    _wired_pending =
        (busy && next < _session->wired_pool_mb()) ||
        _session->set_wired_pool_mb(_wired_asked).code == 3;
    if (_wired_pending) {
      if (!was) {
        VALTZ_LOG_INFO("engine", "wired limit {} MB waits for the work "
                       "under way", _wired_asked);
      }
      return;
    }
    VALTZ_LOG_INFO("engine", "wired limit {} MB{}",
                   _session->wired_pool_mb(),
                   _wired_asked == 0 ? " (vpipe's own)" : "");
  }

  // A job's graph let go -- and with it every model checkpoint nothing
  // else is using, given back now rather than kept for a later run
  // (vpipe would keep it, parked). Kept, a picture model's DiT trunk and
  // VAE held about 1.3 GB each run after run, a model at a time, and
  // nothing freed them -- not Start Over, not the system's memory
  // pressure; re-reading them costs a fraction of a second against a
  // model that streams 10 GB and more. The helper kept warm (Settings ›
  // Agentic Helper › Keep Loaded) is in use and stays, and so do a
  // picture's models kept BUILT on a Mac with the memory (`_keep_models`,
  // DESIGN §4n): their hold is vpipe's, not a parked checkpoint.
  void
  release_idle_models_()
  {
    const std::size_t freed = _session->release_idle_models();
    if (freed > 0) {
      VALTZ_LOG_INFO("engine", "{} MB of idle model weights given back",
                     freed >> 20);
    }
  }

  // A graph let go -- and, unless an export's (no model of its own,
  // beside a generation whose models are not its to give back), the
  // models nothing uses.
  void
  unload_(vpipe::PipelineHandle& h, const Lane& lane)
  {
    _session->unload_pipeline(h);
    if (&lane != &_exports) {
      release_idle_models_();
    }
  }

  // What vpipe reported about memory since `from` (SessionIntf::reports,
  // DESIGN §15 0h): the refusal -- a stage that could not fit its work,
  // part by part, each budget's need and room -- and the resource plan's
  // peak by phase. Null without a refusal: the job did not fail for
  // memory.
  Json
  memory_refusal_(std::uint64_t from) const
  {
    const Json doc = vp::from_flex(_session->reports());
    Json refusal, plan;
    for (const auto& r : jget(doc, "items", Json::array())) {
      if (jget<std::uint64_t>(r, "id", 0) <= from) {
        continue;
      }
      const auto kind = jget<std::string>(r, "kind", "");
      if (kind == "memory") {
        refusal = jget(r, "data", Json::object());
      } else if (kind == "memory-plan") {
        plan = jget(r, "data", Json::object());
      }
    }
    if (refusal.is_null()) {
      return {};
    }
    Json out = {{"refusal", std::move(refusal)}};
    if (!plan.is_null()) {
      out["plan"] = std::move(plan);
    }
    return out;
  }

  // The refusal in a sentence, for the log and valtzctl: the step, what
  // it needed and the budget that was short.
  static std::string
  memory_sentence_(const Json& m)
  {
    const Json r = jget(m, "refusal", Json::object());
    auto gb = [](std::uint64_t b) {
      return std::format("{:.1f} GB", static_cast<double>(b) / (1 << 30));
    };
    std::string s = std::format(
        "not enough memory for the {} (needs ~{})",
        jget<std::string>(r, "step", "generation"),
        gb(jget<std::uint64_t>(r, "need", 0)));
    for (const auto& g : jget(r, "gates", Json::array())) {
      if (!jget(g, "ok", true)) {
        s += std::format("; {}: ~{} wanted, ~{} available",
                         jget<std::string>(g, "name", ""),
                         gb(jget<std::uint64_t>(g, "need", 0)),
                         gb(jget<std::uint64_t>(g, "have", 0)));
      }
    }
    return s;
  }

  // A sound written out (export-media in a sound format): no graph --
  // vpipe's load-audio cuts to the packet, and its AAC needs FFmpeg -- so
  // the job is AVFoundation's (media::write_sound), cut to the sample.
  // Files in, a file out, as any export.
  void
  export_sound_(Lane& lane, Queued& q, const ExportFormat& f)
  {
    const JobSpec& spec = q.spec;
    if (spec.inputs.size() != 1) {
      fail_(q, Code::InvalidArgument, "an export takes one input");
      return;
    }
    JobEvent started;
    started.job = spec.id;
    started.kind = JobEventKind::Started;
    started.text = _desc;
    q.sink(started);
    const JobInput& in = spec.inputs.front();
    // The trim's marks, in its own count: from the mark-in, as many as
    // it keeps -- both marks kept.
    const media::Trim trim = media::trim_from_json(
        jget(spec.params, "trim", Json::object()));
    double start = 0, duration = 0;
    if (!trim.identity() && trim.rate.num > 0) {
      const double per = trim.rate.to_double();
      start = std::max<std::int64_t>(0, trim.in) / per;
      if (trim.out >= 0 && trim.out >= std::max<std::int64_t>(0, trim.in)) {
        duration = static_cast<double>(
            trim.out - std::max<std::int64_t>(0, trim.in) + 1) / per;
      }
    }
    std::error_code ec;
    fs::create_directories(spec.output_dir, ec);
    const fs::path out = spec.output_dir /
        std::format("{}.{}", spec.id.str(), f.extension);
    if (auto st = media::write_sound(in.path, out, f.name, start, duration,
                                     export_stamp_(spec));
        !st.ok()) {
      fail_(q, st.code(), st.error().message);
      return;
    }
    if (lane.cancel.load()) {
      fs::remove(out, ec);
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Cancelled;
      q.sink(ev);
      return;
    }
    JobEvent o;
    o.job = spec.id;
    o.kind = JobEventKind::Output;
    o.output = out;
    if (auto info = media::probe_file(out); info.ok()) {
      o.output_info = *info;
    }
    q.sink(o);
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    q.sink(done);
  }

  // An export's writer's name: Valtz's build and vpipe's, with the model
  // the controller found the picture made with (its "made_with", "" when
  // none or several: Controller::made_with).
  std::string
  export_stamp_(const JobSpec& spec) const
  {
    return media::with_model(software_stamp(software()),
                             jget<std::string>(spec.params, "made_with",
                                               ""));
  }

  // ...and, asked, what the one generation it shows was made from (its
  // "made_from", Controller::made_from): written beside it.
  static media::MadeFrom
  export_made_(const JobSpec& spec)
  {
    const Json j = jget(spec.params, "made_from", Json::object());
    media::MadeFrom m;
    m.prompt = jget<std::string>(j, "prompt", "");
    if (auto s = j.find("seed"); s != j.end() && s->is_number_integer()) {
      m.seed = s->get<std::int64_t>();
    }
    return m;
  }

  // A still written as a PDF (export-media's "pdf"): no graph -- Core
  // Graphics' PDF context draws its pages (media::write_pdf), vectors
  // kept. Files in (the document's), a file out, as any export; a page
  // counted as it is drawn, Stop between pages.
  void
  export_pdf_(Lane& lane, Queued& q)
  {
    const JobSpec& spec = q.spec;
    const media::PdfDocument doc =
        media::pdf_document_from_json(jget(spec.params, "pdf", Json()));
    if (doc.pages.empty()) {
      fail_(q, Code::InvalidArgument, "a PDF export takes its pages");
      return;
    }
    JobEvent started;
    started.job = spec.id;
    started.kind = JobEventKind::Started;
    started.text = _desc;
    q.sink(started);
    std::error_code ec;
    fs::create_directories(spec.output_dir, ec);
    const fs::path out = spec.output_dir / (spec.id.str() + ".pdf");
    auto page_done = [&](int done, int pages) {
      JobEvent p;
      p.job = spec.id;
      p.kind = JobEventKind::Progress;
      p.progress = static_cast<float>(done) / static_cast<float>(pages);
      p.step = done;
      p.steps = pages;
      q.sink(p);
      return !lane.cancel.load();
    };
    if (auto st = media::write_pdf(doc, out, page_done,
                                   export_stamp_(spec), export_made_(spec));
        !st.ok()) {
      if (st.code() == Code::Cancelled) {
        JobEvent ev;
        ev.job = spec.id;
        ev.kind = JobEventKind::Cancelled;
        q.sink(ev);
        return;
      }
      fail_(q, st.code(), st.error().message);
      return;
    }
    JobEvent o;
    o.job = spec.id;
    o.kind = JobEventKind::Output;
    o.output = out;
    q.sink(o);
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    q.sink(done);
  }

  // A job of the engine's own INSIDE another (a guide cleaned, DESIGN
  // §4e): `sub` run on this lane as any job is -- its graph, its feeds,
  // its models kept warm between its kind -- its events kept from the
  // person, its files collected, its failure its owner's.
  Status
  run_inside_(Lane& lane, JobSpec sub, std::vector<fs::path>* outputs)
  {
    Status failed = ok_status();
    bool cancelled = false;
    Queued s;
    s.spec = std::move(sub);
    s.sink = [&](const JobEvent& ev) {
      if (ev.kind == JobEventKind::Output && outputs) {
        outputs->push_back(ev.output);
      } else if (ev.kind == JobEventKind::Failed) {
        failed = make_error(ev.error == Code::Ok ? Code::Engine : ev.error,
                            ev.text);
      } else if (ev.kind == JobEventKind::Cancelled) {
        cancelled = true;
      }
    };
    run_job_(lane, s);
    if (cancelled || lane.cancel.load()) {
      return make_error(Code::Cancelled, "cancelled");
    }
    return failed;
  }

  // A continuation's GUIDE CLEANED (DESIGN §4e, guide-clean.h), before
  // its own graph: the kept latents' window decoded; each frame handed to
  // the image edit the job names (param "clean_guide": its "edit" -- the
  // model as data and its params, settled by the controller) and given
  // back its own large-scale tones; the cleaned frames encoded, fed from
  // memory, f16 as decoded; their latents ramped in over the kept ones.
  // The file the guide is read from, in `dir`. A phase of the job's own,
  // a frame a step.
  Result<fs::path>
  clean_guide_(Lane& lane, Queued& q, const vp::GuideMedia& guide,
               const fs::path& dir)
  {
    const JobSpec& spec = q.spec;
    const Json cg = jget(spec.params, "clean_guide", Json::object());
    const Json edit = jget(cg, "edit", Json::object());
    if (!guide.kept() || !edit.is_object() || edit.empty()) {
      return make_error(Code::InvalidArgument,
                        "a guide is cleaned from the latents its clip "
                        "kept, by an image edit");
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto started = std::chrono::steady_clock::now();
    auto counted = [&](std::int64_t done, std::int64_t total) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      const double f = total > 0 ? static_cast<double>(done) / total : 0;
      ev.progress = static_cast<float>(f);
      ev.data = {{"phase", kPhaseClean},
                 {"done", done},
                 {"total", total},
                 {"elapsed", std::chrono::duration<double>(
                                 std::chrono::steady_clock::now() - started)
                                 .count()},
                 {"estimate", f}};
      q.sink(ev);
    };
    // The window, decoded: its frames as the VAE made them, 0..1.
    JobSpec d;
    d.id = JobId::make();
    d.op = std::string(vp::kOpCleanDecode);
    d.model = spec.model;
    d.params = {{"latent", guide.latent.path.string()},
                {"start", guide.latent.start},
                {"count", guide.latent.count},
                {"width", jget(spec.params, "width", 0)},
                {"height", jget(spec.params, "height", 0)}};
    d.output_dir = dir;
    counted(0, 0);
    VALTZ_TRY(run_inside_(lane, d, nullptr));
    VALTZ_ASSIGN(vp::TensorFile frames,
                 vp::read_tensor_file(dir / (d.id.str() + "-frames.vpt")));
    if (frames.dtype != vp::TensorFile::kF16 || frames.dims.size() != 4 ||
        frames.dims[1] != 3 || frames.dims[0] <= 0) {
      return make_error(Code::Engine,
                        "the guide's frames came out in another shape");
    }
    const std::int64_t n = frames.dims[0];
    const int h = static_cast<int>(frames.dims[2]);
    const int w = static_cast<int>(frames.dims[3]);
    const std::size_t plane = 3 * static_cast<std::size_t>(w) * h;
    // Each frame restored by the edit, as the person's own edits are made
    // -- the picture it reads a 16-bit PNG of the frame's samples -- and
    // its result read back in the frame's place, its tones the frame's.
    const engine::ModelRef em = model_ref_from_json(jget(edit, "model",
                                                         Json::object()));
    const Json ep = jget(edit, "params", Json::object());
    const double sigma = jget(cg, "tone_sigma", 24.0);
    std::vector<float> src(plane), out(plane);
    std::vector<_Float16> half(plane);
    auto* fh = reinterpret_cast<_Float16*>(frames.bytes.data());
    for (std::int64_t t = 0; t < n; ++t) {
      _Float16* f = fh + t * static_cast<std::int64_t>(plane);
      for (std::size_t i = 0; i < plane; ++i) {
        src[i] = static_cast<float>(f[i]);
      }
      const fs::path png = dir / std::format("frame-{:02}.png", t);
      VALTZ_TRY(media::write_planar_png16(src.data(), {w, h}, png));
      JobSpec e;
      e.id = JobId::make();
      e.op = std::string(kOpEditImage);
      e.model = em;
      e.params = ep;
      e.output_dir = dir;
      JobInput in;
      in.role = "base";
      in.path = png;
      VALTZ_ASSIGN(in.info, media::probe_file(png));
      VALTZ_ASSIGN(in.hash, hash_file(png));
      e.inputs.push_back(std::move(in));
      std::vector<fs::path> made;
      VALTZ_TRY(run_inside_(lane, std::move(e), &made));
      if (made.empty()) {
        return make_error(Code::Engine, std::format(
            "the guide's frame {} came back from its edit with no picture",
            t + 1));
      }
      VALTZ_TRY(media::decode_planar(made.front(), {w, h}, 3,
                                     media::Fit::Crop, {},
                                     media::Sample::F16, half.data(),
                                     half.size() * sizeof(_Float16)));
      for (std::size_t i = 0; i < plane; ++i) {
        out[i] = static_cast<float>(half[i]);
      }
      vp::tone_transfer(out, src, w, h, sigma);
      for (std::size_t i = 0; i < plane; ++i) {
        f[i] = static_cast<_Float16>(out[i]);
      }
      fs::remove(made.front(), ec);
      counted(t + 1, n);
    }
    // The cleaned frames, encoded as the tail's frames are.
    const fs::path cleaned = dir / "cleaned-frames.vpt";
    VALTZ_TRY(vp::write_tensor_file(cleaned, frames));
    JobSpec c;
    c.id = JobId::make();
    c.op = std::string(vp::kOpCleanEncode);
    c.model = spec.model;
    c.params = {{"frames", cleaned.string()},
                {"count", n},
                {"width", w},
                {"height", h}};
    c.output_dir = dir;
    VALTZ_TRY(run_inside_(lane, c, nullptr));
    const fs::path guided = dir / "guide.vpt";
    VALTZ_TRY(vp::ramp_guide(guide.latent.path, guide.latent.start,
                             dir / (c.id.str() + "-latent.vpt"), guided,
                             jget(cg, "ramp", true)));
    VALTZ_LOG_INFO("engine", "{}: its guide cleaned ({} frames, {:.1f} s)",
                   spec.id.str(), n,
                   std::chrono::duration<double>(
                       std::chrono::steady_clock::now() - started)
                       .count());
    return guided;
  }

  // A model's files from its makers' own URL (DESIGN §4u: Practical-
  // RIFE's zips on Google Drive -- no hub vpipe's model-fetch knows):
  // fetched, counted as a download is; Drive's page in the file's place
  // (too large to scan for viruses) followed through its form; the file
  // checked by its SHA-256; the files the catalog names taken out of the
  // zip and put in the model's folder whole -- nothing else kept.
  void
  fetch_url_model_(Lane& lane, Queued& q)
  {
    const JobSpec& spec = q.spec;
    const Json src = jget(spec.params, "url_source", Json::object());
    const fs::path dest = jget<std::string>(spec.params, "dest", "");
    std::string url = jget<std::string>(src, "url", "");
    const auto host = jget<std::string>(src, "host", "its makers' site");
    const auto page = jget<std::string>(src, "page", url);
    const auto sha = jget<std::string>(src, "sha256", "");
    const auto expect = jget<std::uint64_t>(src, "bytes", 0);
    std::vector<std::string> take;
    for (const auto& t : jget(src, "take", Json::array())) {
      if (t.is_string()) {
        take.push_back(t.get<std::string>());
      }
    }
    // Files one by one from a base URL -- a repository's own, at one
    // commit -- each checked by its SHA-256: no archive of the whole.
    if (const Json files = jget(src, "files", Json::array());
        files.is_array() && !files.empty()) {
      fetch_url_files_(lane, q, src, files, dest);
      return;
    }
    if (url.empty() || dest.empty() || take.empty()) {
      fail_(q, Code::InvalidArgument, "a download names its URL, its "
                                      "folder and the files it keeps");
      return;
    }
    JobEvent started;
    started.job = spec.id;
    started.kind = JobEventKind::Started;
    started.text = _desc;
    q.sink(started);
    std::error_code ec;
    struct Gone {
      fs::path path;
      ~Gone()
      {
        std::error_code e;
        fs::remove_all(path, e);
      }
    } tmp{dest.parent_path() / (".fetch-" + dest.filename().string())};
    fs::remove_all(tmp.path, ec);
    fs::create_directories(tmp.path, ec);
    const fs::path zip = tmp.path / "download.zip";
    const auto label = jget<std::string>(spec.params, "label", "");
    auto sent = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    const auto progress = [&](std::uint64_t done, std::uint64_t total) {
      if (lane.cancel.load()) {
        return false;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now - sent < std::chrono::milliseconds(200)) {
        return true;
      }
      sent = now;
      const std::uint64_t whole = total > 0 ? total : expect;
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = whole > 0 ? static_cast<float>(
                                    static_cast<double>(done) / whole)
                              : -1.0f;
      ev.data = {{"phase", kPhaseDownload}, {"done", done},
                 {"total", whole}, {"label", label}};
      q.sink(ev);
      return true;
    };
    for (int hop = 0;; ++hop) {
      auto got = fetch_url(url, zip, progress);
      if (!got.ok()) {
        if (got.code() == Code::Cancelled || lane.cancel.load()) {
          JobEvent c;
          c.job = spec.id;
          c.kind = JobEventKind::Cancelled;
          q.sink(c);
        } else {
          fail_(q, got.code(), got.error().message);
        }
        return;
      }
      if (got->content_type != "text/html") {
        break;
      }
      // A page in the file's place: Drive's confirmation, followed.
      std::ifstream f(zip);
      const std::string html((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
      const std::string next = drive_confirm_url(html);
      if (next.empty() || hop >= 2) {
        fail_(q, Code::Io, std::format(
            "{} sent a page, not the file: download it from {}, unzip it "
            "and link its train_log folder in Settings › Capabilities",
            host, page));
        return;
      }
      url = next;
    }
    if (!sha.empty()) {
      auto h = hash_file(zip);
      if (!h.ok() || h->hex() != sha) {
        fail_(q, Code::Corrupt, std::format(
            "the file {} sent is not the one Valtz knows (its SHA-256 "
            "differs): not kept", host));
        return;
      }
    }
    const fs::path staged = tmp.path / "files";
    if (auto st = take_from_zip(zip, take, staged); !st.ok()) {
      fail_(q, st.code(), st.error().message);
      return;
    }
    // In the model's place whole: what was there before goes.
    fs::create_directories(dest.parent_path(), ec);
    fs::remove_all(dest, ec);
    fs::rename(staged, dest, ec);
    if (ec) {
      fail_(q, Code::Io, std::format("cannot write {}: {}", dest.string(),
                                     ec.message()));
      return;
    }
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    q.sink(done);
  }

  // fetch_url_model_'s files one by one: `base` + each one's `from`,
  // kept as its `to` under the model's folder, its SHA-256 checked;
  // counted by bytes (each one's `bytes`), the folder replaced whole once
  // every one is here.
  void
  fetch_url_files_(Lane& lane, Queued& q, const Json& src, const Json& files,
                   const fs::path& dest)
  {
    const JobSpec& spec = q.spec;
    const auto base = jget<std::string>(src, "base", "");
    const auto host = jget<std::string>(src, "host", "its makers' site");
    const auto label = jget<std::string>(spec.params, "label", "");
    if (base.empty() || dest.empty()) {
      fail_(q, Code::InvalidArgument, "a download names its URL and its "
                                      "folder");
      return;
    }
    std::uint64_t whole = 0;
    for (const auto& f : files) {
      whole += jget<std::uint64_t>(f, "bytes", 0);
    }
    JobEvent started;
    started.job = spec.id;
    started.kind = JobEventKind::Started;
    started.text = _desc;
    q.sink(started);
    std::error_code ec;
    struct Gone {
      fs::path path;
      ~Gone()
      {
        std::error_code e;
        fs::remove_all(path, e);
      }
    } tmp{dest.parent_path() / (".fetch-" + dest.filename().string())};
    fs::remove_all(tmp.path, ec);
    const fs::path staged = tmp.path / "files";
    fs::create_directories(staged, ec);
    std::uint64_t before = 0;
    for (const auto& f : files) {
      const auto from = jget<std::string>(f, "from", "");
      const auto to = jget<std::string>(f, "to", from);
      const auto sha = jget<std::string>(f, "sha256", "");
      const fs::path rel = fs::path(to).lexically_normal();
      if (from.empty() || rel.empty() || rel.is_absolute() ||
          rel.begin()->string() == "..") {
        fail_(q, Code::InvalidArgument, "a download's file has no place");
        return;
      }
      const fs::path out = staged / rel;
      fs::create_directories(out.parent_path(), ec);
      const auto progress = [&](std::uint64_t done, std::uint64_t) {
        if (lane.cancel.load()) {
          return false;
        }
        JobEvent ev;
        ev.job = spec.id;
        ev.kind = JobEventKind::Progress;
        ev.progress = whole > 0 ? static_cast<float>(
            static_cast<double>(std::min(before + done, whole)) / whole)
                                : -1.0f;
        ev.data = {{"phase", kPhaseDownload}, {"done", before + done},
                   {"total", whole}, {"label", label}};
        q.sink(ev);
        return true;
      };
      auto got = fetch_url(base + from, out, progress);
      if (!got.ok()) {
        if (got.code() == Code::Cancelled || lane.cancel.load()) {
          JobEvent c;
          c.job = spec.id;
          c.kind = JobEventKind::Cancelled;
          q.sink(c);
        } else {
          fail_(q, got.code(), got.error().message);
        }
        return;
      }
      if (!sha.empty()) {
        auto h = hash_file(out);
        if (!h.ok() || h->hex() != sha) {
          fail_(q, Code::Corrupt, std::format(
              "{} sent a {} that is not the one Valtz knows (its SHA-256 "
              "differs): not kept", host, rel.filename().string()));
          return;
        }
      }
      before += got->bytes;
    }
    fs::create_directories(dest.parent_path(), ec);
    fs::remove_all(dest, ec);
    fs::rename(staged, dest, ec);
    if (ec) {
      fail_(q, Code::Io, std::format("cannot write {}: {}", dest.string(),
                                     ec.message()));
      return;
    }
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    q.sink(done);
  }

  // A model's files COPIED from a member of the fleet (DESIGN §11d): its
  // model share's streams over each Thunderbolt cable, else the network,
  // counted as a download is; stopped, its files part way kept as
  // `.part`, a copy again keeping those already whole.
  void
  fetch_fleet_model_(Lane& lane, Queued& q)
  {
    const JobSpec& spec = q.spec;
    const auto plan = fleet::copy_plan_from_json(
        jget(spec.params, "fleet_source", Json::object()));
    const auto label = jget<std::string>(spec.params, "label", "");
    const auto from = jget<std::string>(spec.params, "from", "");
    JobEvent started;
    started.job = spec.id;
    started.kind = JobEventKind::Started;
    started.text = "fleet model share";
    q.sink(started);
    const auto progress = [&](std::uint64_t done, std::uint64_t total) {
      if (lane.cancel.load()) {
        return false;
      }
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = total > 0 ? static_cast<float>(
                                    static_cast<double>(done) / total)
                              : -1.0f;
      ev.data = {{"phase", kPhaseDownload}, {"done", done},
                 {"total", total}, {"label", label}, {"from", from}};
      q.sink(ev);
      return true;
    };
    auto got = fleet::copy_model(plan, progress);
    if (!got.ok()) {
      if (got.code() == Code::Cancelled || lane.cancel.load()) {
        JobEvent c;
        c.job = spec.id;
        c.kind = JobEventKind::Cancelled;
        q.sink(c);
      } else {
        fail_(q, got.code(), got.error().message);
      }
      return;
    }
    VALTZ_LOG_INFO("engine", "{} copied from {}: {} of {} in {:.1f} s "
                   "({:.2f} GB/s; {} files; {})", label, from,
                   models::size_text(got->bytes),
                   models::size_text(got->total), got->seconds,
                   got->seconds > 0 ? got->bytes / got->seconds / 1e9 : 0.0,
                   got->files, got->routes);
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    done.data = {{"bytes", got->bytes}, {"seconds", got->seconds},
                 {"routes", got->routes}};
    q.sink(done);
  }

  void
  run_job_(Lane& lane, Queued& q)
  {
    const JobSpec& spec = q.spec;
    if (spec.op == kOpFetchModel && spec.params.contains("url_source")) {
      fetch_url_model_(lane, q);
      return;
    }
    if (spec.op == kOpFetchModel && spec.params.contains("fleet_source")) {
      fetch_fleet_model_(lane, q);
      return;
    }
    if (spec.op == kOpExportMedia) {
      const auto format = jget<std::string>(spec.params, "format", "");
      const auto* f = export_format(format);
      if (f && f->sound) {
        export_sound_(lane, q, *f);
        return;
      }
      if (format == "pdf") {
        export_pdf_(lane, q);
        return;
      }
    }
    Result<vp::BuiltGraph> built = make_error(Code::Internal, "");
    // A clip's picture within its frame (its bars left out), for shots.
    std::array<double, 4> picture{0, 0, 1, 1};
    // The SOUND an asset operation hears (DESIGN §4j), made by Valtz from
    // whatever holds it -- every track, a clip's too -- as one plain WAV
    // the graph reads: a transcription's one channel at 16 kHz, each
    // sample's channels averaged (media::mono_sound); a separation's two
    // at its model's rate (media::stereo_sound). How far into it a job's
    // results reach is its progress.
    fs::path heard;
    // A RefMod's latents written out for its graph (DESIGN §4s): gone
    // with the job, however it ends.
    struct Scratch {
      fs::path path;
      ~Scratch()
      {
        std::error_code ec;
        fs::remove_all(path, ec);
      }
    } refmod_scratch{spec.output_dir / (spec.id.str() + "-refmods")},
        clean_scratch{spec.output_dir / (spec.id.str() + "-clean")};
    // A guide cleaned first (DESIGN §4e): its owner said Started then.
    bool started_early = false;
    double heard_seconds = 0;
    const int separate_rate = jget(
        jget(jget(spec.model.engine, "vpipe", Json::object()), "separate",
             Json::object()),
        "rate", 44100);
    if (spec.op == kOpTranscribeAudio || spec.op == kOpSeparateAudio ||
        spec.op == kOpTrackBeats) {
      if (spec.inputs.empty()) {
        fail_(q, Code::InvalidArgument, "no sound to hear");
        return;
      }
      heard = spec.output_dir / (spec.id.str() + "-heard.wav");
      const fs::path& in = spec.inputs.front().path;
      // Beats are heard at librosa's own rate, as beat-track hears them.
      auto s = spec.op == kOpTranscribeAudio
                   ? media::mono_sound(in, heard, 16000)
               : spec.op == kOpTrackBeats
                   ? media::mono_sound(in, heard, 22050)
                   : media::stereo_sound(in, heard, separate_rate);
      if (!s.ok()) {
        fail_(q, s.code(), s.error().message);
        return;
      }
      heard_seconds = *s;
    }
    // A transcription's VOICE apart (the vocals a separator took out of
    // the music): heard by the voice detector and the speech model, the
    // sound tagger hearing the whole.
    fs::path voice_heard;
    if (spec.op == kOpTranscribeAudio) {
      for (const auto& in : spec.inputs) {
        if (in.role != "voice") {
          continue;
        }
        voice_heard = spec.output_dir / (spec.id.str() + "-voice.wav");
        if (auto v = media::mono_sound(in.path, voice_heard, 16000);
            !v.ok()) {
          fail_(q, v.code(), v.error().message);
          return;
        }
      }
    }
    // Drama 3's VOICES (DESIGN §4g): each cut to the words said in it --
    // its first seconds, one channel at the codec's rate -- a WAV its
    // stage clones it from, speaker 0 first.
    std::vector<fs::path> voices;
    if (spec.op == kOpGenerateSpeech && spec.params.contains("voices")) {
      const Json vs = jget(spec.params, "voices", Json::array());
      const int rate = jget(
          jget(jget(spec.model.engine, "vpipe", Json::object()), "speech",
               Json::object()),
          "sample_rate", 44100);
      for (const auto& in : spec.inputs) {
        if (in.role != "voice") {
          continue;
        }
        const std::size_t k = voices.size();
        const double secs = vs.is_array() && k < vs.size()
                                ? jget(vs[k], "seconds", 0.0)
                                : 0.0;
        voices.push_back(spec.output_dir /
                         std::format("{}-voice{}.wav", spec.id.str(), k));
        if (auto st = media::mono_sound(in.path, voices.back(), rate, secs);
            !st.ok()) {
          fail_(q, st.code(), st.error().message);
          return;
        }
      }
    }
    // ENCODINGS KEPT between jobs (encoding-cache.h, DESIGN §4l): the
    // builder names each encoder's output by what it is made from and
    // asks whether it is kept; a kept one is read now -- into memory, so
    // an eviction after cannot touch it -- and fed in the encoder's place
    // after the launch.
    std::map<std::string, vp::Kept> kept;
    std::optional<vp::EncodingCache> encodings;
    // (A guide's frames edited inside a continuation keep nothing: no
    // later job is made from the same.)
    if (_cache && jget(spec.params, "keep_encodings", true) &&
        (spec.op == kOpGenerateImage || spec.op == kOpEditImage ||
                   spec.op == kOpGenerateVideo)) {
      std::string stamp = vp::model_stamp(spec.model.dir);
      if (!stamp.empty()) {
        encodings.emplace();
        encodings->engine = std::format("{} {}",
                                        vpipe::vpipe_version_number(),
                                        vpipe::vpipe_build_hash());
        encodings->model = std::move(stamp);
        for (const auto& [part, file] :
             {std::pair{"encoder", &spec.model.encoder_weights},
              std::pair{"vae", &spec.model.vae_weights}}) {
          if (!file->empty()) {
            encodings->weights[part] = vp::file_stamp(*file);
          }
        }
        encodings->kept = [&](const std::string& key) {
          if (kept.contains(key)) {
            return true;
          }
          auto at = _cache->find(key);
          if (!at) {
            return false;
          }
          auto k = vp::read_kept(*at);
          if (!k.ok()) {
            VALTZ_LOG_WARN("engine", "kept encoding {} unread: {}", key,
                           k.error().message);
            return false;
          }
          kept.emplace(key, std::move(*k));
          return true;
        };
      }
    }
    const vp::EncodingCache* enc = encodings ? &*encodings : nullptr;
    if (spec.op == kOpGenerateImage || spec.op == kOpEditImage) {
      // This Mac's choice, not the job's: what its models are kept for.
      JobSpec here = spec;
      here.params["keep_models"] = _keep_models;
      if (spec.op == kOpGenerateImage) {
        built = vp::build_text_to_image(here, enc);
      } else {
        auto refs = reference_images_(spec);
        // P-H3-Image reads its pictures by file: those it cannot read
        // as they are made readable first, the base's EXIF from its own.
        std::optional<fs::path> exif;
        if (refs.ok() && by_file_(spec)) {
          if (!refs->empty() && refs->front().base) {
            exif = refs->front().path;
          }
          if (auto st = readable_pictures_(spec, *refs); !st.ok()) {
            refs = Result<std::vector<vp::RefImage>>(st.error());
          }
        }
        built = refs.ok() ? vp::build_image_edit(here, *refs, enc)
                          : Result<vp::BuiltGraph>(refs.error());
        if (built.ok() && exif && !built->exif_from.empty()) {
          built->exif_from = *exif;
        }
      }
    } else if (spec.op == kOpGenerateVideo && vidu_(spec)) {
      // Vidu S3 (DESIGN §4y): its own stage, its media by file.
      auto media = vidu_media_(spec);
      // No preview where the stage has no port for it.
      JobSpec here = spec;
      if (!_vidu_previews) {
        here.params["preview"] = false;
      }
      built = media.ok() ? vp::build_vidu(here, *media)
                         : Result<vp::BuiltGraph>(media.error());
    } else if (spec.op == kOpGenerateVideo) {
      auto first = keyframe_(spec, "first");
      auto last = keyframe_(spec, "last");
      auto refs = reference_media_(spec, refmod_scratch.path);
      auto guide = guide_media_(spec);
      auto control = control_media_(spec);
      auto pins = pin_media_(spec);
      // Its guide CLEANED (DESIGN §4e) -- inside this job, before its
      // graph: the guide read from what that made.
      if (guide.ok() && *guide &&
          spec.params.contains("clean_guide")) {
        JobEvent ev;
        ev.job = spec.id;
        ev.kind = JobEventKind::Started;
        ev.text = _desc;
        q.sink(ev);
        started_early = true;
        auto cleaned = clean_guide_(lane, q, **guide, clean_scratch.path);
        if (!cleaned.ok()) {
          if (cleaned.code() == Code::Cancelled || lane.cancel.load()) {
            JobEvent c;
            c.job = spec.id;
            c.kind = JobEventKind::Cancelled;
            q.sink(c);
          } else {
            fail_(q, cleaned.code(), cleaned.error().message);
          }
          return;
        }
        (*guide)->latent.path = *cleaned;
        (*guide)->latent.start = 0;
      }
      built = !first.ok() ? Result<vp::BuiltGraph>(first.error())
              : !last.ok() ? Result<vp::BuiltGraph>(last.error())
              : !refs.ok() ? Result<vp::BuiltGraph>(refs.error())
              : !guide.ok() ? Result<vp::BuiltGraph>(guide.error())
              : !control.ok() ? Result<vp::BuiltGraph>(control.error())
              : !pins.ok() ? Result<vp::BuiltGraph>(pins.error())
                            : [&] {
                                // This Mac's keep rule for H3's DiT (a
                                // split rank's share too), as a picture's.
                                JobSpec here = spec;
                                here.params["keep_models"] = _keep_models;
                                return vp::build_video(
                                    here, *first, *refs, *last, enc,
                                    *guide ? &**guide : nullptr,
                                    *control ? &**control : nullptr,
                                    *pins);
                              }();
    } else if (spec.op == kOpMakeRefMod) {
      built = vp::build_make_refmod(spec);
    } else if (spec.op == kOpInterpolateVideo) {
      built = vp::build_interpolate_video(spec);
    } else if (spec.op == kOpEstimateDepth ||
               spec.op == kOpEstimatePose ||
               spec.op == kOpExtractEdges ||
               spec.op == kOpExtractClay) {
      built = vp::build_guide(spec);
    } else if (spec.op == kOpMakeMesh || spec.op == kOpMakeGaussians) {
      // The subject cut out first, beside the job's output: the stage
      // reads that file, its alpha kept.
      built = [&]() -> Result<vp::BuiltGraph> {
        if (spec.inputs.size() != 1) {
          return make_error(Code::InvalidArgument,
                            "To 3D takes one picture (role \"source\")");
        }
        JobSpec here = spec;
        // A SCENE (Depth Anything 3): its views read whole -- the picture
        // (a long side of 2048 at most: the model reads 1008 at most, a
        // photo's cloud takes its colours from it), or a clip's `views`
        // frames spread over it (1024) -- upright, colour-managed, drawn
        // as JPEGs into a folder beside the output, each at a packed
        // size (media::packed_size: a width vpipe never pads).
        if (jget(spec.params, "scene", false)) {
          const JobInput& in = spec.inputs.front();
          Json files = Json::array();
          if (in.info.type == media::MediaType::Video) {
            const int n = std::max(2, jget(spec.params, "views", 12));
            double secs = in.info.duration.seconds();
            if (secs <= 0 && in.info.frame_rate.num > 0) {
              secs = static_cast<double>(in.info.frame_count) /
                     in.info.frame_rate.to_double();
            }
            if (secs <= 0) {
              return make_error(Code::InvalidArgument,
                                "the clip has no length to take views of");
            }
            VALTZ_ASSIGN(media::PixelSize most,
                         media::sampled_size(in.path, {1024, 1024}, 1));
            const media::PixelSize size = media::packed_size(most, 1024);
            const fs::path dir =
                spec.output_dir / (spec.id.str() + "-views");
            std::error_code ec;
            fs::create_directories(dir, ec);
            const std::size_t bytes =
                static_cast<std::size_t>(size.width) * size.height * 3;
            std::vector<std::uint8_t> frame(bytes);
            int made = 0;
            // Each view's time in the clip: a moving scene's frames span
            // its time 0..1 (NoPo4D reads them evenly over it).
            std::vector<double> at;
            VALTZ_TRY(media::sample_movie(
                in.path, secs / n, size,
                [&](std::int64_t, double t) -> Result<media::FrameBuffer> {
                  if (static_cast<int>(at.size()) < n) at.push_back(t);
                  return media::FrameBuffer{frame.data(), bytes, {}};
                },
                [&](std::int64_t) -> Status {
                  if (made >= n) return ok_status();
                  const fs::path f =
                      dir / std::format("view-{:03}.jpg", made++);
                  VALTZ_TRY(media::write_planar_jpeg(frame.data(), size, f));
                  files.push_back(f.string());
                  return ok_status();
                }));
            if (files.size() < 2) {
              return make_error(Code::InvalidArgument, std::format(
                  "only {} view(s) could be read from the clip",
                  files.size()));
            }
            VALTZ_LOG_INFO("engine", "to 3d: {} {} views of the clip at "
                           "{}x{}", spec.id.str(), files.size(),
                           size.width, size.height);
            if (at.size() >= files.size() && files.size() >= 2) {
              here.params["moving_duration"] =
                  at[files.size() - 1] - at.front();
            }
          } else {
            VALTZ_ASSIGN(media::PixelSize up, media::oriented_size(in.path));
            const media::PixelSize size = media::packed_size(up, 2048);
            const fs::path dir =
                spec.output_dir / (spec.id.str() + "-views");
            std::error_code ec;
            fs::create_directories(dir, ec);
            std::vector<std::uint8_t> px(
                std::size_t(size.width) * size.height * 3);
            VALTZ_TRY(media::decode_planar_srgb(in.path, size, 3,
                                                media::Fit::Crop,
                                                px.data(), px.size()));
            const fs::path f = dir / "view-000.jpg";
            VALTZ_TRY(media::write_planar_jpeg(px.data(), size, f));
            files.push_back(f.string());
            // The photo's OWN LENS, where its camera recorded one: the
            // model then needs no guess (DESIGN §6c).
            double f_px = 0;
            if (jget<std::string>(spec.params, "lens", "auto") != "model") {
              f_px = media::focal_px_of(media::exif_all(in.path), size);
            }
            // A picture's model (DA3 Mono / Metric) guesses no camera:
            // without the photo's, a STANDARD lens, 55 degrees across the
            // long side (a 35 mm lens's, about).
            // (Depth Pro 2 with its focal-length estimator here: its
            // own estimate, as Depth Pro reads a picture.)
            const bool estimates =
                jget(spec.params, "depth_pro", false) &&
                !jget<std::string>(spec.params, "focal_dir", "").empty();
            const bool standard = f_px <= 0 && !estimates &&
                                  jget(spec.params, "picture_only", false);
            if (standard) {
              f_px = 0.5 * std::max(size.width, size.height) /
                     std::tan(0.5 * kStandardLensDeg * M_PI / 180);
            }
            if (f_px > 0) {
              here.params["lens_f_px"] = f_px;
              // Depth Pro 2 has always taken one; DA3 where vpipe says.
              here.params["lens_to_model"] =
                  _da3_picture || jget(spec.params, "depth_pro", false);
              here.params["view_width"] = size.width;
              here.params["view_height"] = size.height;
            }
            VALTZ_LOG_INFO("engine", "to 3d: {} the picture {}x{} read at "
                           "{}x{}, its lens {}", spec.id.str(), up.width,
                           up.height, size.width, size.height,
                           f_px <= 0 && estimates
                               ? std::string("its focal estimator's")
                           : f_px <= 0 ? std::string("the model's guess")
                           : standard ? std::format("{:.0f} px (standard)",
                                                    f_px)
                                      : std::format("{:.0f} px (EXIF)",
                                                    f_px));
          }
          here.params["view_files"] = std::move(files);
          return vp::build_to_3d(here);
        }
        // Nothing cut out: the picture whole, as it is.
        if (jget<std::string>(spec.params, "cut_out", "auto") == "none") {
          here.params["picture"] = spec.inputs.front().path.string();
          return vp::build_to_3d(here);
        }
        const fs::path cut =
            spec.output_dir / (spec.id.str() + "-cut-out.png");
        VALTZ_ASSIGN(media::CutOut c,
                     media::cut_out_subject(
                         spec.inputs.front().path, cut,
                         jget<std::string>(spec.params, "cut_out",
                                           "auto") == "keep",
                         jget<std::string>(spec.params, "name", "")));
        VALTZ_LOG_INFO("engine", "to 3d: {} cut out {}x{} ({}, {} subject(s), {:.0f}% "
                   "kept)", spec.id.str(), c.width, c.height,
                   c.masked ? "Vision's mask" : "its own alpha",
                   c.subjects, c.coverage * 100);
        here.params["picture"] = cut.string();
        // POSED VIEWS (Pixal3D): the cut-out its one view, the front --
        // the release's example's first camera, 3.12 out along -Y,
        // a 20-degree field -- in a folder with its transforms.json.
        if (jget(spec.params, "views", false)) {
          const fs::path views = spec.output_dir / (spec.id.str() + "-views");
          std::error_code ec;
          fs::create_directories(views, ec);
          fs::copy_file(cut, views / "view00.png",
                        fs::copy_options::overwrite_existing, ec);
          if (ec) {
            return make_error(Code::Internal, std::format(
                "the view could not be laid out: {}", ec.message()));
          }
          const Json t = {
              {"camera_angle_x", 0.349},
              {"mesh_scale", 1.0},
              {"frames", Json::array({{
                  {"file_path", "view00.png"},
                  {"transform_matrix", Json::array({
                      Json::array({1, 0, 0, 0}),
                      Json::array({0, 0, -1, -3.12}),
                      Json::array({0, 1, 0, 0}),
                      Json::array({0, 0, 0, 1})})}}})}};
          std::ofstream(views / "transforms.json") << t.dump(2);
          here.params["views"] = views.string();
        }
        return vp::build_to_3d(here);
      }();
    } else if (spec.op == vp::kOpCleanDecode) {
      built = vp::build_clean_decode(spec);
    } else if (spec.op == vp::kOpCleanEncode) {
      built = vp::build_clean_encode(spec);
    } else if (spec.op == kOpGenerateAudio) {
      built = vp::build_audio(spec);
    } else if (spec.op == kOpGenerateSpeech) {
      built = vp::build_speech(spec, voices);
    } else if (spec.op == kOpQuantizeModel) {
      built = vp::build_quantize_model(spec);
    } else if (spec.op == kOpTrainLora) {
      built = vp::build_train_lora(spec);
    } else if (spec.op == kOpUpscaleVideo) {
      // Open-H3-Regenerate-2K's refine (DESIGN §4q), else FlashVSR's.
      built = spec.model.regenerate_lora.empty()
                  ? vp::build_upscale_video(spec)
                  : vp::build_regenerate_video(spec);
    } else if (spec.op == kOpUpscaleImage) {
      built = vp::build_upscale_image(spec);
    } else if (spec.op == kOpChat) {
      built = vp::build_chat(spec);
    } else if (spec.op == kOpAgentTurn) {
      built = vp::build_agent_turn(spec);
    } else if (spec.op == kOpTranscribeAudio) {
      built = vp::build_transcribe(spec, heard, voice_heard);
    } else if (spec.op == kOpSeparateAudio) {
      built = vp::build_separate(spec, heard);
    } else if (spec.op == kOpTrackBeats) {
      built = vp::build_track_beats(spec, heard);
    } else if (spec.op == kOpDetectShots) {
      // Every frame, small: the clip's own frame time (half a frame
      // early is on time, so none is skipped), its shape within 256 x
      // 256 on an 8-pixel grid.
      if (spec.inputs.empty()) {
        fail_(q, Code::InvalidArgument, "no clip to find shots in");
        return;
      }
      const auto& info = spec.inputs.front().info;
      const double fps = info.frame_rate.num > 0 && info.frame_rate.den > 0
                             ? info.frame_rate.to_double()
                             : 30.0;
      // With people looked for, 640: a person's crop for PersonViT
      // (64 pixels tall at least to be remembered) from a 256 frame
      // would leave out all but close shots.
      const int most =
          jget<std::string>(spec.params, "reid_dir", "").empty() ? 256 : 640;
      auto size = media::sampled_size(spec.inputs.front().path,
                                      {most, most}, 8);
      // Its LETTERBOX (or pillarbox): the bars left out of the shots'
      // signatures and flow -- found in frames across it.
      if (auto a = media::picture_area(spec.inputs.front().path,
                                       info.duration.seconds());
          a.ok()) {
        picture = *a;
      }
      engine::JobSpec framed = spec;
      framed.params["area"] = Json::array(
          {picture[0], picture[1], picture[2], picture[3]});
      built = size.ok()
                  ? vp::build_detect_shots(framed, *size,
                                           1.0 / std::clamp(fps, 1.0, 240.0))
                  : Result<vp::BuiltGraph>(size.error());
    } else if (spec.op == kOpSummarizeVideo) {
      // Its frames' size: the clip's shape, upright, within the most a
      // frame may be (576 x 320), on the tower's 32-pixel grid.
      if (spec.inputs.empty()) {
        fail_(q, Code::InvalidArgument, "nothing to summarize");
        return;
      }
      auto size = media::sampled_size(
          spec.inputs.front().path,
          {jget(spec.params, "max_width", 576),
           jget(spec.params, "max_height", 320)}, 32);
      built = size.ok() ? vp::build_summarize_video(spec, *size)
                        : Result<vp::BuiltGraph>(size.error());
    } else if (spec.op == kOpFetchModel) {
      built = vp::build_fetch_model(spec);
    } else if (spec.op == kOpExportMedia) {
      built = vp::build_export(spec);
    } else if (spec.op == kOpRemuxMedia) {
      built = vp::build_remux(spec);
    }
    std::error_code ec;
    if (!built.ok()) {
      for (const auto& v : voices) {
        fs::remove(v, ec);
      }
      fail_(q, built.code(), built.error().message);
      return;
    }
    vp::BuiltGraph& g = *built;
    // Settings' Reproducibility: the model stages told not to tune.
    vp::untune_stages(spec, g.spec);
    // A MiniMax H3 partition's text encoder and VAEs outside its folder.
    vp::lay_parts_apart(spec, g.spec);
    if (!spec.output_dir.empty()) {
      fs::create_directories(spec.output_dir, ec);
    }

    // What the sinks deliver, turned into job events. Called on the
    // SinkReader threads, which are joined before the terminal event.
    std::string result_text;
    Json result_turn = Json::object();   // an agent's turn, whole
    // When a helper's turn came out: its graph ends right after.
    std::optional<std::chrono::steady_clock::time_point> turned_at;
    std::mutex result_mu;
    auto on_preview = [&](vp::SinkBeat&& b) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Preview;
      ev.step = jget(b.meta, "step", 0);
      ev.steps = jget(b.meta, "steps", 0);
      if (ev.steps > 0) {
        ev.progress = static_cast<float>(ev.step) / ev.steps;
      }
      // A video's preview is a clip, [F, 3, H, W]: how many frames, and
      // the rate that plays them over the clip's duration. One frame is a
      // picture: MiniMax-H3-Image's, through H3's clip path.
      if (const int frames = jget(b.meta, "frames", 0); frames > 1) {
        ev.data = {{"frames", frames}, {"fps", jget(b.meta, "fps", 24.0)}};
      }
      // A clip refined in its own denoise (MAGI-2's): vpipe labels each
      // preview with the preview's steps and the refine's together (20
      // + 5 as 25). Said as the preview's own, the refine's beside them;
      // the event's progress stays the whole's.
      if (g.refine_steps > 0 && g.preview_steps > 0) {
        ev.steps = g.preview_steps;
        ev.step = std::min(ev.step, ev.steps);
        if (!ev.data.is_object()) { ev.data = Json::object(); }
        ev.data["refine_steps"] = g.refine_steps;
      }
      // Planar, as the engine produced it, and the engine's own bytes:
      // conversion for display happens at the consumer, where a GPU
      // path can bind the buffer.
      // A BATCH's preview: one mosaic of its pictures, as vpipe lays it --
      // each cell said, and which are stopped.
      if (jget(b.meta, "pictures", 0) > 1 && b.meta.contains("columns")) {
        if (!ev.data.is_object()) { ev.data = Json::object(); }
        ev.data["mosaic"] = {
            {"pictures", jget(b.meta, "pictures", 0)},
            {"columns", jget(b.meta, "columns", 1)},
            {"rows", jget(b.meta, "rows", 1)},
            {"gap", jget(b.meta, "gap", 0)},
            {"cell_width", jget(b.meta, "cell_width", 0)},
            {"cell_height", jget(b.meta, "cell_height", 0)},
            {"stopped", jget(b.meta, "picture_stopped", Json::array())},
            {"steps", jget(b.meta, "picture_steps", Json::array())}};
      } else if (jget(b.meta, "batch_size", 0) > 1 &&
                 b.meta.contains("batch_index")) {
        // A SERIAL batch's: one picture's own preview, by its place.
        if (!ev.data.is_object()) { ev.data = Json::object(); }
        ev.data["batch_index"] = jget(b.meta, "batch_index", 0);
        ev.data["batch_size"] = jget(b.meta, "batch_size", 0);
      }
      ev.tensor = std::move(b.tensor);
      if (ev.tensor) {
        q.sink(ev);
      }
    };
    // A regenerated clip's draft, decoded and stacked whole: the stage's
    // preview while the refine runs, in place of the TAE's last step. No
    // count of its own -- the refine's progress goes on.
    auto on_draft = [&](vp::SinkBeat&& b) {
      if (!b.tensor || b.tensor->shape.size() != 4) {
        return;
      }
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Preview;
      ev.data = {{"draft", true},
                 {"frames", b.tensor->shape[0]},
                 {"fps", jget(b.meta, "fps", 24.0)}};
      ev.tensor = std::move(b.tensor);
      q.sink(ev);
    };
    auto on_text = [&](vp::SinkBeat&& b) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Text;
      ev.text = jget<std::string>(b.meta, "text", "");
      // A chat's live speed (text-chat's stream_speed): beside its words,
      // or alone while a prompt is read.
      if (const Json sp = jget(b.meta, "speed", Json()); sp.is_object()) {
        ev.data = {{"speed", sp}};
      }
      if (!ev.text.empty() || !ev.data.is_null()) {
        q.sink(ev);
      }
    };
    auto on_result = [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      result_text += jget<std::string>(b.meta, "text", "");
      if (b.meta.is_object()) {
        result_turn = b.meta;
      }
      turned_at = std::chrono::steady_clock::now();
    };
    // A sound transcribed: its lines of speech -- how far into the sound
    // they reach is its progress -- and the tagger's windows.
    assist::Transcript transcript;
    transcript.seconds = heard_seconds;
    std::vector<Json> windows;
    auto on_transcript = [&](vp::SinkBeat&& b) {
      auto line = assist::transcript_line(b.meta);
      if (!line) {
        return;
      }
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = heard_seconds > 0
          ? static_cast<float>(std::min(1.0, line->end / heard_seconds))
          : -1.0f;
      ev.data = {{"phase", "transcribe"},
                 {"done", std::lround(line->end)},
                 {"total", std::lround(heard_seconds)}};
      {
        std::lock_guard lk(result_mu);
        transcript.lines.push_back(std::move(*line));
      }
      q.sink(ev);
    };
    auto on_events = [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      windows.push_back(std::move(b.meta));
    };
    // A sound's beats (DESIGN §4v): each object's, in seconds, and the
    // tempo they were placed under -- all of them at the end (`whole`).
    media::Beats beats;
    beats.seconds = heard_seconds;
    auto on_beats = [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      for (const auto& t : jget(b.meta, "beats", Json::array())) {
        if (t.is_number()) {
          beats.times.push_back(t.get<double>());
        }
      }
      if (const double bpm = jget(b.meta, "tempo", 0.0); bpm > 0) {
        beats.tempo = bpm;
      }
    };
    // A clip summarized: its scenes as they are told -- how far into the
    // clip they reach is its progress -- and the whole.
    assist::VideoSummary summary;
    if (spec.op == kOpSummarizeVideo && !spec.inputs.empty()) {
      summary.seconds = spec.inputs.front().info.duration.seconds();
      summary.every = jget(spec.params, "every", 1.0);
    }
    auto on_summary = [&](vp::SinkBeat&& b) {
      if (auto sc = assist::summary_scene(b.meta)) {
        JobEvent ev;
        ev.job = spec.id;
        ev.kind = JobEventKind::Progress;
        const double total = summary.seconds;
        ev.progress = total > 0
            ? static_cast<float>(std::min(1.0, sc->end / total))
            : -1.0f;
        ev.data = {{"phase", "summarize"},
                   {"done", std::lround(std::min(sc->end,
                                                 total > 0 ? total
                                                           : sc->end))},
                   {"total", std::lround(total)},
                   {"scene", sc->text}};
        {
          std::lock_guard lk(result_mu);
          summary.scenes.push_back(std::move(*sc));
        }
        q.sink(ev);
      } else if (auto all = assist::summary_overall(b.meta);
                 !all.empty()) {
        std::lock_guard lk(result_mu);
        summary.overall = std::move(all);
      }
    };
    // A clip's shots, as they are found -- how far into the clip the
    // stage has read is the progress.
    media::Shots shots;
    if (spec.op == kOpDetectShots && !spec.inputs.empty()) {
      const auto& info = spec.inputs.front().info;
      shots.seconds = info.duration.seconds();
      shots.fps = info.frame_rate.num > 0 && info.frame_rate.den > 0
                      ? info.frame_rate.to_double()
                      : 0.0;
      shots.people =
          !jget<std::string>(spec.params, "reid_dir", "").empty();
      shots.area = picture;
    }
    // (A shot leaves a few seconds after the frames read past it: how
    // far it has read never goes back.)
    double shots_read = 0;
    auto on_shots = [&](vp::SinkBeat&& b) {
      media::Shot one;
      const bool shot = media::shot_from_beat(b.meta, one);
      double end = shot ? one.end : jget(b.meta, "end", 0.0);
      std::size_t n = 0;
      {
        std::lock_guard lk(result_mu);
        if (shot) {
          shots.shots.push_back(std::move(one));
        }
        n = shots.shots.size();
        shots_read = std::max(shots_read, end);
        end = shots_read;
      }
      const double total = shots.seconds;
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = total > 0
          ? static_cast<float>(std::clamp(end / total, 0.0, 1.0))
          : -1.0f;
      ev.data = {{"phase", "shots"},
                 {"done", std::lround(std::min(end, total > 0 ? total
                                                              : end))},
                 {"total", std::lround(total)},
                 {"shots", n}};
      q.sink(ev);
    };
    // A sound separated: its two outputs' PCM, each written as it streams
    // out into a float WAV of its own -- how far the model's own output
    // reaches into the sound is the progress.
    struct Stem {
      std::string    name;
      fs::path       file;
      media::FloatWav wav;
      Status         st = ok_status();
    };
    std::array<Stem, 2> stems;
    if (spec.op == kOpSeparateAudio) {
      const Json sep = jget(jget(spec.model.engine, "vpipe",
                                 Json::object()),
                            "separate", Json::object());
      stems[0].name = jget<std::string>(sep, "stem", "stem");
      stems[1].name = jget<std::string>(sep, "residual", "residual");
      for (auto& st : stems) {
        // Named by its source ("lead vocals": no space in the file's).
        std::string file = std::format("{}-{}.wav", spec.id.str(), st.name);
        std::ranges::replace(file, ' ', '-');
        st.file = spec.output_dir / file;
        st.st = st.wav.open(st.file, 2, separate_rate);
        if (!st.st.ok()) {
          fail_(q, st.st.code(), st.st.error().message);
          return;
        }
      }
    }
    auto on_stem = [&](Stem& st, bool counts, vp::SinkBeat&& b) {
      const TensorPtr& t = b.tensor;
      if (!t || t->dtype != Tensor::DType::F32 || !st.st.ok() ||
          t->shape.empty()) {
        return;
      }
      // Planar [C, n], or [n] mono: what the WAV's two channels take.
      const std::int64_t ch = t->shape.size() > 1 ? t->shape[0] : 1;
      const std::int64_t n = t->shape.back();
      const auto* f = reinterpret_cast<const float*>(t->data);
      if (ch == 2) {
        st.st = st.wav.append_planar(f, static_cast<std::size_t>(n));
      } else {
        std::vector<float> two(static_cast<std::size_t>(2 * n));
        std::copy_n(f, n, two.begin());
        std::copy_n(f, n, two.begin() + n);
        st.st = st.wav.append_planar(two.data(),
                                     static_cast<std::size_t>(n));
      }
      if (!counts) {
        return;
      }
      const double done = static_cast<double>(st.wav.frames()) /
                          separate_rate;
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = heard_seconds > 0
          ? static_cast<float>(std::min(1.0, done / heard_seconds))
          : -1.0f;
      ev.data = {{"phase", "separate"},
                 {"done", std::lround(std::min(done, heard_seconds))},
                 {"total", std::lround(heard_seconds)}};
      q.sink(ev);
    };
    // A song's score: one string beat, the ABC it followed.
    std::string score;
    // A MOVING cloud (NoPo4D): its whole record kept as Valtz's own file,
    // nothing baked (moving-cloud.h).
    std::string gaussians_err;
    auto on_gaussians = [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      std::map<std::string, TensorPtr> items;
      for (const auto& it : b.items) {
        const auto name = jget<std::string>(it.meta, "name", "");
        if (!name.empty() && it.tensor) {
          items[name] = it.tensor;
        }
      }
      auto sp = vp::moving_cloud(items, g.moving_duration);
      if (!sp) {
        gaussians_err = sp.error().message;
        return;
      }
      if (auto st = media::write_moving_splats(*sp, g.output); !st.ok()) {
        gaussians_err = st.error().message;
        return;
      }
      VALTZ_LOG_INFO("engine", "to 3d: {} a moving cloud of {} Gaussians "
                     "over {:.2f} s", spec.id.str(), sp->count,
                     sp->duration);
    };
    // A scene's cameras (Depth Anything 3's) and a PHOTO'S views, a beat
    // a view, gathered in order for after the graph (photo-views.h).
    std::vector<Json> camera_records;
    std::vector<TensorPtr> photo_depth, photo_conf, photo_pixels, photo_sky;
    auto gather = [&](std::vector<TensorPtr>& into) {
      return [&into, &result_mu](vp::SinkBeat&& b) {
        std::lock_guard lk(result_mu);
        into.push_back(b.tensor);
      };
    };
    auto on_score = [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      if (b.meta.is_string()) {
        score = b.meta.get<std::string>();
      }
    };

    if (!started_early) {
      JobEvent started;
      started.job = spec.id;
      started.kind = JobEventKind::Started;
      started.text = _desc;
      q.sink(started);
    }

    // What the job is doing, as vpipe's own UI would show it: its stages'
    // live reports, polled while the graph runs (job-progress.h). Reports
    // already in the list belong to an earlier job.
    // An upscale's writer counts a group's frames at once: its restore
    // is estimated a group at a time.
    const std::uint64_t group =
        g.movie && g.movie->gate.group > 1
            ? static_cast<std::uint64_t>(g.movie->gate.group)
            : 0;
    // A compressed copy's passes (a pipeline's parts), counted as one.
    const Json parts = spec.op == kOpQuantizeModel
        ? jget(spec.params, "parts", Json::array()) : Json::array();
    // A clip regenerated (the refiner's files given, DESIGN §4q): its
    // refine is its main work -- an upscale by it too, whose frames are
    // written as they are decoded, not restored a group at a time.
    const bool regen = !spec.model.regenerate_lora.empty();
    // DWD UltraFrame's two stages are counted alike: its draft, the draft
    // enlarged, the refine.
    // ...and a clip made in TWO PASSES.
    const Json tn = jget(spec.params, "tuning", Json::object());
    const bool two_stage =
        spec.op == kOpGenerateVideo &&
        (jget(tn, "ultraframe", false) || jget(tn, "two_pass", false)) &&
        !spec.model.latent_upscaler.empty();
    // An interpolation, as an upscale: its frames written are the whole.
    const bool interpolating = spec.op == kOpInterpolateVideo;
    // A guide, as an interpolation: its frames written are the whole.
    const bool extracting = spec.op == kOpEstimateDepth ||
                            spec.op == kOpEstimatePose ||
                            spec.op == kOpExtractEdges ||
                            spec.op == kOpExtractClay;
    vp::JobProgress progress(
        vp::JobProgress::last_id(vp::from_flex(_session->progress())),
        spec.op == kOpFetchModel,
        spec.op == kOpExportMedia || spec.op == kOpRemuxMedia,
        (spec.op == kOpUpscaleVideo && !regen) || interpolating ||
            extracting,
        group,
        parts.is_array() ? static_cast<int>(parts.size()) : 0);
    if (regen || two_stage) {
      progress.set_regenerate(spec.op == kOpGenerateVideo);
    }
    if (g.refine_steps > 0) {
      progress.set_refine(g.preview_steps, g.refine_steps);
    }
    // A draft enlarged frame by frame: counted as its frames go by a tap,
    // asked at each poll once the graph runs.
    progress.set_frames(g.frames_tap.empty() ? 0 : g.frames_out);
    // A clip's chunks counted step by step (SeedVR2): their frames "of"
    // the clip's.
    if (spec.op == kOpUpscaleVideo) {
      progress.set_clip_frames(g.frames);
    }
    std::optional<vp::TapWatch> frames_done;
    std::uint64_t progress_seen = 0;
    std::optional<vp::JobPhase> phase;
    double sent = 0;
    auto report = [&](bool force) {
      const double t = std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
      if (frames_done) {
        progress.set_frames_done(frames_done->read());
      }
      // A count that moved, or -- while one is counting -- a second gone
      // by: its estimate has moved on (job-progress.h), and a long unit
      // must not leave the bar still.
      const std::uint64_t v = _session->progress_version();
      const bool beat = phase && phase->counting() && t - sent >= 1.0;
      if (!force && v == progress_seen && !beat) {
        return;
      }
      progress_seen = v;
      // An export's writer an older vpipe calls "save video": its own
      // while no graph runs in the work lane.
      if (&lane == &_exports) {
        progress.set_alone(!_work.busy.load());
      }
      vp::JobPhase now =
          progress.read(vp::from_flex(_session->progress()), t);
      if (interpolating && now.phase == kPhaseRestore) {
        now.phase = std::string(kPhaseInterpolate);
      }
      if (extracting && now.phase == kPhaseRestore) {
        now.phase = std::string(kPhaseExtract);
      }
      if (!beat && phase && phase->same(now)) {
        return;
      }
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = now.estimate >= 0 ? static_cast<float>(now.estimate)
                                      : now.fraction();
      ev.data = now.data();
      q.sink(ev);
      phase = std::move(now);
      sent = t;
    };
    // A chat's progress is its streamed text; a transcription's, how far
    // its lines reach; a summary's, how far its scenes do.
    const bool reports = spec.op != kOpChat && spec.op != kOpAgentTurn &&
                         spec.op != kOpTranscribeAudio &&
                         spec.op != kOpSummarizeVideo &&
                         spec.op != kOpSeparateAudio &&
                         spec.op != kOpTrackBeats &&
                         spec.op != kOpDetectShots;

    // A long export shows what it writes (kPhaseExport): a small frame
    // every half second, as a generation's preview -- drawn from the
    // frames going in when Valtz feeds them, else read from the source at
    // the writer's count (once a second: that is a decode of its own).
    const auto now_s = [] {
      return std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    double previewed = -1;
    const auto preview_due = [&](double every) {
      const double t = now_s();
      if (previewed >= 0 && t - previewed < every) {
        return false;
      }
      previewed = t;
      return true;
    };
    const auto send_preview = [&](media::PreviewPicture&& pic,
                                  std::int64_t done) {
      if (pic.rgb.empty()) {
        return;
      }
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Preview;
      ev.step = static_cast<int>(done);
      ev.steps = static_cast<int>(g.frames);
      ev.progress = g.frames > 0
          ? std::min(1.0f, static_cast<float>(done) / g.frames)
          : -1.0f;
      ev.data = {{"frame", pic.frame}, {"phase", kPhaseExport}};
      ev.tensor = make_owned_tensor(
          Tensor::DType::U8, {3, pic.size.height, pic.size.width},
          std::move(pic.rgb), Json::object());
      q.sink(ev);
    };
    media::FramePreview fed_preview;
    if (g.movie) {
      const std::int64_t first = g.movie->first;
      fed_preview.wants = [&](std::int64_t) { return preview_due(0.5); };
      fed_preview.take = [&, first](media::PreviewPicture&& pic) {
        const std::int64_t done = pic.frame - first + 1;
        send_preview(std::move(pic), done);
      };
    }

    // Reports from here on are this job's: the work lane runs one graph
    // at a time, a download reports none (its refusals are words), nor
    // does an export (it plans no memory).
    const std::uint64_t reports_from = _session->reports_version();
    {
      std::lock_guard lk(_err_mu);
      lane.run_error.clear();
      lane.run_refusal.clear();
    }
    // The graph goes in as a document, converted node by node: its number
    // kinds intact, no JSON text written or parsed.
    vpipe::PipelineHandle h = _session->load_pipeline(vp::to_flex(g.spec));
    if (!h) {
      release_idle_models_();   // what its stages opened before refusing
      fail_(q, Code::Engine,
            "vpipe rejected the graph (details are in the log)");
      return;
    }
    if (auto st = _session->launch_pipeline(h); st.code != 0) {
      unload_(h, lane);
      // vpipe::to_str(Status) is declared in vpipe/status.h but not
      // defined in libvpipe; report the numeric code.
      fail_(q, Code::Engine, std::format("vpipe launch failed (status {})",
                                         st.code));
      return;
    }
    if (!g.frames_tap.empty()) {
      frames_done.emplace(h.stage(g.frames_tap));
    }
    if (reports) {
      report(/*force=*/true);  // nothing counted yet: preparing
    }
    // A sink's inbox exists from launch to stop, so readers start now;
    // beats that arrived first are waiting in the sink's queue. (The
    // encoders' taps write `tapped`, which outlives their readers.)
    std::map<std::string, vp::Kept::Port> tapped;  // by tap stage
    std::vector<std::unique_ptr<vp::SinkReader>> readers;
    auto read = [&](const std::string& id, vp::SinkReader::Fn fn) {
      if (!id.empty()) {
        readers.push_back(
            std::make_unique<vp::SinkReader>(h.stage(id), std::move(fn)));
      }
    };
    read(g.preview_sink, on_preview);
    read(g.draft_sink, on_draft);
    read(g.text_sink, on_text);
    read(g.result_sink, on_result);
    read(g.score_sink, on_score);
    read(g.transcript_sink, on_transcript);
    read(g.events_sink, on_events);
    read(g.beats_sink, on_beats);
    read(g.gaussians_sink, on_gaussians);
    read(g.cameras_sink, [&](vp::SinkBeat&& b) {
      std::lock_guard lk(result_mu);
      camera_records.push_back(b.meta);
    });
    if (g.photo) {
      read(g.photo->depth_sink, gather(photo_depth));
      if (!g.photo->sky_sink.empty()) {
        read(g.photo->sky_sink, gather(photo_sky));
      }
      read(g.photo->confidence_sink, gather(photo_conf));
      read(g.photo->pixels_sink, gather(photo_pixels));
    }
    // A LoRA's training: its steps and its checkpoints, as they come.
    read(g.metrics_sink, [&](vp::SinkBeat&& b) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      const auto step = jget<std::int64_t>(b.meta, "step", 0);
      const auto total = jget<std::int64_t>(b.meta, "total", 0);
      ev.progress = total > 0 ? static_cast<float>(step) / total : -1.0f;
      ev.data = {{"phase", kPhaseTrain}, {"done", step}, {"total", total},
                 {"metrics", b.meta}};
      q.sink(ev);
    });
    read(g.checkpoint_sink, [&](vp::SinkBeat&& b) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Progress;
      ev.progress = -1.0f;
      ev.data = {{"phase", kPhaseTrain}, {"checkpoint", b.meta}};
      q.sink(ev);
    });
    if (!g.command_stage.empty()) {
      std::lock_guard lk(_cmd_mu);
      _cmd_job = spec.id;
      _cmd_stage = h.stage(g.command_stage);
    }
    read(g.summary_sink, on_summary);
    read(g.shots_sink, on_shots);
    read(g.stem_sink, [&](vp::SinkBeat&& b) {
      on_stem(stems[0], true, std::move(b));
    });
    read(g.residual_sink, [&](vp::SinkBeat&& b) {
      on_stem(stems[1], false, std::move(b));
    });
    // An encoder's outputs, tapped to be kept: the first beat each (one
    // conditioning a prompt, one list of latents).
    for (const auto& io : g.encodings) {
      for (const auto& p : io.ports) {
        if (!io.fed) {
          read(p.stage, [&, id = p.stage, name = p.name](vp::SinkBeat&& b) {
            // Copied now, as it comes.
            vp::Kept::Port kp = vp::kept_port(name, b);
            std::lock_guard lk(result_mu);
            if (!tapped.try_emplace(id, std::move(kp)).second) {
              VALTZ_LOG_WARN("engine", "{}: a second beat, not kept", id);
            }
          });
        }
      }
    }
    // When feeding stops waiting on the graph: a cancel (Stop) -- or, an
    // export's, an error its stages logged. Its reader and writer are
    // the whole of it, so one failing fails it: its writer refused by
    // the encoder at a level too small for the frame left the feeder
    // waiting on a source nothing read, and Stop waited with it
    // (2026-11-05). Other jobs' graphs log errors they go on through (a
    // preview's), so theirs end as before.
    const bool errors_end_it = &lane == &_exports;
    const auto stopped = [&]() -> bool {
      if (lane.cancel.load()) {
        return true;
      }
      if (!errors_end_it) {
        return false;
      }
      std::lock_guard lk(_err_mu);
      return !lane.run_error.empty();
    };
    // Why the job failed where it stopped: a cancel is no failure; a
    // stage's error says what it was.
    const auto end_stopped = [&](Status st) {
      if (lane.cancel.load()) {
        JobEvent ev;
        ev.job = spec.id;
        ev.kind = JobEventKind::Cancelled;
        q.sink(ev);
        return;
      }
      // A stage that refused for memory stopped the feeding with it --
      // RelayVSR's at its start, the tap it gates on finishing: that is
      // the failure, with its numbers, not the tap's word.
      if (spec.op != kOpFetchModel && spec.op != kOpExportMedia &&
          spec.op != kOpRemuxMedia) {
        if (Json m = memory_refusal_(reports_from); !m.is_null()) {
          std::string why = memory_sentence_(m);
          fail_(q, Code::OutOfMemory, std::move(why),
                {{"memory", std::move(m)}});
          return;
        }
      }
      std::string why;
      if (errors_end_it) {
        std::lock_guard lk(_err_mu);
        why = lane.run_error;
      }
      if (!why.empty()) {
        fail_(q, Code::Engine, std::move(why));
      } else {
        fail_(q, st.code(), st.error().message);
      }
    };

    // What earlier jobs kept, fed in the encoders' places.
    if (auto st = feed_kept_(h, g, kept, stopped); !st.ok()) {
      _session->stop_pipeline(h);
      readers.clear();
      unload_(h, lane);
      end_stopped(std::move(st));
      return;
    }

    // References go in now, decoded straight into beats the graph leased
    // us: no file is re-read by vpipe and no pixel is copied after the
    // decode.
    // While frames are fed, the job's own thread is busy feeding: each
    // frame polls vpipe's counts.
    const auto fed = [&] {
      if (reports) {
        report(/*force=*/false);
      }
    };
    if (auto st = feed_references_(h, g, fed, &fed_preview, stopped);
        !st.ok()) {
      _session->stop_pipeline(h);  // ends the readers' waits
      readers.clear();
      unload_(h, lane);
      end_stopped(std::move(st));
      return;
    }

    // vpipe's own renderers repaint at 10 Hz; so does this.
    bool cancelled = false;
    // Since when a clip's movie has been whole on disk (and when that
    // was last looked for).
    std::optional<std::chrono::steady_clock::time_point> written_at;
    std::chrono::steady_clock::time_point looked{};
    for (;;) {
      auto w = _session->wait_pipeline(h, 100);
      if (w.code == 0) {
        break;
      }
      if (lane.cancel.load()) {
        _session->stop_pipeline(h);
        cancelled = true;
        break;
      }
      // An export whose stage failed: over (vpipe lets the failed
      // writer's reader run on to its end, nobody reading it).
      if (errors_end_it && stopped()) {
        _session->stop_pipeline(h);
        break;
      }
      // A helper's turn whole in hand and its graph still not ended: it
      // is stopped, the turn kept, and what held it said. (Found once in
      // a long agent session: the graph never went idle after its turn.)
      if (spec.op == kOpAgentTurn || spec.op == kOpChat) {
        std::optional<std::chrono::steady_clock::time_point> at;
        {
          std::lock_guard lk(result_mu);
          at = turned_at;
        }
        if (at && std::chrono::steady_clock::now() - *at >
                      std::chrono::seconds(20)) {
          std::string open;
          for (const auto& r : readers) {
            if (!r->ended()) {
              open += (open.empty() ? "" : ", ") + r->stage_id();
            }
          }
          VALTZ_LOG_WARN("engine", "{}: its turn came out 20 s ago and "
                                   "the graph has not ended (sinks still "
                                   "open: {}); stopped, the turn kept",
                         spec.id.str(), open.empty() ? "none" : open);
          _session->stop_pipeline(h);
          break;
        }
      }
      if (reports) {
        report(/*force=*/false);
      }
      // A CLIP written whole and its graph still not ended: stopped a
      // minute after its movie was whole on disk, the clip kept, what held
      // it said. (Reported: a vpipe before 06005deb kept a failed stage's
      // reader -- a guide's sound that would not decode -- and the task
      // sat at "Finishing" for eight hours, nothing running.) Whole is
      // the FILE's word: a short clip's writer is done between two polls,
      // its report never seen, and AVFoundation's movie reads only once
      // it is finished.
      if (spec.op == kOpGenerateVideo && phase &&
          phase->phase == kPhaseFinish && !phase->counting() &&
          !g.video_part.empty()) {
        const auto now = std::chrono::steady_clock::now();
        if (!written_at && now - looked >= std::chrono::seconds(1)) {
          looked = now;
          if (fs::exists(g.video_part, ec) &&
              media::last_picture_frame(g.video_part) >= 0) {
            written_at = now;
          }
        } else if (written_at && now - *written_at >
                                     std::chrono::seconds(60)) {
          std::string open;
          for (const auto& r : readers) {
            if (!r->ended()) {
              open += (open.empty() ? "" : ", ") + r->stage_id();
            }
          }
          VALTZ_LOG_WARN("engine", "{}: its clip was written a minute ago "
                                   "and the graph has not ended (sinks "
                                   "still open: {}); stopped, the clip "
                                   "kept",
                         spec.id.str(), open.empty() ? "none" : open);
          _session->stop_pipeline(h);
          break;
        }
      }
      // A clip vpipe reads itself: its frame at the writer's count.
      if (!g.preview_from.empty() && phase &&
          phase->phase == kPhaseExport && phase->done > 0 &&
          preview_due(1.0)) {
        const auto n = static_cast<std::int64_t>(phase->done);
        auto pic = media::preview_movie_frame(
            g.preview_from, g.preview_start + (n - 1) / g.preview_fps,
            480);
        if (pic.ok()) {
          pic->frame = n - 1;
          send_preview(std::move(*pic), n);
        }
      }
    }
    // Every sink has answered end of stream, or the stop cancelled its
    // reader's command: the joins are prompt.
    readers.clear();
    if (!g.command_stage.empty()) {
      std::lock_guard lk(_cmd_mu);
      _cmd_job = JobId{};
      _cmd_stage = vpipe::StageHandle{};
    }
    unload_(h, lane);
    // What the encoders made, kept for the jobs after -- whatever became
    // of this one after them: a refusal for memory, a cancel, a failure
    // in the denoise leave a conditioning as good as made.
    keep_tapped_(g, tapped);
    for (const auto& v : voices) {
      fs::remove(v, ec);   // read, and kept nowhere
    }

    if (cancelled) {
      JobEvent ev;
      ev.job = spec.id;
      ev.kind = JobEventKind::Cancelled;
      q.sink(ev);
      return;
    }
    // An export one of whose stages failed: that is its failure, whatever
    // it left on disk (a writer refused mid-file).
    if (errors_end_it) {
      std::string why;
      {
        std::lock_guard lk(_err_mu);
        why = lane.run_error;
      }
      if (!why.empty()) {
        fs::remove(g.output, ec);
        fail_(q, Code::Engine, std::move(why));
        return;
      }
    }

    // A stage that refused for memory: that is the failure, with what
    // was asked for and what the machine had, not a missing file. (A
    // download or an export asks for none: a refusal then is a graph's
    // beside it.)
    if (Json m = spec.op == kOpFetchModel || spec.op == kOpExportMedia ||
                         spec.op == kOpRemuxMedia
                     ? Json()
                     : memory_refusal_(reports_from);
        !m.is_null()) {
      std::string why = memory_sentence_(m);
      fail_(q, Code::OutOfMemory, std::move(why), {{"memory", std::move(m)}});
      return;
    }
    // A stage's refusal reaches only the log. A job with no file to look
    // for fails with its words: a download vpipe refused at once had
    // read as one finished.
    if (spec.op == kOpFetchModel || spec.op == kOpQuantizeModel ||
        spec.op == kOpRemuxMedia) {
      std::string why;
      {
        std::lock_guard lk(_err_mu);
        why = lane.run_error;
      }
      if (!why.empty()) {
        fail_(q, Code::Engine, std::move(why));
        return;
      }
    }

    // A clip comes out in two halves -- vpipe's Apple-native writer is
    // video only -- joined here: the picture passed through, the sound
    // encoded to AAC.
    // An EXPORT names who wrote it (DESIGN §7 Export, media/stamp.h):
    // Valtz's build and vpipe's, and the model the controller found the
    // picture made with ("made_with": its one model, or none) -- not what
    // the file vpipe wrote happens to carry over from a source.
    const std::string stamp = spec.op == kOpExportMedia
                                  ? export_stamp_(spec)
                                  : std::string();
    const media::MadeFrom made = spec.op == kOpExportMedia
                                     ? export_made_(spec)
                                     : media::MadeFrom();
    if (!gaussians_err.empty()) {
      fail_(q, Code::Engine, std::format("the moving cloud was not kept: {}",
                                         gaussians_err));
      return;
    }
    // A PHOTO'S CLOUD placed from its views; a scene's Gaussians given the
    // camera they were made from (the viewport opens through it).
    if (g.photo) {
      std::lock_guard lk(result_mu);
      // Depth Pro 2 sends no camera record: its camera is the focal
      // length its depth's sideband says, the middle its principal point.
      auto cams = vp::camera_views(camera_records);
      if (cams.empty()) cams = vp::cameras_of_depth(photo_depth);
      auto views = vp::photo_views(photo_depth, photo_conf, photo_pixels,
                                   cams, photo_sky);
      // The photo's own lens over the model's guess: its depths placed
      // through it (a vpipe with depth-anything3-picture/1 conditioned
      // the model on it too, and reports the same K).
      if (views && g.photo->f_px > 0) {
        for (auto& v : *views) {
          const double sx = double(v.width) / g.photo->view_width;
          const double sy = double(v.height) / g.photo->view_height;
          v.K = {g.photo->f_px * sx, 0, 0.5 * v.width,
                 0, g.photo->f_px * sy, 0.5 * v.height, 0, 0, 1};
        }
      }
      media::PhotoCloudOptions po;
      po.far_keep = g.photo->far_keep;
      po.drop_confidence = g.photo->drop_confidence;
      auto cloud = views ? media::photo_cloud(*views, po)
                         : Result<media::Splats>(views.error());
      Status st = cloud ? media::write_splats_ply(
                              {{&*cloud, media::mat4_identity()}}, g.output)
                        : Status(cloud.error());
      if (!st.ok()) {
        fail_(q, Code::Engine, std::format("the photo was not placed in "
                                           "3-D: {}", st.error().message));
        return;
      }
      VALTZ_LOG_INFO("engine", "to 3d: {} a photo's cloud of {} points "
                     "from {} view(s)", spec.id.str(), cloud->count,
                     views->size());
    } else if (!g.cameras_sink.empty() && fs::is_regular_file(g.output, ec)) {
      std::lock_guard lk(result_mu);
      const auto cams = vp::camera_views(camera_records);
      if (!cams.empty()) {
        if (auto st = vp::stamp_camera(g.output, cams.front(), g.far_keep);
            !st.ok()) {
          VALTZ_LOG_WARN("engine", "to 3d: the camera was not kept: {}",
                         st.error().message);
        }
      }
    }
    // A split DiT's rank that does not keep the clip: done once its
    // denoise ran (its latent written), nothing else to hand over.
    if (!g.denoised.empty()) {
      const bool ran = fs::is_regular_file(g.denoised, ec);
      fs::remove(g.denoised, ec);
      if (!ran) {
        fail_(q, Code::Engine, no_file_(lane, "its denoise"));
        return;
      }
      JobEvent done;
      done.job = spec.id;
      done.kind = JobEventKind::Finished;
      done.progress = 1.0f;
      q.sink(done);
      return;
    }
    if (!g.video_part.empty()) {
      if (reports) {
        report(/*force=*/true);  // the reports are closed: finishing
      }
      if (auto st = join_clip_(g, no_file_(lane, "the clip"), stamp, made);
          !st.ok()) {
        fail_(q, st.code(), st.error().message);
        return;
      }
    } else if (!stamp.empty()) {
      // Pictures, a still's pages, a movie with no sound to join: as
      // vpipe wrote them, stamped. Never failed over it.
      std::vector<fs::path> files = g.pages;
      files.insert(files.end(), g.batch_files.begin(), g.batch_files.end());
      if (files.empty()) {
        files.push_back(g.output);
      }
      for (const auto& f : files) {
        if (!fs::is_regular_file(f, ec)) {
          continue;  // said below
        }
        if (auto st = media::stamp_software(f, stamp, false, made);
            !st.ok()) {
          VALTZ_LOG_WARN("engine", "{} not stamped: {}",
                         f.filename().string(), st.error().message);
        }
      }
    }
    if (!g.pages.empty()) {
      // A still's pages: a file each, in order, each said by its number.
      for (std::size_t i = 0; i < g.pages.size(); ++i) {
        if (!fs::is_regular_file(g.pages[i], ec)) {
          fail_(q, Code::Engine,
                no_file_(lane, std::format("page {}", i + 1)));
          return;
        }
      }
      for (std::size_t i = 0; i < g.pages.size(); ++i) {
        JobEvent out;
        out.job = spec.id;
        out.kind = JobEventKind::Output;
        out.output = g.pages[i];
        if (auto info = media::probe_file(g.pages[i]); info.ok()) {
          out.output_info = *info;
        }
        out.data = {{"page", i}, {"pages", g.pages.size()}};
        q.sink(out);
      }
    } else if (!g.batch_files.empty()) {
      // A BATCH: each picture made an output of its own, in order -- a
      // stopped one's all-zero stand-in too, which its owner drops.
      int made = 0;
      for (std::size_t i = 0; i < g.batch_files.size(); ++i) {
        const auto& f = g.batch_files[i];
        if (!fs::is_regular_file(f, ec)) {
          continue;
        }
        JobEvent out;
        out.job = spec.id;
        out.kind = JobEventKind::Output;
        out.output = f;
        if (auto info = media::probe_file(f); info.ok()) {
          out.output_info = *info;
        }
        out.data = {{"output", std::format("picture-{}", i)}};
        q.sink(out);
        ++made;
      }
      if (made == 0) {
        fail_(q, Code::Engine, no_file_(lane, "its pictures"));
        return;
      }
    } else if (spec.op == kOpGenerateImage || spec.op == kOpEditImage ||
        spec.op == kOpGenerateVideo || spec.op == kOpGenerateAudio ||
        spec.op == kOpGenerateSpeech ||
        spec.op == kOpExportMedia || spec.op == kOpUpscaleVideo ||
        spec.op == kOpUpscaleImage || spec.op == kOpInterpolateVideo ||
        spec.op == kOpEstimateDepth || spec.op == kOpEstimatePose ||
        spec.op == kOpExtractEdges || spec.op == kOpExtractClay ||
        spec.op == kOpRemuxMedia ||
        spec.op == kOpMakeMesh || spec.op == kOpMakeGaussians) {
      if (!fs::is_regular_file(g.output, ec)) {
        fail_(q, Code::Engine, no_file_(lane, "its file"));
        return;
      }
      // A mesh turned to face the viewport's front (DESIGN §6c): the
      // catalog's `turn` for a model whose output faces elsewhere.
      if (spec.op == kOpMakeMesh) {
        if (const double t = jget(spec.params, "turn", 0.0); t != 0) {
          if (auto st = media::turn_glb_about_up(g.output, t); !st.ok()) {
            fail_(q, Code::Engine, st.error().message);
            return;
          }
        }
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = g.output;
      if (auto info = media::probe_file(g.output); info.ok()) {
        out.output_info = *info;
      }
      out.data = Json::object();
      if (!score.empty()) {
        out.data["score"] = score;
      }
      // The clip's latents, as made (DESIGN §4e): its owner keeps them
      // for a continuation of it.
      Json lat = Json::object();
      for (const auto& [k, f] : {std::pair{"video", &g.latent},
                                 std::pair{"audio", &g.audio_latent}}) {
        if (!f->empty() && fs::is_regular_file(*f, ec)) {
          lat[k] = f->string();
        }
      }
      if (!lat.empty()) {
        out.data["latents"] = std::move(lat);
      }
      q.sink(out);
    } else if (spec.op == kOpMakeRefMod) {
      // Each source's latent as the VAE made it, pooled (or kept) and
      // stacked into the RefMod (media/refmod.h).
      std::vector<media::RefModSource> visual;
      std::vector<media::Latent> sounds;
      for (const auto& part : g.refmod_parts) {
        auto z = media::read_vptensor(part.file);
        fs::remove(part.file, ec);
        if (!z.ok()) {
          fail_(q, Code::Engine, std::format(
              "a source was not encoded (see the log): {}",
              z.error().message));
          return;
        }
        if (part.visual) {
          visual.push_back({std::move(*z), part.video});
        } else {
          sounds.push_back(std::move(*z));
        }
      }
      const Json t = jget(spec.params, "refmod", Json::object());
      media::RefModRecipe r;
      r.name = jget<std::string>(t, "name", "");
      r.compressed = jget(t, "compressed", true);
      r.pool_h = r.pool_w = jget(t, "pool", 16);
      r.latent_frames = jget(t, "frames", 16);
      r.refine_steps = jget(t, "refine", 500);
      r.max_tokens = jget<std::int64_t>(t, "max_tokens", 5120);
      r.resolution = jget(t, "resolution", 1024);
      r.concept_type = jget<std::string>(t, "concept_type", "generic");
      r.description = jget<std::string>(t, "description", "");
      auto made = media::make_refmod(
          r, visual, sounds, g.output, [&] { return lane.cancel.load(); },
          [&](int done, int total) {
            JobEvent ev;
            ev.job = spec.id;
            ev.kind = JobEventKind::Progress;
            ev.progress = total > 0 ? static_cast<float>(done) / total
                                    : -1.0f;
            ev.data = {{"phase", "refmod"}, {"done", done},
                       {"total", total}};
            q.sink(ev);
          });
      if (!made.ok()) {
        if (made.code() == Code::Cancelled) {
          JobEvent ev;
          ev.job = spec.id;
          ev.kind = JobEventKind::Cancelled;
          q.sink(ev);
          return;
        }
        fail_(q, made.code(), made.error().message);
        return;
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = g.output;
      if (auto info = media::probe_file(g.output); info.ok()) {
        out.output_info = *info;
      }
      out.data = {{"refmod", made->to_json()}};
      q.sink(out);
    } else if (spec.op == kOpTranscribeAudio) {
      // Its summary, as text: the lines in order, the windows as events.
      std::ranges::sort(transcript.lines,
                        [](const auto& a, const auto& b) {
                          return a.start < b.start;
                        });
      transcript.tagged = !g.events_sink.empty();
      transcript.events = assist::sound_events(windows);
      const fs::path text = spec.output_dir / (spec.id.str() + ".txt");
      {
        std::ofstream f(text, std::ios::binary);
        f << assist::transcript_summary(
            jget<std::string>(spec.params, "name", ""), transcript);
        if (!f) {
          fail_(q, Code::Io, "could not write the transcript");
          return;
        }
      }
      fs::remove(heard, ec);
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = text;
      out.output_info.type = media::MediaType::Text;
      out.output_info.uti = "public.utf8-plain-text";
      out.data = {{"transcript", assist::to_json(transcript)}};
      q.sink(out);
    } else if (spec.op == kOpSeparateAudio) {
      // Each output a sound of its own, the whole length of the source.
      fs::remove(heard, ec);
      for (auto& st : stems) {
        if (st.st.ok()) {
          st.st = st.wav.close();
        }
        if (!st.st.ok()) {
          fail_(q, st.st.code(), st.st.error().message);
          return;
        }
        if (st.wav.frames() == 0) {
          fail_(q, Code::Engine, std::format(
              "the separator gave no {} (see the log)", st.name));
          return;
        }
      }
      for (auto& st : stems) {
        JobEvent out;
        out.job = spec.id;
        out.kind = JobEventKind::Output;
        out.output = st.file;
        if (auto info = media::probe_file(st.file); info.ok()) {
          out.output_info = *info;
        }
        out.data = {{"output", st.name}};
        q.sink(out);
      }
    } else if (spec.op == kOpTrainLora) {
      // Rank 1 of a run trained split: its adapter is rank 0's, written
      // there whole -- nothing of its own to hand back.
      if (!jget(spec.params, "train_follower", false)) {
        if (!fs::is_regular_file(g.output, ec)) {
          fail_(q, Code::Engine, no_file_(lane, "its adapter"));
          return;
        }
        JobEvent out;
        out.job = spec.id;
        out.kind = JobEventKind::Output;
        out.output = g.output;
        out.data = {{"adapter", g.output.string()}};
        q.sink(out);
      }
    } else if (spec.op == kOpTrackBeats) {
      // Told as text, kept as data: what the timeline places them by.
      fs::remove(heard, ec);
      std::ranges::sort(beats.times);
      const fs::path text = spec.output_dir / (spec.id.str() + ".md");
      {
        std::ofstream f(text, std::ios::binary);
        f << media::beats_text(jget<std::string>(spec.params, "name", ""),
                               beats);
        if (!f) {
          fail_(q, Code::Io, "could not write the beats");
          return;
        }
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = text;
      out.output_info.type = media::MediaType::Text;
      out.output_info.uti = "net.daringfireball.markdown";
      out.data = {{"beats", media::to_json(beats)}};
      q.sink(out);
    } else if (spec.op == kOpDetectShots) {
      // Told as text, kept as data: what a plan is laid on.
      if (shots.shots.empty()) {
        fail_(q, Code::Engine, no_file_(lane, "its shots"));
        return;
      }
      std::ranges::sort(shots.shots, {}, &media::Shot::start);
      const fs::path text = spec.output_dir / (spec.id.str() + ".md");
      {
        std::ofstream f(text, std::ios::binary);
        f << media::shots_text(jget<std::string>(spec.params, "name", ""),
                               shots);
        if (!f) {
          fail_(q, Code::Io, "could not write the shots");
          return;
        }
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = text;
      out.output_info.type = media::MediaType::Text;
      out.output_info.uti = "net.daringfireball.markdown";
      out.data = {{"shots", media::to_json(shots)}};
      q.sink(out);
    } else if (spec.op == kOpSummarizeVideo) {
      // Told as text: the whole, then the scenes in order.
      if (summary.scenes.empty()) {
        fail_(q, Code::Engine,
              "the model told nothing of the clip (see the log)");
        return;
      }
      std::ranges::sort(summary.scenes, [](const auto& a, const auto& b) {
        return a.start < b.start;
      });
      const fs::path text = spec.output_dir / (spec.id.str() + ".md");
      {
        std::ofstream f(text, std::ios::binary);
        f << assist::summary_text(
            jget<std::string>(spec.params, "name", ""), summary);
        if (!f) {
          fail_(q, Code::Io, "could not write the summary");
          return;
        }
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.output = text;
      out.output_info.type = media::MediaType::Text;
      out.output_info.uti = "net.daringfireball.markdown";
      out.data = {{"summary", assist::to_json(summary)}};
      q.sink(out);
    } else if (spec.op == kOpChat) {
      if (result_text.empty()) {
        fail_(q, Code::Engine, "the language model returned nothing");
        return;
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.text = result_text;
      // What it cost, as a turn's does: the times, the counts, the
      // drafter's rounds (the person debugging it reads its speed).
      out.data = result_turn;
      out.data.erase("text");
      // Why it ended: a plain prompt's record says none (vp::chat_finish)
      // -- a reply cut at its budget is asked again (submit_chat_).
      out.data["finish"] = vp::chat_finish(spec, result_turn);
      q.sink(out);
    } else if (spec.op == kOpAgentTurn) {
      // A turn may be its tool calls alone, with no words: what decides
      // is that a turn came out.
      if (result_turn.empty() || !result_turn.contains("finish")) {
        std::string why;
        {
          std::lock_guard lk(_err_mu);
          why = lane.run_error;
        }
        fail_(q, Code::Engine,
              why.empty() ? "the helper returned no turn" : std::move(why));
        return;
      }
      JobEvent out;
      out.job = spec.id;
      out.kind = JobEventKind::Output;
      out.text = jget<std::string>(result_turn, "text", "");
      out.data = result_turn;
      q.sink(out);
    }
    JobEvent done;
    done.job = spec.id;
    done.kind = JobEventKind::Finished;
    done.progress = 1.0f;
    q.sink(done);
  }

  // The pictures an edit draws on -- the base (the picture being
  // edited) first, then the references -- with the size each DISPLAYS
  // at (EXIF orientation applied), which is what the graph is sized by.
  static Result<std::vector<vp::RefImage>>
  reference_images_(const JobSpec& spec)
  {
    std::vector<vp::RefImage> refs;
    for (const char* role : {"base", "reference"}) {
      for (const auto& in : spec.inputs) {
        if (in.role != role || in.info.type != media::MediaType::Image) {
          continue;
        }
        VALTZ_ASSIGN(media::PixelSize sz, media::oriented_size(in.path));
        refs.push_back({in.path, sz,
                        in.info.frame.alpha != media::AlphaMode::None,
                        in.role == "base", in.hash});
      }
    }
    return refs;
  }

  // A Vidu S3 clip (catalog `shape` "vidu-s3", DESIGN §4y).
  static bool
  vidu_(const JobSpec& spec)
  {
    return jget<std::string>(jget(spec.model.engine, "vpipe",
                                  Json::object()),
                             "shape", "") == "vidu-s3";
  }

  // Its media, each a file vpipe reads (input roles "first", "reference",
  // "audio_guide", "source"): the pictures as readable_pictures_ makes
  // them -- the one that speaks with the look the request lays on it --
  // the sound and the clip as they are (a trimmed one drawn for the job).
  static Result<vp::ViduMedia>
  vidu_media_(const JobSpec& spec)
  {
    vp::ViduMedia m;
    std::vector<vp::RefImage> pics;
    for (const auto& in : spec.inputs) {
      if ((in.role == "first" || in.role == "reference") &&
          in.info.type == media::MediaType::Image) {
        VALTZ_ASSIGN(media::PixelSize sz, media::oriented_size(in.path));
        pics.push_back({in.path, sz,
                        in.info.frame.alpha != media::AlphaMode::None,
                        in.role == "first", in.hash});
      } else if (in.role == "audio_guide") {
        m.audio = in.path;
      } else if (in.role == "source") {
        m.video = in.path;
        m.video_sound = in.info.has_audio;
      }
    }
    // The one that speaks first, then those brought in, in order.
    std::ranges::stable_partition(pics, [](const vp::RefImage& r) {
      return r.base;
    });
    VALTZ_TRY(readable_pictures_(spec, pics));
    for (const auto& r : pics) {
      if (r.base && m.image.empty()) {
        m.image = r.path;
      } else {
        m.pictures.push_back(r.path);
      }
    }
    m.duration = jget(spec.params, "duration", 0.0);
    return m;
  }

  // A model whose edit reads its pictures BY FILE (catalog `shape`
  // "h3-image": P-H3-Image, through its encoder's `references` list).
  static bool
  by_file_(const JobSpec& spec)
  {
    return jget<std::string>(jget(spec.model.engine, "vpipe",
                                  Json::object()),
                             "shape", "") == "h3-image";
  }

  // Each picture as vpipe reads a file: a PNG or JPEG as it is; anything
  // else (a TIFF, a HEIC, a camera RAW) developed as Valtz develops it,
  // and the base with the look the request lays on it (params
  // "base_adjust", "base_crop") -- each written as a 16-bit PNG beside
  // the job's output.
  static Status
  readable_pictures_(const JobSpec& spec, std::vector<vp::RefImage>& refs)
  {
    for (std::size_t i = 0; i < refs.size(); ++i) {
      auto& r = refs[i];
      media::LayerPicture lp;
      lp.file = r.path;
      if (r.base) {
        lp.adjust = media::adjustments_from_json(
            jget(spec.params, "base_adjust", Json::object()));
        lp.crop = media::crop_from_json(
            jget(spec.params, "base_crop", Json::object()));
      }
      std::string ext = r.path.extension().string();
      std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      const bool plain = ext == ".png" || ext == ".jpg" || ext == ".jpeg";
      if (plain && lp.adjust.identity() && lp.crop.identity()) {
        continue;
      }
      const fs::path out = spec.output_dir /
          std::format("{}-picture-{}.png", spec.id.str(), i + 1);
      VALTZ_TRY(media::flatten_layers({lp}, out));
      VALTZ_ASSIGN(r.size, media::oriented_size(out));
      r.path = out;
    }
    return ok_status();
  }

  // The picture a clip opens on (input role "first") or ends on
  // ("last"), if it has one.
  static Result<std::optional<vp::RefImage>>
  keyframe_(const JobSpec& spec, std::string_view role)
  {
    for (const auto& in : spec.inputs) {
      if (in.role != role) {
        continue;
      }
      if (in.info.type != media::MediaType::Image) {
        return make_error(Code::InvalidArgument,
                          "a clip's keyframe can be a picture only");
      }
      VALTZ_ASSIGN(media::PixelSize sz, media::oriented_size(in.path));
      return std::optional<vp::RefImage>(vp::RefImage{
          in.path, sz, in.info.frame.alpha != media::AlphaMode::None,
          true, in.hash});
    }
    return std::optional<vp::RefImage>();
  }

  // A clip's REFERENCES (Ref2VA), in the order the model reads them:
  // its inputs "reference" and "continue", each with what the job
  // recorded of it (param "reference_media": its route, its trim, a
  // tail) -- a clip's span made frames of its own, a sound's seconds.
  // A window of a clip's kept latent (input role `role`, its window the
  // param `window` names), empty when the job carries none.
  static vp::LatentWindow
  latent_window_(const JobSpec& spec, std::string_view role,
                 const Json& window)
  {
    vp::LatentWindow w;
    for (const auto& in : spec.inputs) {
      if (in.role == role) {
        w.path = in.path;
        w.hash = in.hash;
        w.start = jget<std::int64_t>(window, "start", 0);
        w.count = jget<std::int64_t>(window, "count", 0);
        break;
      }
    }
    return w;
  }

  // The PICTURES PINNED at frames of the clip (inputs "pin", param "pins":
  // [{frame, steps}], one each in the inputs' order).
  static Result<std::vector<vp::PinMedia>>
  pin_media_(const JobSpec& spec)
  {
    std::vector<vp::PinMedia> out;
    const Json pins = jget(spec.params, "pins", Json::array());
    for (const auto& in : spec.inputs) {
      if (in.role != "pin") {
        continue;
      }
      if (in.info.type != media::MediaType::Image ||
          out.size() >= pins.size()) {
        return make_error(Code::InvalidArgument,
                          "a picture is pinned at a frame it names");
      }
      VALTZ_ASSIGN(media::PixelSize sz, media::oriented_size(in.path));
      const Json& p = pins[out.size()];
      vp::PinMedia m;
      m.picture = {in.path, sz, in.info.frame.alpha != media::AlphaMode::None,
                   true, in.hash};
      m.frame = jget(p, "frame", 0);
      m.steps = jget(p, "steps", 0);
      out.push_back(std::move(m));
    }
    if (out.size() != pins.size()) {
      return make_error(Code::InvalidArgument,
                        "a picture pinned is missing from the job");
    }
    return out;
  }

  // The CONTROL CLIP a clip follows (param "controlnet", input
  // "control": a clip, or a timeline drawn for the job), if it has one.
  static Result<std::optional<vp::ControlMedia>>
  control_media_(const JobSpec& spec)
  {
    if (!spec.params.contains("controlnet")) {
      return std::optional<vp::ControlMedia>();
    }
    vp::ControlMedia cm;
    for (const auto& in : spec.inputs) {
      const bool clip = in.info.type == media::MediaType::Video;
      if (in.role == "control") {
        if (!clip) {
          return make_error(Code::InvalidArgument,
                            "a control is a clip: this is none");
        }
        // The first, then the further ones, in the job's order.
        if (cm.clip.empty()) {
          cm.clip = in.path;
          cm.hash = in.hash;
        } else {
          cm.more_clips.push_back(in.path);
        }
      } else if (in.role == "inpaint") {
        if (!clip) {
          return make_error(Code::InvalidArgument,
                            "an inpainted clip is a clip: this is none");
        }
        cm.inpaint = in.path;
      } else if (in.role == "mask") {
        if (!clip && in.info.type != media::MediaType::Image) {
          return make_error(Code::InvalidArgument,
                            "an inpaint mask is a clip or a picture");
        }
        cm.mask = in.path;
        cm.mask_still = !clip;
      }
    }
    if (cm.inpaint.empty() != cm.mask.empty()) {
      return make_error(Code::InvalidArgument,
                        "an inpainted clip needs both the clip and its "
                        "mask");
    }
    if (cm.clip.empty() && cm.inpaint.empty()) {
      return make_error(Code::InvalidArgument,
                        "a clip following a control clip names no clip");
    }
    return std::optional<vp::ControlMedia>(std::move(cm));
  }

  // An FL2VA clip GUIDED through the tail of the clip it continues
  // (param "continue_guide", the clip input "continue"): its kept
  // latents' windows (inputs "continue_latent", "continue_audio_latent",
  // param "continue_latent"), else the tail's frames and sound to encode.
  static Result<std::optional<vp::GuideMedia>>
  guide_media_(const JobSpec& spec)
  {
    // A SOUND guiding the whole clip (param "audio_guide", input
    // "audio_guide": a sound, or a clip's sound), read from its start
    // for the clip's length.
    if (jget(spec.params, "audio_guide", false)) {
      for (const auto& in : spec.inputs) {
        if (in.role != "audio_guide") {
          continue;
        }
        if (!in.info.has_audio) {
          return make_error(Code::InvalidArgument,
                            "a clip is made to a sound: this has none");
        }
        vp::GuideMedia m;
        m.sound_only = true;
        m.held = jget(spec.params, "audio_held", false);
        m.audio = true;
        m.clip = in.path;
        m.hash = in.hash;
        const double fps = jget(spec.params, "fps", 24.0);
        const int frames = jget(spec.params, "frames", 124);
        m.duration_s = fps > 0 ? frames / fps : 0.0;
        return std::optional<vp::GuideMedia>(std::move(m));
      }
      return make_error(Code::InvalidArgument,
                        "a clip made to a sound names no sound");
    }
    const Json g = jget(spec.params, "continue_guide", Json());
    if (!g.is_object()) {
      return std::optional<vp::GuideMedia>();
    }
    const Json win = jget(spec.params, "continue_latent", Json::object());
    vp::GuideMedia m;
    m.latent = latent_window_(spec, "continue_latent",
                              jget(win, "video", Json::object()));
    m.audio_latent = latent_window_(spec, "continue_audio_latent",
                                    jget(win, "audio", Json::object()));
    for (const auto& in : spec.inputs) {
      if (in.role != "continue") {
        continue;
      }
      if (in.info.type != media::MediaType::Video) {
        return make_error(Code::InvalidArgument,
                          "a clip is continued from a clip");
      }
      m.clip = in.path;
      m.hash = in.hash;
      m.width = in.info.frame.width;
      m.height = in.info.frame.height;
      m.audio = in.info.has_audio;
      const double fps = in.info.frame_rate.num > 0
                             ? in.info.frame_rate.to_double()
                             : 24.0;
      // Its last `frames` frames (the controller's, in the clip's own),
      // up to where it ends.
      const std::int64_t total = in.info.frame_count;
      const std::int64_t want = jget<std::int64_t>(g, "frames", 22);
      const std::int64_t end =
          std::min<std::int64_t>(total, jget<std::int64_t>(g, "end",
                                                           total));
      m.first = std::max<std::int64_t>(0, end - want);
      m.count = end - m.first;
      m.start_s = static_cast<double>(m.first) / fps;
      m.duration_s = static_cast<double>(m.count) / fps;
    }
    if (m.clip.empty() && !m.kept()) {
      return make_error(Code::InvalidArgument,
                        "a guided clip names no clip it continues");
    }
    return std::optional<vp::GuideMedia>(std::move(m));
  }

  // A RefMod's members (DESIGN §4s) as references of their own, in its
  // order -- those `components` names ("all", "visual", "audio") -- each
  // latent written out for load-tensor into `scratch`.
  static Status
  refmod_members_(const JobInput& in, const Json& e, const fs::path& scratch,
                  std::size_t k, std::vector<vp::RefMedia>& out)
  {
    VALTZ_ASSIGN(const media::RefMod rm, media::read_refmod(in.path));
    const auto which = jget<std::string>(e, "components", "all");
    std::error_code ec;
    fs::create_directories(scratch, ec);
    for (std::size_t i = 0; i < rm.members.size(); ++i) {
      const auto& m = rm.members[i];
      if ((which == "visual" && !m.visual()) ||
          (which == "audio" && m.visual())) {
        continue;
      }
      VALTZ_ASSIGN(const media::Latent z, media::read_member(in.path, m));
      vp::RefMedia r;
      r.path = in.path;
      r.hash = in.hash;
      r.kind = m.kind;
      r.list = false;
      r.refmod = true;
      r.whole = true;
      r.alone = jget(e, "latents_only", false);
      r.latent.path = scratch / std::format("refmod{}-{}.vpt", k, i);
      r.latent.count = m.frames();
      // Named by the file's bytes and the member taken from it.
      r.latent.hash = ContentHash::of(std::format("{}:{}", in.hash.hex(),
                                                  i));
      VALTZ_TRY(media::write_vptensor(r.latent.path, z));
      out.push_back(std::move(r));
    }
    return ok_status();
  }

  static Result<std::vector<vp::RefMedia>>
  reference_media_(const JobSpec& spec, const fs::path& scratch)
  {
    const Json list = jget(spec.params, "reference_media", Json::array());
    // An FL2VA guide's clip is no reference.
    const bool guided = jget(spec.params, "continue_guide", Json())
                            .is_object();
    const Json win = jget(spec.params, "continue_latent", Json::object());
    std::vector<vp::RefMedia> out;
    std::size_t k = 0;
    for (const auto& in : spec.inputs) {
      if (in.role != "reference" && (in.role != "continue" || guided)) {
        continue;
      }
      const Json e = k < list.size() ? list[k] : Json::object();
      ++k;
      if (jget<std::string>(e, "kind", "") == "refmod") {
        VALTZ_TRY(refmod_members_(in, e, scratch, k, out));
        continue;
      }
      vp::RefMedia r;
      r.path = in.path;
      r.hash = in.hash;
      r.kind = jget<std::string>(e, "kind", "");
      r.list = jget<std::string>(e, "route", "list") == "list";
      r.audio = jget(e, "audio", false);
      r.continues = in.role == "continue";
      r.whole = jget(e, "whole", false);
      // Its own latents, carried (DESIGN §4e): kept when it was made.
      if (r.continues) {
        r.latent = latent_window_(spec, "continue_latent",
                                  jget(win, "video", Json::object()));
        r.audio_latent = latent_window_(spec, "continue_audio_latent",
                                        jget(win, "audio", Json::object()));
      }
      const media::Trim t = media::trim_from_json(
          jget(e, "trim", Json::object()));
      if (r.kind == "video") {
        r.width = in.info.frame.width;
        r.height = in.info.frame.height;
        const Rational rate = in.info.frame_rate.num > 0
                                  ? in.info.frame_rate
                                  : Rational{24, 1};
        r.fps = rate.to_double();
        const std::int64_t total = in.info.frame_count;
        std::int64_t first = 0;
        std::int64_t last = total > 0 ? total - 1 : -1;
        // A trim counted at another rate is moved onto the clip's.
        if (!t.identity()) {
          const double k2 = t.rate.num > 0 ? r.fps / t.rate.to_double()
                                           : 1.0;
          first = std::max<std::int64_t>(0, std::llround(t.in * k2));
          if (t.out >= 0) {
            const std::int64_t o = std::llround(t.out * k2);
            last = last >= 0 ? std::min(last, o) : o;
          }
        }
        // A clip continued: its last frames, up to where it ends.
        if (const std::int64_t tail = jget<std::int64_t>(e, "tail_frames",
                                                          0);
            tail > 0 && last >= 0) {
          first = std::max(first, last - tail + 1);
        }
        r.first = first;
        r.count = last >= first ? last - first + 1 : -1;
        r.start_s = static_cast<double>(first) / r.fps;
        r.duration_s = r.count > 0 ? static_cast<double>(r.count) / r.fps
                                   : 0.0;
      } else if (r.kind == "audio" && !t.identity() && t.rate.num > 0) {
        const double per = t.rate.to_double();
        const std::int64_t first = std::max<std::int64_t>(0, t.in);
        r.start_s = static_cast<double>(first) / per;
        if (t.out >= first) {
          r.duration_s = static_cast<double>(t.out - first + 1) / per;
        }
      }
      out.push_back(std::move(r));
    }
    return out;
  }

  // A movie's picture and sound, written apart, as one file. A graph
  // that made no sound (a family without a soundtrack) keeps its
  // picture alone. The scratch halves go either way; an export's sound
  // is its source, which stays.
  static Status
  join_clip_(const vp::BuiltGraph& g, std::string_view no_file,
             std::string_view software = {},
             const media::MadeFrom& made = {})
  {
    std::error_code ec;
    if (!fs::is_regular_file(g.video_part, ec)) {
      return make_error(Code::Engine, std::string(no_file));
    }
    Status st = ok_status();
    if (fs::is_regular_file(g.audio_part, ec)) {
      st = media::add_soundtrack(g.video_part, g.audio_part, g.output,
                                 g.audio_start, g.audio_duration, g.sound,
                                 software, made);
    } else {
      VALTZ_LOG_WARN("engine", "the clip has no soundtrack");
      fs::rename(g.video_part, g.output, ec);
      if (ec) {
        st = make_error(Code::Io, ec.message());
      } else if (!software.empty()) {
        if (auto s = media::stamp_software(g.output, software, false,
                                           made);
            !s.ok()) {
          VALTZ_LOG_WARN("engine", "{} not stamped: {}",
                         g.output.filename().string(), s.error().message);
        }
      }
    }
    fs::remove(g.video_part, ec);
    if (!g.audio_is_source) {
      fs::remove(g.audio_part, ec);
    }
    return st;
  }

  // What earlier jobs kept (DESIGN §4l), into the sources standing in
  // for their encoders: each port's beat as vpipe made it, then the end
  // of its stream -- a conditioning is one beat for every denoise.
  Status
  feed_kept_(vpipe::PipelineHandle& h, const vp::BuiltGraph& g,
             const std::map<std::string, vp::Kept>& kept,
             const std::function<bool()>& stopped)
  {
    const auto keep_going = [&] { return !stopped(); };
    for (const auto& io : g.encodings) {
      if (!io.fed) {
        continue;
      }
      const auto it = kept.find(io.key);
      if (it == kept.end()) {
        return make_error(Code::Internal, std::format(
            "kept encoding {} was not read", io.key));
      }
      for (const auto& p : io.ports) {
        const auto kp = std::ranges::find(it->second.ports, p.name,
                                          &vp::Kept::Port::name);
        if (kp == it->second.ports.end() || kp->list != p.list ||
            (!kp->list && kp->tensors.size() != 1)) {
          return make_error(Code::Corrupt, std::format(
              "kept encoding {} has no {}", io.key, p.name));
        }
        vp::SourceWriter src(h.stage(p.stage), keep_going);
        VALTZ_TRY(kp->list
                      ? src.push_kept_list(kp->tensors, kp->sidebands,
                                           kp->shared, kp->list_sideband)
                      : src.push_kept(*kp->tensors[0],
                                      kp->sidebands.empty()
                                          ? std::string_view()
                                          : kp->sidebands[0],
                                      !kp->shared.empty() &&
                                          kp->shared[0]));
        VALTZ_TRY(src.finish());
      }
      VALTZ_LOG_INFO("engine", "{}: kept from an earlier job, fed ({}, "
                     "{} KB)", io.what, io.key,
                     it->second.bytes() >> 10);
    }
    return ok_status();
  }

  // An encoder whose every output was tapped: kept under its key.
  void
  keep_tapped_(const vp::BuiltGraph& g,
               const std::map<std::string, vp::Kept::Port>& tapped)
  {
    for (const auto& io : g.encodings) {
      if (io.fed || !_cache) {
        continue;
      }
      vp::Kept k;
      for (const auto& p : io.ports) {
        const auto it = tapped.find(p.stage);
        if (it == tapped.end() || it->second.list != p.list ||
            (!p.list && (it->second.tensors.size() != 1 ||
                         !it->second.tensors[0]))) {
          k.ports.clear();
          break;
        }
        k.ports.push_back(it->second);
      }
      if (k.ports.size() != io.ports.size()) {
        continue;  // the encoder never finished: nothing to keep
      }
      auto st = vp::write_kept(_cache->staging_path(io.key), k);
      auto at = st.ok() ? _cache->commit(io.key)
                        : Result<fs::path>(st.error());
      if (!at.ok()) {
        VALTZ_LOG_WARN("engine", "{} not kept: {}", io.what,
                       at.error().message);
        continue;
      }
      VALTZ_LOG_INFO("engine", "{}: made and kept for later jobs ({}, "
                     "{} KB)", io.what, io.key, k.bytes() >> 10);
    }
  }

  // Decode each reference into a valtz-source lease and emit it. On a
  // failure the pipeline is stopped BEFORE the lease closes: closing
  // emits, and a stop turns that into a drop.
  //
  // F16, so what is deeper than 8 bits -- a 16-bit or float still, a
  // camera RAW's development, the adjustments laid on it -- reaches the
  // model's VAE intact: vpipe resamples F16 on the GPU in F16, and only
  // a vision tower that reads 8 bits rounds to them, inside vpipe.
  Status
  feed_references_(vpipe::PipelineHandle& h, const vp::BuiltGraph& g,
                   const std::function<void()>& fed,
                   const media::FramePreview* preview,
                   const std::function<bool()>& stopped)
  {
    // Each wait on a source asks it: a Stop -- an export's failed stage
    // -- ends the feeding even while a source is not answering. And the
    // job's counts are read meanwhile: a stage that holds its input for
    // minutes (SeedVR2 restoring a chunk) counts its own steps, which
    // went unread while the feeder waited.
    const auto keep_going = [&] {
      if (fed) {
        fed();
      }
      return !stopped();
    };
    for (const auto& f : g.references) {
      vp::SourceWriter src(h.stage(f.stage), keep_going);
      // What the samples mean, in vpipe's sideband colour keys
      // (common/beat-keys.h): BT.709 primaries, sRGB-encoded -- or
      // linear, for a file that keeps light. RGB samples, full range.
      const Json tags = {{"color_primaries", 1},
                         {"color_transfer", f.linear ? 8 : 13},
                         {"color_matrix", 0},
                         {"color_full_range", true}};
      const bool u8 = f.sample == media::Sample::U8;
      VALTZ_ASSIGN(auto lease, src.lease(
          u8 ? Tensor::DType::U8 : Tensor::DType::F16,
          {f.channels, f.size.height, f.size.width}, tags));
      // Drawn by the GPU straight into the lease's Metal buffer.
      auto st = media::decode_planar(
          f.path, f.size, f.channels, media::Fit::Crop, f.adjust,
          f.sample, lease.data(), lease.size(),
          f.linear ? media::Space::Linear : media::Space::Srgb, f.crop,
          {lease.mtl_buffer(), lease.mtl_offset()});
      if (!st.ok()) {
        _session->stop_pipeline(h);
        return st;
      }
      lease.commit();
      if (auto fin = src.finish(); !fin.ok()) {
        _session->stop_pipeline(h);
        return fin;
      }
    }
    // A guide's CLEANED FRAMES (DESIGN §4e): from their tensor file, a
    // beat each, the samples as they are -- f16, 0..1, as the video VAE
    // decoded them and the edit gave them back.
    if (!g.frames_stage.empty()) {
      VALTZ_ASSIGN(vp::TensorFile fr, vp::read_tensor_file(g.frames_file));
      if (fr.dtype != vp::TensorFile::kF16 || fr.dims.size() != 4 ||
          fr.dims[1] != 3) {
        _session->stop_pipeline(h);
        return make_error(Code::InvalidArgument,
                          "a guide's frames are f16 [T, 3, h, w]");
      }
      vp::SourceWriter src(h.stage(g.frames_stage), keep_going);
      const Json tags = {{"color_primaries", 1},
                         {"color_transfer", 13},
                         {"color_matrix", 0},
                         {"color_full_range", true}};
      const std::size_t each = fr.bytes.size() /
                               static_cast<std::size_t>(fr.dims[0]);
      for (std::int64_t t = 0; t < fr.dims[0]; ++t) {
        VALTZ_ASSIGN(auto lease, src.lease(
            Tensor::DType::F16, {3, fr.dims[2], fr.dims[3]}, tags));
        if (lease.size() < each) {
          _session->stop_pipeline(h);
          return make_error(Code::Engine, "a frame's lease is too small");
        }
        std::memcpy(lease.data(), fr.bytes.data() + t * each, each);
        lease.commit();
        fed();
      }
      if (auto fin = src.finish(); !fin.ok()) {
        _session->stop_pipeline(h);
        return fin;
      }
    }
    // A clip fed frame by frame (an export with a look): each frame
    // decoded with its look straight into a leased beat. A cancel stops
    // it between frames.
    if (g.movie) {
      const vp::MovieFeed& m = *g.movie;
      vp::SourceWriter src(h.stage(m.stage), keep_going);
      std::optional<vp::SourceWriter::Lease> lease;
      const bool u8 = m.sample == media::Sample::U8;
      // GATED (an upscaler, MovieFeed::Gate): consecutive groups, each
      // fed only once the groups before it -- but `ahead`, and the `lag`
      // frames the restorer holds back -- have come out past the tap.
      // Waiting, the job still reports and still hears a cancel.
      const vp::MovieFeed::Gate& gate = m.gate;
      const bool gated = gate.group > 0;
      std::int64_t group = 0;     // the group being fed
      int in_group = 0;           // its frames fed so far
      const auto lease_raw = [&]() -> Status {
        VALTZ_ASSIGN(auto l, src.lease(
            u8 ? Tensor::DType::U8 : Tensor::DType::F16,
            {3, m.size.height, m.size.width}, m.tags));
        lease = std::move(l);
        return ok_status();
      };
      // How many groups it may run ahead now: up to `gate.ahead` while
      // the memory left holds twice a group per group ahead, and a
      // reserve -- sensed at each group, the graph running. The second
      // group waits for the first: before then nothing is loaded, and
      // the memory left says nothing. VALTZ_UPSCALE_AHEAD forces it.
      int said_ahead = -1;
      const auto ahead_now = [&]() -> int {
        int a = gate.ahead;
        std::uint64_t room = 0;
        if (const char* f = std::getenv("VALTZ_UPSCALE_AHEAD")) {
          a = std::max(0, std::atoi(f));
        } else if (group <= 1 || gate.group_bytes == 0) {
          a = 0;
        } else if (a > 0) {
          constexpr std::uint64_t kReserve = 2ull << 30;
          room = models::reclaimable_ram_bytes();
          const std::uint64_t fit =
              room > kReserve ? (room - kReserve) / (2 * gate.group_bytes)
                              : 0;
          a = static_cast<int>(std::min<std::uint64_t>(a, fit));
        }
        if (a != said_ahead) {
          if (room > 0) {
            VALTZ_LOG_INFO("upscale", "group {}: {} ahead ({} MB "
                           "reclaimable, a group ~{} MB)", group, a,
                           room >> 20, gate.group_bytes >> 20);
          } else {
            VALTZ_LOG_INFO("upscale", "group {}: {} ahead (not sensed)",
                           group, a);
          }
          said_ahead = a;
        }
        return a;
      };
      // A group full: the next one starts once enough has come out --
      // the groups before it but those ahead, less what the restorer
      // holds back (frames short of a chunk, or of a clip).
      const auto next_group = [&]() -> Status {
        if (!gated || in_group < gate.group) {
          return ok_status();
        }
        ++group;
        in_group = 0;
        const std::int64_t done = group - ahead_now();
        const std::int64_t frames = done * gate.group - gate.lag;
        if (done > 0 && frames > 0) {
          const auto want = static_cast<std::uint64_t>(frames);
          VALTZ_ASSIGN(auto n, vp::tap_wait(h.stage(gate.tap), want, [&] {
            fed();
            return !stopped();
          }));
          if (n.passed < want && n.eos) {
            return make_error(Code::Engine, std::format(
                "the upscaler stopped after {} frames (see the log)",
                n.passed));
          }
        }
        return ok_status();
      };
      const auto lease_frame =
          [&](std::int64_t) -> Result<media::FrameBuffer> {
            if (stopped()) {
              return make_error(Code::Cancelled, "cancelled");
            }
            VALTZ_TRY(next_group());
            VALTZ_TRY(lease_raw());
            return media::FrameBuffer{
                lease->data(), lease->size(),
                {lease->mtl_buffer(), lease->mtl_offset()}};
          };
      const auto frame_done = [&](std::int64_t) -> Status {
        lease->commit();
        lease.reset();
        ++in_group;
        fed();
        return ok_status();
      };
      // A stack drawn whole, or the clip with its look.
      Status st = m.stack
          ? media::decode_movie_stack(*m.stack, m.rate, m.first, m.count,
                                      m.size, lease_frame, frame_done,
                                      preview,
                                      m.color ? &*m.color : nullptr)
          : media::decode_movie(m.path, m.adjust, m.crop, m.rate, m.first,
                                m.count, m.size, lease_frame, frame_done,
                                preview, m.sample);
      // The last group goes as short as it is: the restorer pads the
      // source's end itself and drops what the padding makes.
      if (st.ok()) {
        st = src.finish();
      }
      if (!st.ok()) {
        _session->stop_pipeline(h);
        return st;
      }
    }
    // A clip read sparse (a summary): a frame at each mark, drawn small
    // straight into a leased beat, its time in its sideband. A cancel
    // stops it between frames.
    if (g.samples) {
      const vp::SampleFeed& sf = *g.samples;
      vp::SourceWriter src(h.stage(sf.stage), keep_going);
      std::optional<vp::SourceWriter::Lease> lease;
      const auto target =
          [&](std::int64_t, double t) -> Result<media::FrameBuffer> {
            if (stopped()) {
              return make_error(Code::Cancelled, "cancelled");
            }
            // Its time, as vpipe's own stages tag a frame's.
            VALTZ_ASSIGN(auto l, src.lease(
                Tensor::DType::U8, {3, sf.size.height, sf.size.width},
                {{"pts_us", static_cast<std::uint64_t>(
                                std::llround(std::max(0.0, t) * 1e6))}}));
            lease = std::move(l);
            return media::FrameBuffer{lease->data(), lease->size(), {}};
          };
      const auto done = [&](std::int64_t) -> Status {
        lease->commit();
        lease.reset();
        fed();
        return ok_status();
      };
      Status st = media::sample_movie(sf.path, sf.every, sf.size, target,
                                      done);
      if (st.ok()) {
        st = src.finish();
      }
      if (!st.ok()) {
        _session->stop_pipeline(h);
        return st;
      }
    }
    // The base's EXIF, for the result: ONE beat whatever it holds --
    // save-image reads one per image, so a base without EXIF still
    // sends an (empty) object.
    if (!g.exif_from.empty()) {
      vp::SourceWriter src(h.stage(vp::kExifSource), keep_going);
      Json meta = Json::object();
      const auto block = media::exif_block_for(
          g.exif_from, {g.width, g.height});
      if (!block.empty()) {
        meta[vp::kExifKey] = base64(block);
      }
      Status st = src.emit(meta);
      if (st.ok()) {
        st = src.finish();
      }
      if (!st.ok()) {
        _session->stop_pipeline(h);
        return st;
      }
    }
    return ok_status();
  }

  vpipe::SessionIntf*     _session = nullptr;
  std::string             _desc = "vpipe";
  cache::CacheStore*      _cache = nullptr;  // kept encodings; may be null
  double                  _keep_models = 0;   // s a job's models are kept
  Json                    _backends = Json::array();  // backends()
  mutable std::mutex      _mu;
  std::condition_variable _cv;
  bool                    _stop = false;
  Lane                    _work{"work"};
  Lane                    _exports{"exports"};
  Lane                    _downloads{"downloads"};
  std::mutex              _err_mu;  // the lanes' run_error
  std::once_flag                        _monitor_once;
  std::unique_ptr<vpipe::SystemMonitor> _monitor;
  // throughput(): the highest reading, and how far its scan has gone.
  std::mutex                            _flops_mu;
  double                                _flops_peak = 0;
  std::array<FlopsHold, 2>              _flops_hold;  // the GPU's, the ANE's
  bool                                  _regenerates = false;
  bool                                  _regenerates_ic = false;
  bool                                  _controlnet = false;
  bool                                  _interpolates = false;
  bool                                  _depth = false;
  bool                                  _pose = false;
  bool                                  _normals = false;
  bool                                  _clay = false;
  bool                                  _mesh = false;
  bool                                  _gaussians = false;
  bool                                  _edges = false;
  bool                                  _remux = false;
  bool                                  _tracks_beats = false;
  bool                                  _trains_loras = false;
  // The running job whose stage takes commands (a LoRA's training),
  // under _cmd_mu.
  std::mutex                            _cmd_mu;
  JobId                                 _cmd_job;
  vpipe::StageHandle                    _cmd_stage{};
  bool                                  _relays = false;
  bool                                  _seedvr2 = false;
  bool                                  _kandinsky_sr = false;
  bool                                  _scene_gaussians = false;
  bool                                  _moving_gaussians = false;
  bool                                  _esrgan = false;
  bool                                  _vidu = false;
  bool                                  _vidu_previews = false;
  bool                                  _splits_dit = false;
  fs::path                              _plugin_path;
  std::once_flag                        _traffic_once;
  valtz::exchange::TpTrafficFn          _traffic = nullptr;
  bool                                  _splits_decode = false;
  bool                                  _parts_apart = false;
  bool                                  _kf_with_refs = false;
  bool                                  _ctl_beside = false;
  bool                                  _ctl_several = false;
  bool                                  _pins = false;
  bool                                  _pixel_drafts = false;
  bool                                  _second_passes = false;
  bool                                  _second_pass_grids = false;
  bool                                  _spark = false;
  bool                                  _video_attention = false;
  bool                                  _da3_picture = false;
  std::vector<std::string>              _split_families;
  std::uint64_t                         _flops_scanned = 0;
  // The wired limit (set_wired_limit_mb), under _mu: the one asked (0
  // vpipe's own), vpipe's own here, and whether a lower one waits.
  std::uint64_t                         _wired_asked = 0;
  std::uint64_t                         _wired_auto_mb = 0;
  bool                                  _wired_pending = false;
};

}

std::string
linked_engine_software()
{
  return std::format("Vpipe {} {}", vpipe::vpipe_version_number(),
                     vpipe::vpipe_build_hash());
}

std::unique_ptr<Engine>
make_vpipe_engine(const EngineConfig& cfg)
{
  auto e = std::make_unique<VpipeEngine>(cfg);
  if (!e->available()) {
    return make_null_engine();
  }
  return e;
}

}
