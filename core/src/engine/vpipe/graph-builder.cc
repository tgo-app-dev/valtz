#include "engine/vpipe/graph-builder.h"
#include "engine/vpipe/encoding-cache.h"
#include "engine/vpipe/job-progress.h"

#include "valtz/assist/video-summary.h"
#include "valtz/base/log.h"
#include "valtz/base/version.h"
#include "valtz/models/tuning.h"
#include "valtz-vpipe/exchange.h"

#include "generative-models/far-memory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <set>
#include <tuple>

namespace valtz::engine::vp {

namespace fs = std::filesystem;

namespace {

// The helper's K/V pages, as its chat and a video summary both load it:
// the page sizing is part of vpipe's model cache key, so alike, a model
// kept warm by one is handed to the other. 16 tokens a page (text-chat's
// own), as many as the job's "context_tokens" -- the model's own
// (Qwen3.5's and 3.8's 262,144) as far as the Mac's memory holds its K/V,
// models::helper_context. The pages ARE its context: 65,536 for every
// Mac had cut an agent's long session at a quarter of the model's; that
// many still for a model whose config says none. Qwen's pool grows as it
// fills, so the cap costs nothing until the tokens come.
constexpr int kHelperPageTokens = 16;
// Qwen3-VL's video_max_pixels, as its repos' preprocessor configs set it:
// the pixels of one video's frames, summed, its processor reads.
constexpr std::int64_t kVideoMaxPixels = 25165824;
constexpr int kHelperDefaultTokens = 65536;

int
helper_max_pages(const JobSpec& job)
{
  const std::int64_t tokens = std::max<std::int64_t>(
      1, jget<std::int64_t>(job.params, "context_tokens",
                            kHelperDefaultTokens));
  return static_cast<int>((tokens + kHelperPageTokens - 1) /
                          kHelperPageTokens);
}

// A picture's models kept BUILT between jobs (DESIGN §4n): vpipe hands
// the text encoder, the DiT and its VAE to its model manager as the
// graph goes, where the box has room for them, and the next graph asking
// for the same checkpoint and settings takes them back resident -- a
// Qwen-Image 2.1 Turbo picture's 0.85 s of blocks read back, 0.69 s of
// VAE built and, for new words, 1.7 s of encoder loaded. How long: the
// engine's, by the Mac (param "keep_models", seconds; 0 lets them go).
double
keep_models_s(const JobSpec& job)
{
  return std::max(0.0, jget(job.params, "keep_models", 0.0));
}

Json
port(std::string_view src, int oport = 0)
{
  return {{"src", std::string(src)}, {"oport", oport}};
}

Json
unwired()
{
  return port("", 0);
}

// Favor's acceleration options (settled tuning, models/tuning.h) as the
// generating stage spells them -- the keys of vpipe's acceleration
// vocabulary; a recipe from before them has none.
Json
accel_from(const Json& t)
{
  Json out = Json::object();
  for (const char* k : {"sol_attn", "sol_tau", "sage_attn", "i8_gemm",
                        "motion_cache", "ane_ffn", "ane_qkv"}) {
    if (t.is_object() && t.contains(k)) {
      out[k] = t[k];
    }
  }
  // A threshold a STEP (H3's schedule, "1,1.5,1.75": tuning.h) is vpipe's
  // `sol_tau_steps`, its first entry the `sol_tau` beside it.
  if (t.is_object() && t.contains("sol_tau") && t["sol_tau"].is_string()) {
    const auto steps = t["sol_tau"].get<std::string>();
    out["sol_tau"] = std::strtod(steps.c_str(), nullptr);
    out["sol_tau_steps"] = steps;
  }
  // Sol's exact flavour, only with Sol on: diag is vpipe's own, so a job
  // without it has the graph it always had. (A vpipe from before it
  // ignores the key -- and runs diag.)
  if (jget(t, "sol_attn", false) &&
      jget<std::string>(t, "sol_threshold", "diag") == "exact") {
    out["sol_threshold"] = "exact";
  }
  // Spark-Attn (Sol's alternative, H3's), only on -- and never beside
  // Sol, which vpipe refuses: the settled tuning has one or the other.
  // Its share and its parts only where they are not vpipe's own, so a job
  // at the release's settings names the switch alone.
  if (jget(t, "spark_attn", false) && !jget(t, "sol_attn", false)) {
    out["spark_attn"] = true;
    if (t.contains("spark_topk") && t["spark_topk"].is_number()) {
      out["spark_topk"] = t["spark_topk"].get<double>();
    }
    const auto mode = jget<std::string>(t, "spark_mode", "full");
    if (mode != "full") {
      out["spark_mode"] = mode;
    }
  }
  // The int8 GEMMs' tier, only with them on and only when it is not the
  // one vpipe runs anyway: an Accurate job's graph is as it always was. (A
  // vpipe from before the tiers ignores the key -- and runs Accurate.)
  const auto tier = jget<std::string>(t, "i8_gemm_tier", "accurate");
  if (jget(t, "i8_gemm", false) && tier != "accurate") {
    out["i8_gemm_tier"] = tier;
  }
  // VDN's reach (vpipe's `vdn_range`: its softmax half, in chunks either
  // side), with VDN on only -- the branch itself is the config stage's.
  // (A vpipe from before it ignores the key -- and runs the checkpoint's.)
  if (jget(t, "vdn", false) && t.contains("vdn_range") &&
      t["vdn_range"].is_number()) {
    out["vdn_range"] = t["vdn_range"].get<int>();
  }
  // ...and a reach a STEP ("2,1,1": tuning.h) is vpipe's `vdn_range_steps`,
  // its first entry the `vdn_range` beside it. (A vpipe from before it
  // ignores the list -- and runs that first reach every step.)
  if (jget(t, "vdn", false) && t.contains("vdn_range") &&
      t["vdn_range"].is_string()) {
    const auto steps = t["vdn_range"].get<std::string>();
    out["vdn_range"] = static_cast<int>(std::strtol(steps.c_str(), nullptr,
                                                    10));
    out["vdn_range_steps"] = steps;
  }
  // The Neural Engine's modules in int8, only on and only with its
  // feed-forward on (alone it means nothing to vpipe); its tier only when
  // it is not the one vpipe runs anyway, token. (A vpipe from before them
  // ignores both keys -- and builds the modules fp16.)
  // Its share of the rows LOCKED (Settings › General › Reproducibility,
  // Controller::stamp_reproducible_): vpipe pins it, no balancer moving it
  // by timing. Only with the feed-forward on, where it means something.
  if (jget(t, "ane_ffn", false) && t.contains("ane_rows") &&
      t["ane_rows"].is_number()) {
    out["ane_rows"] = t["ane_rows"].get<double>();
  }
  if (jget(t, "ane_ffn", false) && jget(t, "ane_int8", false)) {
    out["ane_int8"] = true;
    const auto ane_tier = jget<std::string>(t, "ane_int8_tier", "token");
    if (ane_tier != "token") {
      out["ane_int8_tier"] = ane_tier;
    }
  }
  // SageAttention's int8 P*V, only on, and only with SageAttention: a job
  // without it has the graph it always had. (A vpipe from before it
  // ignores the key -- and runs SageAttention alone.)
  if (jget(t, "sage_attn", false) && jget(t, "sage_pv8", false)) {
    out["sage_pv8"] = true;
    // ...on every row, H3's prompt and soundtrack too.
    if (jget(t, "sage_pv8_all_rows", false)) {
      out["sage_pv8_all_rows"] = true;
    }
  }
  return out;
}

// The job's own (the recipe's "tuning").
Json
accel_of(const JobSpec& job)
{
  return accel_from(jget(job.params, "tuning", Json::object()));
}

// Favor's CODEC int8 (tuning `vae_i8_gemm`, `vae_i8_gemm_tier`) as
// vae-decode and vae-encode spell it: their own `i8_gemm` and tier. Empty
// when off, so an f16 job's graph -- and its kept latents' key -- are as
// they always were. (A vpipe whose codec has no int8 ignores both.)
Json
codec_accel_of(const JobSpec& job)
{
  const Json t = jget(job.params, "tuning", Json::object());
  Json out = Json::object();
  if (jget(t, "vae_i8_gemm", false)) {
    out["i8_gemm"] = true;
    const auto tier = jget<std::string>(t, "vae_i8_gemm_tier", "accurate");
    if (tier != "accurate") { out["i8_gemm_tier"] = tier; }
  }
  return out;
}

// A family's OWN options (catalog `engine.vpipe.options`: an
// extension's knobs, models/tuning.h) as its stages take them: each value
// the recipe's tuning settled, into the stage the option names --
// "generate" (the default) or "config" (the family's config stage).
Json
declared_of(const JobSpec& job, std::string_view where)
{
  const Json t = jget(job.params, "tuning", Json::object());
  Json out = Json::object();
  for (const auto& o : jget(jget(job.model.engine, "vpipe", Json::object()),
                            "options", Json::array())) {
    const auto key = jget<std::string>(o, "key", "");
    if (!key.empty() &&
        jget<std::string>(o, "stage", "generate") == where &&
        t.is_object() && t.contains(key)) {
      out[key] = t[key];
    }
  }
  return out;
}

Json
stage(std::string_view id, std::string_view type, Json iports, Json config)
{
  return {{"id", std::string(id)},
          {"type", std::string(type)},
          {"iports", std::move(iports)},
          {"config", std::move(config)}};
}

// The person's SAMPLER (Favor's Custom `sampler`, models/tuning.h): the
// integrator vpipe's `diffusion-sampler-select` hands the generating
// stage on its sampler port (3), pushed onto `stages`; unwired for
// "auto" or none, so such a job's graph is as it always was -- the
// model's own (Euler, or an adapter's contract). `seed` is its re-noise
// seed (DPM++ SDE's, the re-noising step's), 0 where the stage draws it
// from the job's own (MiniMax H3).
Json
sampler_port(const JobSpec& job, Json& stages, std::int64_t seed)
{
  const auto method = jget<std::string>(
      jget(job.params, "tuning", Json::object()), "sampler", "auto");
  if (method.empty() || method == "auto") { return unwired(); }
  Json cfg = {{"method", method}};
  if (seed != 0) { cfg["seed"] = seed; }
  stages.push_back(stage("sampler-select", "diffusion-sampler-select",
                         Json::array(), cfg));
  return port("sampler-select");
}

// A schedule AS RUN from the job's tuning (Favor's Custom `sigmas`,
// `video_sigmas`, `audio_sigmas`: "1,0.9,...,0", settled by
// models/tuning.cc), as vpipe's stages take it -- the same text; "" for
// none.
std::string
run_sigmas_of(const JobSpec& job, const char* key)
{
  return jget<std::string>(jget(job.params, "tuning", Json::object()), key,
                           "");
}

// The text encoder's and the VAE's WEIGHTS where they are linked apart
// (Draw Things checkpoints: ModelRef::encoder_weights / vae_weights), on
// the stage that reads them -- its config, tokenizer and latent
// statistics still hf_dir's.
Json
with_encoder(Json cfg, const JobSpec& job)
{
  if (!job.model.encoder_weights.empty()) {
    cfg["encoder_dir"] = job.model.encoder_weights.string();
  }
  return cfg;
}

Json
with_vae(Json cfg, const JobSpec& job)
{
  if (!job.model.vae_weights.empty()) {
    cfg["vae_dir"] = job.model.vae_weights.string();
  }
  return cfg;
}

// How a clip Valtz makes is kept: the job's "intermediate" (the
// project's, OutputSettings) -- vpipe's codec, the file's extension, its
// sound's. One not known (a newer Valtz's) is the default, ProRes 422 HQ.
// Its writers ask for no alpha: what a model or a restorer makes is
// opaque, and a ProRes 4444 then has no alpha plane (DESIGN §15 0zo:
// before it, vpipe's writer coded one of 1s, the encoder fed RGBA).
struct ClipFormat {
  std::string       codec;
  std::string_view  ext;
  media::SoundCodec sound;
};

ClipFormat
clip_format(const JobSpec& job)
{
  std::string f = jget<std::string>(job.params, "intermediate", "");
  if (!media::is_intermediate_format(f)) {
    f = std::string(media::kDefaultIntermediate);
  }
  const bool prores = media::is_prores(f);
  return {f, prores ? "mov" : "mp4",
          prores ? media::SoundCodec::Pcm : media::SoundCodec::Aac};
}

// A movie export's writer (avf-save-video) as the request's ENCODING
// asks (engine::VideoEncoding, param "video"): its codec -- a ProRes
// flavour, HEVC 8-bit -- and H.264's / HEVC's rate, keyframes, B-frames,
// profile, level and entropy coding; the keyframe interval from seconds
// at `fps`.
Json
video_writer(Json write, const Json& params, std::string_view format,
             double fps)
{
  const VideoEncoding e = video_encoding_from_json(
      jget(params, "video", Json::object()));
  write["codec"] = video_codec(format, e);
  if (format.starts_with("prores")) {
    return write;
  }
  if (e.bitrate > 0) { write["bitrate"] = e.bitrate; }
  if (e.max_bitrate > 0) { write["max_bitrate"] = e.max_bitrate; }
  if (e.quality > 0) { write["quality"] = e.quality; }
  if (e.keyframe_seconds > 0 && fps > 0) {
    write["keyframe_interval"] = std::max<std::int64_t>(
        1, std::llround(e.keyframe_seconds * fps));
  }
  if (e.b_frames >= 0) {
    write["frame_reordering"] = e.b_frames > 0 ? "on" : "off";
  }
  if (format == "h264") {
    if (!e.profile.empty()) { write["profile"] = e.profile; }
    if (!e.level.empty()) { write["level"] = e.level; }
    if (!e.entropy.empty()) { write["entropy"] = e.entropy; }
  }
  return write;
}

// The run-time LoRAs on the stage that takes them -- generate-image, an
// H3 config beat: `lora` the first, `lora2` .. `lora8` the slots after it,
// each at its strength ("lora_scale", "lora<k>_scale"). A slot is its
// index in vpipe (a strength is addressed by it), so one left empty keeps
// its place.
void
lay_loras(Json& cfg, const JobSpec& job, int pass = 0)
{
  // Of a clip's two passes, `pass`'s: a slot that names the other
  // ("lora_pass", "lora2_pass") is left out.
  const auto runs = [&](const std::string& key) {
    const int own = jget(job.params, (key + "_pass").c_str(), 0);
    return pass == 0 || own == 0 || own == pass;
  };
  // Its strength -- in the second pass, the one recorded for it.
  const auto strength = [&](const std::string& key) {
    const double own = jget(job.params, (key + "_scale").c_str(), 1.0);
    return pass == 2
               ? jget(job.params, (key + "_second_scale").c_str(), own)
               : own;
  };
  if (!job.model.lora.empty() && runs("lora")) {
    cfg["lora"] = job.model.lora.string();
    cfg["lora_scale"] = strength("lora");
  }
  const std::size_t more = std::min<std::size_t>(
      job.model.more_loras.size(), kLoraSlots - 1);
  for (std::size_t i = 0; i < more; ++i) {
    const auto& f = job.model.more_loras[i];
    if (f.empty()) {
      continue;
    }
    const std::string key = std::format("lora{}", i + 2);
    if (!runs(key)) {
      continue;
    }
    cfg[key] = f.string();
    cfg[key + "_scale"] = strength(key);
  }
}

// A second pass runs a grid that says where its last steps start: a
// method's on here (catalog `two_pass.methods`, its `grid`).
bool
second_grid(const Json& vp, const Json& tuned)
{
  const Json methods = jget(jget(vp, "two_pass", Json::object()), "methods",
                            Json::object());
  for (auto it = methods.begin(); it != methods.end(); ++it) {
    if (jget(it.value(), "grid", false) &&
        jget(tuned, it.key().c_str(), false)) {
      return true;
    }
  }
  return false;
}

// DIALS (Favor's Custom, MiniMax H3): vpipe's `dials` rows on the config
// stage, each file at its strength. A SCHEDULE -- strengths over the
// clip's time, x 0..1 -- goes as vpipe's time curve: the row at S, the
// largest strength asked, its keys strength / S in normalized time,
// linear between them. (A curve's value blends the undialled forward
// with the dialled one; within -1..1 that tracks the strength asked,
// where past it would extrapolate.) `clip`: a picture takes constants
// alone (one frame: vpipe refuses a curve there).
void
lay_dials(Json& cfg, const JobSpec& job, bool clip)
{
  const Json t = jget(job.params, "tuning", Json::object());
  Json rows = Json::array();
  for (const auto& d : jget(t, "dials", Json::array())) {
    const auto path = jget<std::string>(d, "path", "");
    if (path.empty() || !jget(d, "on", false)) {
      continue;
    }
    const Json pts = jget(d, "points", Json::array());
    if (clip && pts.is_array() && pts.size() >= 2) {
      double most = 0;
      for (const auto& p : pts) {
        most = std::max(most, std::abs(p[1].get<double>()));
      }
      if (most <= 0) {
        continue;
      }
      Json keys = Json::array();
      for (const auto& p : pts) {
        keys.push_back(Json::array({p[0].get<double>(),
                                    p[1].get<double>() / most}));
      }
      rows.push_back({{"dial", path}, {"strength", most},
                      {"time", {{"type", "keys"},
                                {"points", std::move(keys)},
                                {"unit", "normalized"},
                                {"interp", "linear"}}}});
      continue;
    }
    const double s = jget(d, "strength", 0.0);
    if (s != 0) {
      rows.push_back({{"dial", path}, {"strength", s}});
    }
  }
  if (!rows.empty()) {
    cfg["dials"] = std::move(rows);
  }
}

// Merge `over` into `base` (shallow).
Json
merged(Json base, const Json& over)
{
  if (!base.is_object()) {
    base = Json::object();
  }
  if (over.is_object()) {
    for (auto it = over.begin(); it != over.end(); ++it) {
      base[it.key()] = it.value();
    }
  }
  return base;
}

namespace ex = valtz::exchange;

// A valtz-sink on `src`. Previews keep only the newest frame -- the
// denoise loop never waits for the UI; everything else is queued, so no
// text is lost and a slow reader back-pressures the producer instead.
// Where the decoder reads its VAE: the model's (model-select), or a
// community one of Favor's Custom -- its own model-select source, so the
// DiT stages keep pointing at the model (vae-decode's `hf_dir` doc).
std::string
vae_source(const JobSpec& job, Json& stages)
{
  if (job.model.vae.empty()) {
    return "model-select";
  }
  // Laid once, however many decoders read it (a regenerated clip's
  // draft and its refine).
  for (const Json& s : stages) {
    if (jget<std::string>(s, "id", "") == "vae-select") {
      return "vae-select";
    }
  }
  stages.push_back(stage("vae-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.vae.string()}}));
  return "vae-select";
}

Json
sink(std::string_view id, Json src, bool latest_only)
{
  Json cfg = {{ex::kSinkPolicy, latest_only ? ex::kSinkPolicyLatest
                                            : ex::kSinkPolicyQueue},
              {ex::kSinkDepth, latest_only ? 1 : 64}};
  return stage(id, ex::kSinkType, Json::array({std::move(src)}),
               std::move(cfg));
}

// Round to the family's alignment (`vpipe.align`, 16 unless the latent
// grid needs more: Qwen-Image-2.1 wants an even grid, i.e. 32).
int
round_to(int v, int align)
{
  return std::max(align, (v + align / 2) / align * align);
}

// Up to the next multiple of `align`.
int
ceil_to(int v, int align)
{
  return std::max(align, (v + align - 1) / align * align);
}

// tensor-list's declared item ports: the most pictures one list holds.
constexpr int kMaxListItems = 10;

// The most pixels a picture is fed at: past this it is shrunk while it
// is decoded (memory), and the graph's Lanczos resample does the rest.
constexpr double kMaxFeedArea = 16.0 * 1024 * 1024;

// The picture a feed hands over: the crop's canvas when the picture is
// cropped (at the picture's own scale), else the picture.
media::PixelSize
picture_size(media::PixelSize own, const media::Crop& crop)
{
  if (crop.identity()) {
    return own;
  }
  const auto p = media::crop_placement(crop, own.width, own.height);
  return {std::max(1, static_cast<int>(std::lround(p.canvas_w))),
          std::max(1, static_cast<int>(std::lround(p.canvas_h)))};
}

// `sz`'s aspect at `area` pixels, each axis floored to `align`: floored
// so that the area never exceeds a budget the model enforces.
media::PixelSize
fit_area(media::PixelSize sz, double area, int align)
{
  const double k = std::sqrt(area / (static_cast<double>(sz.width) *
                                     sz.height));
  auto axis = [&](double v) {
    return std::max(align, static_cast<int>(v * k) / align * align);
  };
  return {axis(sz.width), axis(sz.height)};
}

// The size a model was trained at for an aspect (catalog `reference_fit`
// "trained_size", `trained_area`): Bria's get_image_size for Fibo 2.0, as
// its pipeline crops each picture -- of the sides divisible by `multiple`,
// at least four of it, within 10% of `area`, the one cropping least from
// a picture of that aspect, then the one nearest `area`, then the wider.
// About any area: Bria's 1 and 4 megapixels, or another (vpipe's
// size-about-area, image-resample `crop_to_area`).
media::PixelSize
trained_size(double aspect, double area, int multiple)
{
  const long long a0 = static_cast<long long>(area);
  const long long m = multiple, lo = 4 * m;
  media::PixelSize best{0, 0};
  double best_crop = 0;
  long long best_dist = 0;
  bool have = false;
  for (long long w = lo; w < 2 * a0 / lo; w += m) {
    // Only the heights whose area is near it: at 4 megapixels the whole
    // range is millions of sides. The window below still decides.
    const long long h0 = std::max(
        lo, static_cast<long long>(0.9 * area / static_cast<double>(w)) /
                m * m);
    for (long long h = h0; h < 2 * a0 / w; h += m) {
      const long long a = w * h;
      if (a > 1.1 * area) { break; }
      if (a < 0.9 * area) { continue; }
      const double r = static_cast<double>(w) / static_cast<double>(h);
      // Compared at nine decimals, as the reference rounds them.
      const double crop =
          std::nearbyint((1.0 - std::min(r / aspect, aspect / r)) * 1e9) /
          1e9;
      const long long dist = std::llabs(a - a0);
      if (!have || crop < best_crop ||
          (crop == best_crop &&
           (dist < best_dist || (dist == best_dist && w > best.width)))) {
        best = {static_cast<int>(w), static_cast<int>(h)};
        best_crop = crop;
        best_dist = dist;
        have = true;
      }
    }
  }
  return best;
}

// Text-to-image and edit share one graph. An edit adds, per picture, a
// valtz-source the engine fills at the picture's own size, an
// `image-resample` that fits it (Lanczos), a vae-encode of the fitted
// picture for the DiT, and -- where the family's text encoder sees
// pictures -- the SAME fitted picture into the conditioner. One resize
// feeds both: Qwen-Image-2.1's DiT drops a reference whose latent grid
// is not exactly twice the conditioner's merged grid.
// What a picture fed to an encoder is made from (encoding-cache.h): its
// bytes, the look and crop laid on as it is decoded, the size it is fed
// at, and the resample that fits it -- the pixels the encoder reads.
Json
picture_doc(const ContentHash& hash, const RefFeed& f, const Json& fit)
{
  return {{"hash", hash.hex()},
          {"adjust", media::to_json(f.adjust)},
          {"crop", media::to_json(f.crop)},
          {"fed", Json::array({f.size.width, f.size.height})},
          {"channels", f.channels},
          {"linear", f.linear},
          {"presized", Json::array({f.presized.width, f.presized.height})},
          {"fit", fit}};
}

// A base resized to the size an edit is asked for (RefFeed::presized):
// filled, centred and cut, as a base is fitted to the output's frame.
void
add_presize(Json& stages, const RefFeed& f)
{
  stages.push_back(stage(f.stage + "-size", "image-resample",
                         Json::array({port(f.stage)}),
                         {{"width", f.presized.width},
                          {"height", f.presized.height},
                          {"fit", "crop"},
                          {"algorithm", "lanczos"}}));
}

// A family config beat as an encoder reads it: the live preview's keys
// change nothing it makes.
Json
without_preview(Json cfg)
{
  if (cfg.is_object()) {
    for (const char* k : {"preview_vae", "preview_every",
                          "preview_max_edge"}) {
      cfg.erase(k);
    }
  }
  return cfg;
}

// An encoding's key document: vpipe's build, the model's files, what it
// is, then what it is made from.
Json
encoding_doc(const EncodingCache& c, const JobSpec& job,
             std::string_view what, Json made_from)
{
  made_from["engine"] = c.engine;
  made_from["model"] = c.model;
  // The weights it is made by, linked apart: a conditioning the text
  // encoder's, a latent the VAE's, Ref2VA's references both.
  for (const char* part : {"encoder", "vae"}) {
    const bool reads = what == "references" ||
                       (std::string_view(part) == "encoder"
                            ? what == "conditioning"
                            : what == "latents" || what == "keyframe");
    if (reads && c.weights.contains(part)) {
      made_from["weights"][part] = c.weights[part];
    }
  }
  made_from["family"] = job.model.family;
  made_from["what"] = std::string(what);
  // Made by untuned kernels (Settings' Reproducibility): another
  // encoding, which a run that must repeat is fed and no other.
  if (!jget(jget(job.params, "tuning", Json::object()), "autotune", true)) {
    made_from["autotune"] = false;
  }
  return made_from;
}

// A MiniMax H3 picture (catalog `shape` "h3-image"): ONE latent frame of
// generate-video -- P-H3-Image's (vpipe's p-h3-image-text-to-image /
// -edit) on the DiT of another model (`dit_from`: FL2VA's, ModelRef::dit)
// under its adapter (ModelRef::lora, the config beat's first slot), or
// MiniMax-H3-Image's (vpipe's minimax-h3-image-*) on its own audio-less
// DiT, conditioned by MiniMax-H3's text encoder, which another model
// carries (`encoder_from`: ModelRef::encoder, every encoding stage's
// `encoder_dir`):
//
//   text: [text-prompt] -> diffusion-conditioner -0-> generate-video
//   edit: [text-prompt] + pictures -> video-ref-encoder -0,1,2->
//         generate-video's 0, 7, 8
//   generate-video -0-> vae-decode (its one-frame decoder) -> save-image
//
// An edit's pictures go in BY FILE, in order -- the encoder's
// `references` list, read before its six ports, so all eight keep their
// numbers -- as the engine made them readable (a look rendered in, a RAW
// developed: VpipeEngine). vpipe sizes them by the model's own rules;
// the canvas is the size asked (P-H3-Image's picture edited held at 4 MP
// at least; MiniMax-H3-Image's pictures drawn from one generator at the
// request's seed: `edit.encoder_seed`). No guidance, its own grid, no
// shift: vpipe's. MiniMax-H3-Image makes a size under 4 MP on a larger
// canvas and resizes it back, as released, unless Custom's Generate At
// says the size asked (its config's `min_generation_area`).
Result<BuiltGraph>
build_h3_image(const JobSpec& job, const std::vector<RefImage>& refs,
               const EncodingCache* cache)
{
  const bool edit = job.op == kOpEditImage;
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  const std::string cfg_stage = jget<std::string>(vp, "config_stage", "");
  if (cfg_stage.empty()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no vpipe recipe for {}", job.model.id, job.op));
  }
  const bool borrows_dit = !jget<std::string>(vp, "dit_from", "").empty();
  if (borrows_dit && job.model.dit.empty()) {
    return make_error(Code::InvalidArgument, std::format(
        "{} runs on another model's DiT, and none is given",
        job.model.id));
  }
  const std::string prompt = jget<std::string>(job.params, "prompt", "");
  if (prompt.empty()) {
    return make_error(Code::InvalidArgument, "prompt is empty");
  }
  if (edit && refs.empty()) {
    return make_error(Code::InvalidArgument,
                      "an edit needs a reference picture");
  }
  const Json ed = jget(vp, "edit", Json::object());
  const Json defaults = jget(vp, "defaults", Json::object());
  const int align = std::max(16, jget(vp, "align", 32));
  // The canvas: the size asked, else the model's default -- an edit's,
  // unasked, its picture's (vpipe's rule: into 4-8 megapixels).
  int width = jget(job.params, "width", 0);
  int height = jget(job.params, "height", 0);
  const bool sized = width > 0 && height > 0;
  if (!sized && !edit) {
    width = jget(defaults, "width", 1024);
    height = jget(defaults, "height", 1024);
  }
  if (width > 0 && height > 0) {
    width = round_to(width, align);
    height = round_to(height, align);
  }
  const int steps = jget(defaults, "steps", 8);
  const auto seed = jget<std::int64_t>(job.params, "seed", 0);

  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);

  const int max_refs = std::clamp(jget(ed, "max_references", 8), 1, 16);
  const std::size_t npic = std::min<std::size_t>(refs.size(), max_refs);
  if (refs.size() > npic) {
    VALTZ_LOG_WARN("engine", "{} takes {} picture(s); using the first {} "
                   "of {}", job.model.id, max_refs, npic, refs.size());
  }

  // KEPT ENCODINGS (encoding-cache.h): text-to-image's conditioning (the
  // words and the conditioner's config), an edit's three outputs of the
  // encoder (the words, its config, every picture by its bytes and the
  // look laid on the one edited).
  // The text encoder another model carries, where it is.
  const auto encoder_at = [&](Json cfg) {
    cfg = with_encoder(std::move(cfg), job);
    if (!job.model.encoder.empty()) {
      cfg["encoder_dir"] = job.model.encoder.string();
    }
    return cfg;
  };
  const Json ccfg = encoder_at(jget(vp, "conditioner", Json::object()));
  Json enc = encoder_at(jget(ed, "encoder", Json::object()));
  if (jget(ed, "encoder_seed", false)) {
    enc["seed"] = seed;
  }
  std::string key;
  if (cache) {
    if (edit) {
      Json pics = Json::array();
      bool hashed = true;
      for (std::size_t i = 0; i < npic; ++i) {
        hashed = hashed && !refs[i].hash.is_zero();
        Json pic = {{"hash", refs[i].hash.hex()}};
        if (refs[i].base && i == 0) {
          pic["adjust"] = jget(job.params, "base_adjust", Json::object());
          pic["crop"] = jget(job.params, "base_crop", Json::object());
        }
        pics.push_back(std::move(pic));
      }
      if (hashed) {
        key = encoding_key("references",
                           encoding_doc(*cache, job, "references",
                                        {{"stage", "video-ref-encoder"},
                                         {"config", enc},
                                         {"prompt", prompt},
                                         {"pictures", pics}}));
      }
    } else {
      key = encoding_key("conditioning",
                         encoding_doc(*cache, job, "conditioning",
                                      {{"stage", "diffusion-conditioner"},
                                       {"config", ccfg},
                                       {"prompt", prompt}}));
    }
  }
  const bool kept = !key.empty() && cache->kept(key);

  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  if (!kept) {
    stages.push_back(stage("text-prompt", "text-prompt", Json::array(),
                           {{"text", prompt}}));
  }
  Json cond = unwired(), ref_video = unwired(), ref_audio = unwired();
  static constexpr std::array<const char*, 3> kRefPorts = {
      "conditioning", "ref_video", "ref_audio"};
  if (edit && kept) {
    EncodingIo io{key, "references", true, {}};
    std::array<Json, 3> fed;
    for (std::size_t k = 0; k < kRefPorts.size(); ++k) {
      const std::string id = std::format("references-kept-{}", kRefPorts[k]);
      stages.push_back(stage(id, ex::kSourceType, Json::array(),
                             Json::object()));
      io.ports.push_back({kRefPorts[k], id});
      fed[k] = port(id);
    }
    g.encodings.push_back(std::move(io));
    cond = fed[0];
    ref_video = fed[1];
    ref_audio = fed[2];
  } else if (edit) {
    Json files = Json::array();
    for (std::size_t i = 0; i < npic; ++i) {
      files.push_back(refs[i].path.string());
    }
    enc["references"] = std::move(files);
    stages.push_back(stage("video-ref-encoder", "video-ref-encoder",
                           Json::array({port("text-prompt"),
                                        port("model-select")}),
                           with_vae(enc, job)));
    cond = port("video-ref-encoder", 0);
    ref_video = port("video-ref-encoder", 1);
    ref_audio = port("video-ref-encoder", 2);
    if (!key.empty()) {
      EncodingIo io{key, "references", false, {}};
      for (std::size_t k = 0; k < kRefPorts.size(); ++k) {
        const std::string id = std::format("references-tap-{}",
                                           kRefPorts[k]);
        stages.push_back(sink(id, port("video-ref-encoder",
                                       static_cast<int>(k)), false));
        io.ports.push_back({kRefPorts[k], id});
      }
      g.encodings.push_back(std::move(io));
    }
  } else if (kept) {
    stages.push_back(stage(kKeptConditioning, ex::kSourceType, Json::array(),
                           Json::object()));
    cond = port(kKeptConditioning);
    g.encodings.push_back({key, "conditioning", true,
                           {{"conditioning", kKeptConditioning}}});
  } else {
    stages.push_back(stage("diffusion-conditioner", "diffusion-conditioner",
                           Json::array({port("text-prompt"), unwired(),
                                        port("model-select")}),
                           ccfg));
    cond = port("diffusion-conditioner");
    if (!key.empty()) {
      stages.push_back(sink(kConditioningTap, cond, false));
      g.encodings.push_back({key, "conditioning", false,
                             {{"conditioning", kConditioningTap}}});
    }
  }

  // Its config beat: the adapter in the first slot, Custom's LoRAs after
  // it -- no shifts (vpipe runs the checkpoint's grid as given).
  Json cfg = jget(vp, "config", Json::object());
  lay_loras(cfg, job);
  lay_dials(cfg, job, false);
  if (jget<std::string>(jget(job.params, "tuning", Json::object()),
                        "generate_at", "") == "asked") {
    cfg["min_generation_area"] = 1024;  // the release's "off"
  }
  if (!job.model.preview.empty() && jget(job.params, "preview", true)) {
    cfg["preview_vae"] = job.model.preview.string();
    cfg["preview_every"] = jget(job.params, "preview_every", 1);
    cfg["preview_max_edge"] = jget(job.params, "preview_max_edge", 512);
    g.preview_sink = "preview-sink";
  }
  cfg = merged(cfg, declared_of(job, "config"));
  stages.push_back(stage(cfg_stage, cfg_stage, Json::array(), cfg));

  // generate-video: 0 cond, 1 neg (none: no guidance), 2 model, 3 / 4
  // sampler (the person's, else its own) and scheduler (its own grid),
  // 5 / 6 keyframes (none), 7 / 8 an edit's picture rows, 9 the config
  // beat.
  const Json sampler = sampler_port(job, stages, 0);
  Json gen_in = Json::array({cond, unwired(), port("model-select"),
                             sampler, unwired(), unwired(), unwired(),
                             ref_video, ref_audio, port(cfg_stage)});
  Json gen_cfg = {{"steps", steps}, {"seed", seed}};
  if (!job.model.dit.empty()) {
    gen_cfg["dit_dir"] = job.model.dit.string();
  }
  if (width > 0 && height > 0) {
    gen_cfg["width"] = width;
    gen_cfg["height"] = height;
  }
  gen_cfg = merged(gen_cfg, jget(vp, "generate", Json::object()));
  gen_cfg = merged(gen_cfg, accel_of(job));
  gen_cfg = merged(gen_cfg, declared_of(job, "generate"));
  gen_cfg = merged(gen_cfg, jget(job.params, "vpipe_generate",
                                 Json::object()));
  // One rank of a DiT split with another Mac (DESIGN §11c): the partial
  // sums through the plugin's transport.
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    gen_cfg["tensor_parallel"] =
        merged(tp, {{"transport", ex::kTpTransport}});
  }
  stages.push_back(stage("generate-video", "generate-video", gen_in,
                         gen_cfg));
  if (!g.preview_sink.empty()) {
    stages.push_back(sink(g.preview_sink, port("generate-video", 2),
                          /*latest_only=*/true));
  }
  // One RANK of a DiT split with another Mac (DESIGN §11c), the other
  // making the picture: its denoise alone -- the latent written, the
  // proof it ran -- nothing decoded, no file.
  if (jget(job.params, "denoise_only", false)) {
    g.denoised = job.output_dir / std::format("{}-denoised.vpt", jid);
    stages.push_back(stage("denoised", "save-tensor",
                           Json::array({port("generate-video", 0)}),
                           {{"path", g.denoised.string()}}));
    g.width = width;
    g.height = height;
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  // The picture: its one latent frame through the model's own decoder,
  // F16, written as a 16-bit PNG -- an edit's carrying its base's EXIF.
  const std::string vae = vae_source(job, stages);
  stages.push_back(stage("vae-decode", "vae-decode",
                         Json::array({port("generate-video"), port(vae)}),
                         with_vae({{"dtype", "f16"}}, job)));
  Json save_in = Json::array({port("vae-decode")});
  if (edit && refs[0].base) {
    g.exif_from = refs[0].path;
    stages.push_back(stage(kExifSource, ex::kSourceType, Json::array(),
                           Json::object()));
    save_in.push_back(port(kExifSource));
  }
  stages.push_back(stage("save-image", "save-image", std::move(save_in),
                         {{"path", g.output.string()},
                          {"bit_depth", 16},
                          {"software_host", valtz_software()}}));

  g.width = width;
  g.height = height;
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_image(const JobSpec& job, const std::vector<RefImage>& refs,
            const EncodingCache* cache)
{
  const bool edit = job.op == kOpEditImage;
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  if (jget<std::string>(vp, "shape", "") == "h3-image") {
    return build_h3_image(job, refs, cache);
  }
  const Json ed = jget(vp, "edit", Json());
  if (!vp.is_object() || vp.empty() || (edit && !ed.is_object())) {
    return make_error(Code::Unsupported, std::format(
        "{} has no vpipe recipe for {}", job.model.id, job.op));
  }
  std::string prompt = jget<std::string>(job.params, "prompt", "");
  if (prompt.empty()) {
    return make_error(Code::InvalidArgument, "prompt is empty");
  }
  if (edit && refs.empty()) {
    return make_error(Code::InvalidArgument,
                      "an edit needs a reference picture");
  }
  const Json defaults = jget(vp, "defaults", Json::object());
  const int align = std::max(16, jget(vp, "align", 16));
  const bool has_base = edit && refs[0].base;
  int width = jget(job.params, "width", 0);
  int height = jget(job.params, "height", 0);
  const int asked_w = width;
  const int asked_h = height;
  if (width <= 0 || height <= 0) {
    const int dw = jget(defaults, "width", 1024);
    const int dh = jget(defaults, "height", 1024);
    if (has_base) {
      // The base's shape at the model's default area.
      auto sz = fit_area(refs[0].size, static_cast<double>(dw) * dh, align);
      width = sz.width;
      height = sz.height;
    } else {
      // No base: a picture composed from the references, at the model's
      // own size (or the one asked for).
      width = dw;
      height = dh;
    }
  }
  // A model trained at a few sizes (catalog `reference_fit`
  // "trained_size": Fibo 2.0) makes the one for the shape asked, as its
  // own pipeline makes the first picture's -- about the AREA asked, never
  // below the one it was trained at (Bria's 1 megapixel; its service's 4,
  // or any: vpipe sizes any area so). Every picture is cropped about the
  // same area, as Bria's 4 MP edit crops them.
  const bool trained = edit && jget<std::string>(ed, "reference_fit", "") ==
                                   "trained_size";
  const double trained_area =
      std::max(jget(ed, "trained_area", 1024.0 * 1024.0),
               static_cast<double>(width) * height);
  if (trained) {
    const auto t = trained_size(static_cast<double>(width) / height,
                                trained_area, align);
    if (t.width > 0) {
      width = t.width;
      height = t.height;
    }
  }
  width = round_to(width, align);
  height = round_to(height, align);
  int steps = jget(job.params, "steps", jget(defaults, "steps", 8));
  // A checkpoint distilled to a schedule of its own (catalog
  // `steps_fixed`: Qwen-Image 2.1 Turbo's sample_sigmas) runs its own
  // count -- vpipe ignores another, with a warning -- so it is asked for
  // that and nothing else.
  if (jget(vp, "steps_fixed", false)) {
    steps = jget(defaults, "steps", 8);
  }
  // A schedule as run (Favor's Custom `sigmas`) is its own count, on any
  // family that takes one -- a distilled one too.
  const std::string run_sigmas = run_sigmas_of(job, "sigmas");
  if (!run_sigmas.empty()) {
    steps = static_cast<int>(std::ranges::count(run_sigmas, ','));
  }
  auto seed = jget<std::int64_t>(job.params, "seed", 0);

  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);

  // Pictures go in as ONE LIST on each side (vpipe's tensor-list, after
  // each picture's own resample), so the count is the model's
  // `max_references`, up to what tensor-list declares.
  std::vector<Json> fits;  // each picture's image-resample config
  // The pictures as fed (RefFeed), in order -- into g.references only
  // where the graph reads them (kept encodings may make them unread).
  std::vector<RefFeed> feeds;
  if (edit) {
    const int max_refs = std::clamp(jget(ed, "max_references", 1), 1,
                                    kMaxListItems);
    const std::size_t nref = std::min<std::size_t>(refs.size(), max_refs);
    if (refs.size() > nref) {
      VALTZ_LOG_WARN("engine", "{} takes {} picture(s) here; using the "
                     "first {} of {}", job.model.id, max_refs, nref,
                     refs.size());
    }
    const double budget = jget(ed, "reference_area", 1024.0 * 1024.0);
    // How a reference is fitted (catalog `reference_fit`): padded right
    // and bottom to the grid ("pad", the default), or as Black Forest
    // Labs' own pipeline fits FLUX.3's ("crop_to_grid": shrunk under the
    // area, each side cut down to the grid, centred).
    const bool crop_grid =
        jget<std::string>(ed, "reference_fit", "pad") == "crop_to_grid";
    // Or as Ideogram's pipeline fits each picture to edit
    // ("shrink_to_grid"): scaled DOWN (never up) under the area, its sides
    // FLOORED to the grid (`reference_grid`), by the reference's own
    // resampler (`reference_algorithm`: Pillow's bicubic) -- a base too:
    // the picture made at its size (`size_from_first`).
    const bool shrink_grid =
        jget<std::string>(ed, "reference_fit", "pad") == "shrink_to_grid";
    const int ref_grid = std::max(1, jget(ed, "reference_grid", align));
    // The base's area at most (catalog `base_area`: FLUX.3's 4 MP, as
    // BFL fits one): a reference is tokens beside the picture made, and
    // a 4096-pixel square made from a base its size doubles a sequence
    // whose attention grows with its square. Without one, the base is
    // fitted at the output's own size.
    const double base_area = jget(ed, "base_area", 0.0);
    // A base edited at its own size (`size_from_first`) asked for another
    // (beyond the grid's rounding) is RESIZED to it first: filled,
    // centred, cut -- as a base is fitted to the output's frame for the
    // other models -- so the edit is made, returned to and snapped back
    // at the size asked. The pictures after it are read as ever.
    const bool size_from_first = jget(ed, "size_from_first", false);
    for (std::size_t i = 0; i < nref; ++i) {
      const auto& r = refs[i];
      RefFeed f;
      f.stage = std::format("ref-{}", i);
      f.path = r.path;
      f.base = r.base && i == 0;
      media::PixelSize pic = r.size;
      if (f.base) {
        f.adjust = media::adjustments_from_json(
            jget(job.params, "base_adjust", Json::object()));
        f.crop = media::crop_from_json(
            jget(job.params, "base_crop", Json::object()));
        pic = picture_size(r.size, f.crop);
      }
      // `image-resample` reads planar RGB; alpha is not carried.
      f.channels = 3;
      const double own = static_cast<double>(pic.width) * pic.height;
      f.size = own > kMaxFeedArea ? fit_area(pic, kMaxFeedArea, 1) : pic;
      if (f.base && size_from_first && asked_w > 0 && asked_h > 0) {
        const int slack = std::max(ref_grid, align);
        if (std::abs(asked_w - pic.width) >= slack ||
            std::abs(asked_h - pic.height) >= slack) {
          f.presized = {width, height};
        }
      }
      // What the grid fit reads: the picture, or its resize.
      const media::PixelSize in =
          f.presized.width > 0 ? f.presized : f.size;
      Json fit;
      if (shrink_grid) {
        const double area = static_cast<double>(in.width) * in.height;
        const double k = area > budget ? std::sqrt(budget / area) : 1.0;
        const int nw = std::max(ref_grid, static_cast<int>(in.width * k));
        const int nh = std::max(ref_grid, static_cast<int>(in.height * k));
        f.fitted = {nw / ref_grid * ref_grid, nh / ref_grid * ref_grid};
        fit = {{"fit", "shrink_to_grid"},
               {"max_pixels", static_cast<std::int64_t>(budget)},
               {"grid", ref_grid},
               {"algorithm",
                jget<std::string>(ed, "reference_algorithm", "bicubic")}};
      } else if (f.base) {
        // The base becomes the output's frame: fill it, centre-crop the
        // (alignment-sized) difference -- at the output's shape, under
        // the model's base area where it has one.
        f.fitted = {width, height};
        if (base_area > 0 &&
            static_cast<double>(width) * height > base_area) {
          f.fitted = fit_area(f.fitted, base_area, align);
        }
        fit = {{"width", f.fitted.width}, {"height", f.fitted.height},
               {"fit", "crop"}, {"algorithm", "lanczos"}};
      } else if (trained) {
        // Covered and centre-cropped to the size trained for its aspect.
        f.fitted = trained_size(static_cast<double>(f.size.width) /
                                    f.size.height,
                                trained_area, align);
        fit = {{"width", f.fitted.width}, {"height", f.fitted.height},
               {"fit", "crop"}, {"algorithm", "lanczos"}};
      } else if (crop_grid) {
        // Shrunk (sides floored) under the area, then each side cut to
        // the grid about the centre: vpipe's image-resample does it.
        const double area =
            static_cast<double>(f.size.width) * f.size.height;
        const double k = area > budget ? std::sqrt(budget / area) : 1.0;
        const int nw = std::max(align, static_cast<int>(f.size.width * k));
        const int nh = std::max(align, static_cast<int>(f.size.height * k));
        f.fitted = {nw / align * align, nh / align * align};
        fit = {{"fit", "crop_to_grid"},
               {"max_pixels", static_cast<std::int64_t>(budget)},
               {"grid", align}, {"algorithm", "lanczos"}};
      } else {
        // A reference keeps its pixels, padded right and bottom to the
        // grid; only one larger than the model's reference area is
        // shrunk first (same aspect).
        const double area =
            static_cast<double>(f.size.width) * f.size.height;
        const double k = area > budget ? std::sqrt(budget / area) : 1.0;
        const int nw = std::max(1, static_cast<int>(f.size.width * k));
        const int nh = std::max(1, static_cast<int>(f.size.height * k));
        f.fitted = {ceil_to(nw, align), ceil_to(nh, align)};
        fit = {{"width", f.fitted.width}, {"height", f.fitted.height},
               {"fit", "manual"}, {"scale", k}, {"src_x", 0},
               {"src_y", 0}, {"algorithm", "lanczos"}};
      }
      fits.push_back(std::move(fit));
      feeds.push_back(std::move(f));
    }
  }
  const bool ref_to_cond = edit && jget(ed, "reference_to_conditioner",
                                        false);
  const bool have_refs = !feeds.empty();
  // A base EDITED AT ITS OWN SIZE (catalog `size_from_first`: Ideogram
  // 4.6's) -- the picture, or its resize to the size asked (`presized`):
  // generate-image left unsized makes it at the fitted base's size and
  // vae-decode resizes it back to the size it came in at. Then
  // (`snapback`) every pixel the edit left alone is put back from that
  // picture: vpipe's diff-snapback, the reference pipeline's own last
  // step.
  const bool own_size = have_refs && feeds[0].base &&
                        jget(ed, "size_from_first", false);
  // Custom's Keep Unchanged Pixels off (catalog option `snapback`): not
  // snapped back -- a restore, slight everywhere, reads as unchanged and
  // would be undone.
  // A TRANSPARENT result (Qwen-Image's RGBA) neither: snapback reads no
  // alpha and would drop it.
  const bool keep_pixels =
      jget(jget(job.params, "tuning", Json::object()), "snapback", true) &&
      !jget(job.params, "transparent", false);
  // Or a base FITTED TO THE OUTPUT'S FRAME (Qwen-Image 2.1's: filled,
  // centre-cut) snapped back against that fitted base -- the result's
  // size and framing, so what the edit left alone lines up pixel for
  // pixel; where the fit is smaller (a `base_area`), resized to it.
  const bool fitted_base = have_refs && feeds[0].base && !own_size;
  Json snapback = (own_size || fitted_base) && keep_pixels
                      ? jget(ed, "snapback", Json())
                      : Json();
  if (fitted_base && snapback.is_object() &&
      (feeds[0].fitted.width != width ||
       feeds[0].fitted.height != height)) {
    snapback["size_rule"] = "fit";
  }
  // The picture the edit is made from, as snapback restores it.
  const std::string base_pic =
      fitted_base                              ? feeds[0].stage + "-fit"
      : have_refs && feeds[0].presized.width > 0 ? feeds[0].stage + "-size"
      : have_refs                              ? feeds[0].stage
                                               : std::string();
  if (own_size) {
    const auto& b = feeds[0].presized.width > 0 ? feeds[0].presized
                                                : feeds[0].size;
    width = b.width;
    height = b.height;
  }

  // The family's config source carries the preview keys.
  std::string cfg_stage = jget<std::string>(vp, "config_stage", "");
  Json cfg = Json::object();
  if (!cfg_stage.empty()) {
    cfg = jget(vp, "config", Json::object());
    if (edit) {
      cfg = merged(cfg, jget(ed, "config", Json::object()));
    }
    if (ref_to_cond && jget(ed, "vl_bounds", false) && have_refs) {
      // The conditioner's vision tower resizes on its own: down to
      // `vl_pixel_budget` (1024^2 by default) and `vl_max_pixels`, up to
      // `vl_min_pixels` (256^2). Bounded around the fitted pictures, it
      // reads them as they are -- the same pixels as the VAE.
      std::int64_t most = 0;
      std::int64_t least = std::numeric_limits<std::int64_t>::max();
      for (const auto& f : feeds) {
        const std::int64_t a =
            static_cast<std::int64_t>(f.fitted.width) * f.fitted.height;
        most = std::max(most, a);
        least = std::min(least, a);
      }
      cfg["vl_pixel_budget"] = most;
      cfg["vl_max_pixels"] = most;
      cfg["vl_min_pixels"] = std::min<std::int64_t>(least, 65536);
    }
    if (!job.model.preview.empty() && jget(job.params, "preview", true)) {
      cfg["preview_vae"] = job.model.preview.string();
      cfg["preview_every"] = jget(job.params, "preview_every", 1);
      cfg["preview_max_edge"] = jget(job.params, "preview_max_edge", 512);
      g.preview_sink = "preview-sink";
    }
    // The area a trained-size model makes its picture about, so vpipe's
    // plan books that edit before the pictures arrive (fibo2-model-
    // config's `megapixels`; 1 when unset).
    if (trained) {
      cfg["megapixels"] = trained_area / (1024.0 * 1024.0);
    }
    cfg = merged(cfg, declared_of(job, "config"));
    // The schedule's shift where the family's config stage takes it
    // (catalog `config_shift`: MOSS-Image), as Favor's Custom moves it.
    const Json t = jget(job.params, "tuning", Json::object());
    if (vp.contains("config_shift") && t.is_object() &&
        t.contains("shift") && t["shift"].is_number()) {
      cfg["shift"] = t["shift"];
    }
  }
  // The conditioner's second output is the negative conditioning
  // (catalog `negative`: MOSS-Image's empty prompt's, which its CFG runs
  // against -- unwired, generate-image runs it without guidance).
  const bool cond_negative =
      jget<std::string>(vp, "negative", "") == "conditioner";

  // KEPT ENCODINGS (encoding-cache.h): the conditioning -- the words, the
  // family's config beat it reads, and the pictures where the text
  // encoder sees them -- and the pictures' latents, each named by what it
  // is made from; both need every picture's hash.
  std::string cond_key, latents_key;
  if (cache) {
    Json pics = Json::array();
    bool hashed = true;
    for (std::size_t i = 0; i < feeds.size(); ++i) {
      hashed = hashed && !refs[i].hash.is_zero();
      pics.push_back(picture_doc(refs[i].hash, feeds[i], fits[i]));
    }
    if (hashed) {
      Json c = {{"stage", "diffusion-conditioner"}, {"prompt", prompt}};
      if (!cfg_stage.empty()) {
        c["config_stage"] = cfg_stage;
        c["config"] = without_preview(cfg);
      }
      if (ref_to_cond && have_refs) {
        c["pictures"] = pics;
      }
      cond_key = encoding_key("conditioning",
                              encoding_doc(*cache, job, "conditioning",
                                           std::move(c)));
      if (have_refs) {
        // The codec's int8 makes other latents: keyed apart.
        Json l = {{"stage", "vae-encode"}, {"pictures", pics}};
        if (const Json ca = codec_accel_of(job); !ca.empty()) {
          l["config"] = ca;
        }
        latents_key = encoding_key(
            "latents", encoding_doc(*cache, job, "latents", std::move(l)));
      }
    }
  }
  const bool cond_kept = !cond_key.empty() && cache->kept(cond_key);
  const bool latents_kept = !latents_key.empty() &&
                            cache->kept(latents_key);
  // The pictures are read where something still encodes them: the VAE,
  // or the text encoder that sees them.
  const bool read_pics = have_refs &&
                         (!latents_kept || (!cond_kept && ref_to_cond));

  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  if (!cond_kept) {
    stages.push_back(stage("text-prompt", "text-prompt", Json::array(),
                           {{"text", prompt}}));
  }
  // Per picture a source and its fit; then ONE list of the fitted
  // pictures, which both the conditioner and one vae-encode read -- so
  // latent k is always made from the picture the conditioner sees as k.
  if (read_pics) {
    Json items = Json::array();
    for (std::size_t i = 0; i < feeds.size(); ++i) {
      const auto& f = feeds[i];
      stages.push_back(stage(f.stage, ex::kSourceType, Json::array(),
                             Json::object()));
      std::string from = f.stage;
      if (f.presized.width > 0) {
        add_presize(stages, f);
        from = f.stage + "-size";
      }
      stages.push_back(stage(f.stage + "-fit", "image-resample",
                             Json::array({port(from)}), fits[i]));
      items.push_back(port(f.stage + "-fit"));
    }
    stages.push_back(stage(kRefList, "tensor-list", items, Json::object()));
    g.references = feeds;
  } else if (snapback.is_object()) {
    // Its encodings kept, the picture is still read: snapback restores
    // from it.
    stages.push_back(stage(feeds[0].stage, ex::kSourceType, Json::array(),
                           Json::object()));
    std::string from = feeds[0].stage;
    if (feeds[0].presized.width > 0) {
      add_presize(stages, feeds[0]);
      from = feeds[0].stage + "-size";
    }
    if (fitted_base) {
      stages.push_back(stage(feeds[0].stage + "-fit", "image-resample",
                             Json::array({port(from)}), fits[0]));
    }
    g.references = {feeds[0]};
  }
  // The latents: vae-encode's (0 image, unwired; 1 model; 2 images, the
  // list; its oport 1 the latents list) -- tapped -- or kept.
  Json latents = unwired();
  if (have_refs && latents_kept) {
    stages.push_back(stage(kKeptLatents, ex::kSourceType, Json::array(),
                           Json::object()));
    latents = port(kKeptLatents);
    g.encodings.push_back({latents_key, "latents", true,
                           {{"latents", kKeptLatents, true}}});
  } else if (have_refs) {
    stages.push_back(stage(kRefLatents, "vae-encode",
                           Json::array({unwired(), port("model-select"),
                                        port(kRefList)}),
                           with_vae(codec_accel_of(job), job)));
    latents = port(kRefLatents, 1);
    if (!latents_key.empty()) {
      stages.push_back(sink(kLatentsTap, latents, false));
      g.encodings.push_back({latents_key, "latents", false,
                             {{"latents", kLatentsTap, true}}});
    }
  }
  if (!cfg_stage.empty()) {
    stages.push_back(stage(cfg_stage, cfg_stage, Json::array(), cfg));
  }

  Json sched = jget(vp, "scheduler", Json());
  // A schedule as run goes on a scheduler-select of its own where the
  // family has none (FLUX.2 klein, Qwen-Image 2.1 Turbo): vpipe's
  // generating stage runs it as written, whatever else the spec says.
  if (!run_sigmas.empty() && !sched.is_object()) {
    sched = Json::object();
  }
  bool have_sched = sched.is_object();
  if (have_sched) {
    sched["steps"] = steps;
    if (!run_sigmas.empty()) {
      sched["sigmas"] = run_sigmas;
    }
    // Favor's Custom may move the shift.
    const Json t = jget(job.params, "tuning", Json::object());
    if (t.is_object() && t.contains("shift") && t["shift"].is_number()) {
      sched["shift"] = t["shift"];
    }
    stages.push_back(stage("scheduler-select", "scheduler-select",
                           Json::array(), sched));
  }
  // diffusion-conditioner: 0 prompt, 1 negative, 2 model, 3/4 single
  // reference images (unused: the list carries them all), 5
  // model_config, 6 ref_images -- the list, where the family's text
  // encoder sees pictures (a VLM). Tapped -- or kept.
  Json cond = port("diffusion-conditioner");
  Json negative = cond_negative ? port("diffusion-conditioner", 1)
                                : unwired();
  if (cond_kept) {
    stages.push_back(stage(kKeptConditioning, ex::kSourceType,
                           Json::array(), Json::object()));
    cond = port(kKeptConditioning);
    EncodingIo io{cond_key, "conditioning", true,
                  {{"conditioning", kKeptConditioning}}};
    if (cond_negative) {
      stages.push_back(stage(kKeptNegative, ex::kSourceType, Json::array(),
                             Json::object()));
      negative = port(kKeptNegative);
      io.ports.push_back({"negative", kKeptNegative});
    }
    g.encodings.push_back(std::move(io));
  } else {
    Json cond_in = Json::array({port("text-prompt"), unwired(),
                                port("model-select")});
    if (!cfg_stage.empty() || ref_to_cond) {
      cond_in.push_back(unwired());
      cond_in.push_back(unwired());
      cond_in.push_back(cfg_stage.empty() ? unwired() : port(cfg_stage));
      if (ref_to_cond && have_refs) {
        cond_in.push_back(port(kRefList));
      }
    }
    stages.push_back(stage("diffusion-conditioner", "diffusion-conditioner",
                           cond_in,
                           with_encoder({{"keep_loaded", keep_models_s(job)}},
                                        job)));
    if (!cond_key.empty()) {
      stages.push_back(sink(kConditioningTap, cond, false));
      EncodingIo io{cond_key, "conditioning", false,
                    {{"conditioning", kConditioningTap}}};
      if (cond_negative) {
        stages.push_back(sink(kNegativeTap, negative, false));
        io.ports.push_back({"negative", kNegativeTap});
      }
      g.encodings.push_back(std::move(io));
    }
  }

  // generate-image: 0 cond, 1 neg, 2 model, 3 sampler, 4 scheduler,
  // 5/6 single ref latents (unused), 7 model_config, 8 ref_latents --
  // the list, from vae-encode's oport 1.
  const Json sampler = sampler_port(job, stages, seed);
  Json gen_in = Json::array({cond, negative, port("model-select"),
                             sampler,
                             have_sched ? port("scheduler-select")
                                        : unwired()});
  if (!cfg_stage.empty() || edit) {
    gen_in.push_back(unwired());
    gen_in.push_back(unwired());
    gen_in.push_back(cfg_stage.empty() ? unwired() : port(cfg_stage));
    if (have_refs) {
      gen_in.push_back(latents);
    }
  }
  Json gen_cfg = {{"steps", steps}, {"seed", seed},
                  {"keep_loaded", keep_models_s(job)}};
  if (!own_size) {
    gen_cfg["height"] = height;
    gen_cfg["width"] = width;
  }
  // A BATCH: its pictures stepped together (one mosaic previewing them,
  // any stopped by the stage's stop_images), picture b at the seed + b.
  const int batch = std::clamp(jget(job.params, "batch_size", 1), 1, 64);
  if (batch > 1) {
    gen_cfg["batch_size"] = batch;
    // Stepped together (one mosaic previewing them) unless asked one
    // after another; each at the next seed, or each drawn anew.
    gen_cfg["batch_mode"] =
        jget<std::string>(job.params, "batch_mode", "") == "serial"
            ? "serial" : "parallel";
    gen_cfg["seed_sequence"] =
        jget<std::string>(job.params, "batch_seeds", "") == "random"
            ? "randomize" : "increment";
    g.command_stage = "generate-image";
  }
  gen_cfg = merged(gen_cfg, accel_of(job));
  // A community DiT in place of the model's (Favor's Custom).
  if (!job.model.dit.empty()) {
    gen_cfg["dit_dir"] = job.model.dit.string();
  }
  // Run-time LoRAs (Favor's Custom): generate-image takes every slot for
  // every image family.
  lay_loras(gen_cfg, job);
  gen_cfg = merged(gen_cfg, declared_of(job, "generate"));
  gen_cfg = merged(gen_cfg, jget(job.params, "vpipe_generate",
                                 Json::object()));
  // One RANK of a DiT split with another Mac (DESIGN §11c; FLUX.3's,
  // vpipe's tensor-parallel-flux3/1): the partial sums through the
  // plugin's transport.
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    gen_cfg["tensor_parallel"] =
        merged(tp, {{"transport", ex::kTpTransport}});
  }
  stages.push_back(stage("generate-image", "generate-image", gen_in,
                         gen_cfg));

  if (!g.preview_sink.empty()) {
    stages.push_back(sink(g.preview_sink, port("generate-image", 2),
                          /*latest_only=*/true));
  }
  // The other rank makes the picture: this one's denoise alone -- the
  // latent written, the proof it ran -- nothing decoded, no file.
  if (jget(job.params, "denoise_only", false)) {
    g.denoised = job.output_dir / std::format("{}-denoised.vpt", jid);
    stages.push_back(stage("denoised", "save-tensor",
                           Json::array({port("generate-image", 0)}),
                           {{"path", g.denoised.string()}}));
    g.width = width;
    g.height = height;
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  // The decoder's samples kept (F16) and written as a 16-bit PNG: a
  // result is as smooth as the model made it, not banded to 8 bits.
  const std::string vae = vae_source(job, stages);
  stages.push_back(stage("vae-decode", "vae-decode",
                         Json::array({port("generate-image"), port(vae)}),
                         with_vae(merged({{"dtype", "f16"},
                                          {"keep_loaded", keep_models_s(job)}},
                                         codec_accel_of(job)),
                                  job)));
  std::string picture = "vae-decode";
  if (snapback.is_object()) {
    stages.push_back(stage("snapback", "diff-snapback",
                           Json::array({port("vae-decode"),
                                        port(base_pic)}),
                           snapback));
    picture = "snapback";
  }
  // save-image: 0 the image, 1 metadata -- the base's EXIF, carried to
  // the result. Software names Valtz and its build, with vpipe's own line
  // in brackets (base/version.h).
  Json save_in = Json::array({port(picture)});
  for (const auto& f : feeds) {
    if (f.base) {
      g.exif_from = f.path;
      stages.push_back(stage(kExifSource, ex::kSourceType, Json::array(),
                             Json::object()));
      save_in.push_back(port(kExifSource));
      break;
    }
  }
  // A batch's pictures numbered: <stem>-0.png, <stem>-1.png, ...
  std::string save_path = g.output.string();
  if (batch > 1) {
    const auto stem = g.output.parent_path() / g.output.stem();
    save_path = stem.string() + "-%d" + g.output.extension().string();
    for (int b = 0; b < batch; ++b) {
      g.batch_files.push_back(std::format("{}-{}{}", stem.string(), b,
                                          g.output.extension().string()));
    }
  }
  stages.push_back(stage("save-image", "save-image", std::move(save_in),
                         {{"path", save_path},
                          {"bit_depth", 16},
                          {"software_host", valtz_software()}}));

  g.width = width;
  g.height = height;
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

}

Result<BuiltGraph>
build_text_to_image(const JobSpec& job, const EncodingCache* cache)
{
  return build_image(job, {}, cache);
}

Result<BuiltGraph>
build_image_edit(const JobSpec& job, const std::vector<RefImage>& refs,
                 const EncodingCache* cache)
{
  return build_image(job, refs, cache);
}

namespace {

// The refiner's catalog block (`engine.vpipe.regenerate` of the model
// that names it, laid on the job by the controller as "regenerate_spec").
Json
regenerate_spec(const JobSpec& job)
{
  return jget(job.params, "regenerate_spec", Json::object());
}

// A clip REGENERATED at a larger size (Open-H3-Regenerate-2K, DESIGN §4q;
// vpipe's minimax-h3-regenerate-2k graph): its latent enlarged by the
// latent upscaler -- told the ratio, cut back to the size by a crop box
// where it is not whole latent cells -- put back to the refine's first
// sigma (0.7 keeping the draft, else NVIDIA's 0.909) and denoised again
// by the same DiT under the release's merged LoRA, then decoded:
//
//   <latent> -> latent-upscale -11-> generate-video (the refine)
//   regenerate-config (the merged LoRA, the start) -9-> generate-video
//   <cond> -0-> generate-video -> vae-decode
//
// <cond> is the draft's own conditioning -- unless the job carries words
// for the refine (param "regenerate_prompt": Controller::refine_words_),
// read by a conditioner of their own; and where the refine runs another
// model than the draft (ModelRef::regenerate_base: a Ref2VA draft's
// refine is FL2VA's), that model's model-select, DiT and prompt encoder
// take the refine (the VAE stays the job's: one codec).
//
// Its arithmetic `t` (the refiner's tuning: Settings › Upscaling's, or
// a clip's Custom): the DiT's int8 GEMMs and tier, the Neural Engine's
// share, Sol, Sage and Sage's int8 P·V -- the tiers vpipe checked under
// the merged LoRA, Sol and Sage on its banded forward too (vpipe
// 51273173) -- or VDN in Sol's place (its branch, its reach: the refine
// then runs whole, vpipe bands no VDN forward) -- and, off Accurate, the
// same tier on the upscaler and the
// fast decoder, as vpipe's -fast-m5 graph runs them. The refine writes
// no soundtrack: it is conditioned on an encoded silence. Returns the
// decode's id.
//
// IN CONTEXT (Open-H3-Regenerate-2K-IC, the refiner's `in_context`;
// vpipe c8fc15e5, its minimax-h3-regenerate-2k-ic graph): the refine runs
// on Ref2VA's DiT with the draft held CLEAN in its sequence as a
// reference clip, <Video 1> -- `draft` its pixels for the vision tower,
// `latent` folded onto them as its rows (video-ref-encoder's
// `attach_latent`: one latent for the reference and the upscaler) -- and
// the upscaled latent regenerated beside it over the last steps of
// HyperFlow's grid (the refiner's `steps` picks them: 3 from 0.835),
// under the refiner's adapters (HyperFlow, LMS Sharp: param
// "regenerate_adapters", their files) and its own LoRA last; its prompt
// the release's task, then the scene in words. No refine start, no VDN:
// the grid is the flow map's.
//
//   <draft> -2-> video-ref-encoder <-3- <latent> -> latent-upscale
//   video-ref-encoder -0,7,8-> generate-video <-11- latent-upscale
std::string
regenerate_stages(const JobSpec& job, const Json& cond, const Json& latent,
                  int width, int height, int frames, double fps,
                  const Json& t, Json& stages, const Json& draft,
                  bool decode = true)
{
  const Json spec = regenerate_spec(job);
  const std::string cfg_stage = jget<std::string>(
      jget(job.model.engine, "vpipe", Json::object()), "config_stage",
      "minimax-h3-model-config");
  const bool i8 = jget(t, "i8_gemm", false);
  const auto tier = jget<std::string>(t, "i8_gemm_tier", "accurate");
  Json tiered = Json::object();
  if (i8 && tier != "accurate") {
    tiered = {{"i8_gemm", true}, {"i8_gemm_tier", tier}};
  }
  stages.push_back(stage("latent-upscale", "latent-upscale",
                         Json::array({latent}),
                         merged({{"hf_dir", job.model.latent_upscaler.string()},
                                 {"width", width},
                                 {"height", height},
                                 {"frames", frames}},
                                tiered)));
  // The model the refine runs: the job's, or the refiner's base.
  const bool other = !job.model.regenerate_base.empty();
  const Json bvp = other ? jget(job.model.regenerate_base_engine, "vpipe",
                                Json::object())
                         : jget(job.model.engine, "vpipe", Json::object());
  std::string model = "model-select";
  if (other) {
    model = "regenerate-model-select";
    stages.push_back(stage(model, "model-select", Json::array(),
                           {{"hf_dir", job.model.regenerate_base.string()}}));
  }
  const bool ic = jget(spec, "in_context", false);
  // Its words, where it has its own: that model's prompt encoder.
  Json refine_cond = cond;
  if (const auto words = jget<std::string>(job.params, "regenerate_prompt",
                                           "");
      !words.empty() && !ic) {
    stages.push_back(stage("regenerate-prompt", "text-prompt",
                           Json::array(), {{"text", words}}));
    Json ccfg = jget(bvp, "conditioner", Json::object());
    const fs::path enc = other ? job.model.regenerate_base_encoder
                               : job.model.encoder_weights;
    if (!enc.empty()) {
      ccfg["encoder_dir"] = enc.string();
    }
    stages.push_back(stage("regenerate-conditioner", "diffusion-conditioner",
                           Json::array({port("regenerate-prompt"),
                                        unwired(), port(model)}),
                           std::move(ccfg)));
    refine_cond = port("regenerate-conditioner");
  }
  // In context: the draft a reference clip, read by that model's
  // reference encoder -- its words the task's and the scene's.
  Json ref_video, ref_audio;
  if (ic) {
    std::string words = jget<std::string>(job.params, "regenerate_prompt",
                                          "");
    if (words.empty()) {
      words = jget<std::string>(job.params, "prompt", "");
    }
    std::string text = jget<std::string>(spec, "task", "");
    if (!words.empty()) {
      text += "\n\nScene description: " + words;
    }
    stages.push_back(stage("regenerate-prompt", "text-prompt",
                           Json::array(), {{"text", text}}));
    Json ecfg = merged(
        merged({{"frames", frames}},
               jget(jget(bvp, "references", Json::object()), "encoder",
                    Json::object())),
        {{"attach_latent", Json::array({2})},
         {"unload_when_idle", "destroy"}});
    const fs::path enc = other ? job.model.regenerate_base_encoder
                               : job.model.encoder_weights;
    if (!enc.empty()) {
      ecfg["encoder_dir"] = enc.string();
    }
    stages.push_back(stage("regenerate-references", "video-ref-encoder",
                           Json::array({port("regenerate-prompt"),
                                        port(model), draft, latent}),
                           with_vae(std::move(ecfg), job)));
    refine_cond = port("regenerate-references", 0);
    ref_video = port("regenerate-references", 1);
    ref_audio = port("regenerate-references", 2);
  }
  // Where it starts: the refiner's Keep the Draft (its `refine_start`
  // "draft": the catalog's `keep_draft_sigma` on vpipe's shift-6 grid
  // from there), else NVIDIA's own grid -- vpipe's default, what a clip
  // made before the option had. In context: the refiner's own config
  // (its shifts, the reference rows held at 0.999, the silence at 1),
  // its adapters in the first slots and its LoRA after them.
  Json rcfg = {{"lora", job.model.regenerate_lora.string()},
               {"lora_scale", 1.0}};
  if (ic) {
    rcfg = jget(spec, "config", Json::object());
    std::size_t slot = 0;
    const auto lay = [&](const std::string& file) {
      const std::string key = slot == 0 ? std::string("lora")
                                        : std::format("lora{}", slot + 1);
      rcfg[key] = file;
      rcfg[key + "_scale"] = 1.0;
      ++slot;
    };
    for (const auto& a : jget(job.params, "regenerate_adapters",
                              Json::array())) {
      if (a.is_string()) {
        lay(a.get<std::string>());
      }
    }
    lay(job.model.regenerate_lora.string());
  } else if (jget<std::string>(t, "refine_start", "release") == "draft") {
    rcfg["refine_start_sigma"] = jget(spec, "keep_draft_sigma", 0.7);
  }
  // VDN in place of Sol (its tuning `vdn`): the branch on the refine's
  // own config stage -- the draft's may run without it -- its reach on
  // the refine's generate-video (accel_from).
  if (jget(t, "vdn", false) && !job.model.regenerate_branch.empty() &&
      !ic) {
    rcfg["linear_branch"] = job.model.regenerate_branch.string();
  }
  stages.push_back(stage("regenerate-config",
                         jget<std::string>(bvp, "config_stage", cfg_stage),
                         Json::array(), std::move(rcfg)));
  Json gen_cfg = merged({{"width", width}, {"height", height},
                         {"frames", frames}, {"fps", fps},
                         {"steps", jget(spec, "steps", 3)},
                         {"seed",
                          jget<std::int64_t>(job.params, "seed", 0)},
                         {"unload_when_idle", "always"}},
                        accel_from(t));
  // A DiT of Custom's (or linked apart) is the job's model's: another's
  // refine runs that model's own -- or its own linked apart.
  if (const fs::path dit = other ? job.model.regenerate_base_dit
                                 : job.model.dit;
      !dit.empty()) {
    gen_cfg["dit_dir"] = dit.string();
  }
  // A rank of a split clip (DESIGN §11c) is the refine's rank too: its
  // channel the refine's own, opened as the draft's let go.
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    gen_cfg["tensor_parallel"] =
        merged(tp, {{"transport", ex::kTpTransport}});
  }
  // generate-video: 0 cond, 2 model, 7 / 8 the references' rows (in
  // context), 9 model_config, 11 init_latent.
  Json gen_in = Json::array();
  for (int k = 0; k < 12; ++k) {
    gen_in.push_back(k == 0             ? refine_cond
                     : k == 2           ? port(model)
                     : k == 7 && ic     ? ref_video
                     : k == 8 && ic     ? ref_audio
                     : k == 9           ? port("regenerate-config")
                     : k == 11          ? port("latent-upscale")
                                        : unwired());
  }
  stages.push_back(stage("regenerate", "generate-video", std::move(gen_in),
                         std::move(gen_cfg)));
  if (!decode) {
    return "regenerate";
  }
  // The released decoder, or -- its Fast Decoder on -- the release's
  // fast one, with the tier the refine runs.
  Json dec = with_vae({{"dtype", "f16"}}, job);
  // The decoder kept built for the next clip, by the Mac's rule.
  if (const double keep = keep_models_s(job); keep > 0) {
    dec["keep_loaded"] = keep;
  }
  if (!job.model.fast_decoder.empty()) {
    dec["fast_decoder"] = job.model.fast_decoder.string();
    dec = merged(dec, tiered);
    if (jget(t, "ane_ffn", false)) {
      dec["ane_ffn"] = true;
    }
  }
  const std::string vae = vae_source(job, stages);
  stages.push_back(stage("regenerate-decode", "vae-decode",
                         Json::array({port("regenerate"), port(vae)}),
                         std::move(dec)));
  return "regenerate-decode";
}

// The most a draft's preview holds, its frames 8-bit: past it they are
// made smaller. (The TAE's preview of a 124-frame clip is 55 MB.)
constexpr double kDraftPreviewBytes = 256.0 * 1024 * 1024;

// A regenerated clip's DRAFT as the stage shows it while the refine runs
// (DESIGN §4q), in place of the TAE's last step: its latent goes on to
// the refine undecoded, so it is decoded here too -- by the decoder the
// refine's decode uses, let go once done -- made small enough to hold
// whole (kDraftPreviewBytes) and stacked into ONE clip, [F, 3, H, W],
// for its sink. Returns the sink's id.
std::string
draft_preview_stages(const JobSpec& job, const Json& latent, int width,
                     int height, int frames, Json& stages)
{
  // Decoded already (an in-context refine reads it): that decode's.
  bool decoded = false;
  for (const Json& st : stages) {
    decoded = decoded || jget<std::string>(st, "id", "") == "draft-decode";
  }
  if (!decoded) {
    Json dec = with_vae({{"unload_when_idle", "destroy"}}, job);
    if (!job.model.fast_decoder.empty()) {
      dec["fast_decoder"] = job.model.fast_decoder.string();
    }
    const std::string vae = vae_source(job, stages);
    stages.push_back(stage("draft-decode", "vae-decode",
                           Json::array({latent, port(vae)}),
                           std::move(dec)));
  }
  std::string clip = "draft-decode";
  const double bytes = 3.0 * width * height * std::max(frames, 1);
  if (bytes > kDraftPreviewBytes) {
    const double s = std::sqrt(kDraftPreviewBytes / bytes);
    stages.push_back(stage(
        "draft-fit", "image-resample", Json::array({port(clip)}),
        {{"width", std::max(2, static_cast<int>(width * s) / 2 * 2)},
         {"height", std::max(2, static_cast<int>(height * s) / 2 * 2)},
         {"fit", "stretch"},
         {"algorithm", "bilinear"}}));
    clip = "draft-fit";
  }
  // The whole stream, however many frames the decoder makes of it.
  stages.push_back(stage(
      "draft-stack", "temporal-stack", Json::array({port(clip)}),
      {{"mode", "video"},
       {"group_size", 0},
       {"max_mb", static_cast<int>(kDraftPreviewBytes / (1 << 20)) + 64}}));
  stages.push_back(sink("draft-sink", port("draft-stack"),
                        /*latest_only=*/false));
  return "draft-sink";
}

}

// UltraFrame's draft enlarged in PIXEL space: its frames by the adapter's
// pixel head -- or, asked for (`ultraframe_vae`), by H3's VAE, crisper but
// with colour fringes the upscaler sharpens too -- enlarged by `which` -- "relayvsr",
// "relayvsr-x2", "kandinsky", "ultrasharp" -- loaded when the first comes
// (UltraSharp's 34 MB at the launch) and given
// back after the last, fitted to the size by lanczos, stacked (8-bit) and
// encoded back to a latent by H3's VAE. The upscaler's folder is the
// job's latent_upscaler, its arithmetic Settings › Upscaling's (param
// `tuning`: "ultraframe_upscale_tuning", "two_pass_upscale_tuning"). Returns
// the stage whose latent it is.
std::string
pixel_upscale_stages(const JobSpec& job, const std::string& which,
                     const char* tuning,
                     const Json& draft, int gen_w, int gen_h, int width,
                     int height, int frames, const Json& tiered,
                     Json& stages)
{
  const std::string vae = vae_source(job, stages);
  stages.push_back(stage("draft-decode", "vae-decode",
                         Json::array({draft, port(vae)}),
                         with_vae(merged({{"dtype", "f16"},
                                          {"unload_when_idle", "destroy"}},
                                         tiered),
                                  job)));
  const Json t = jget(job.params, tuning, Json::object());
  Json up = {{"hf_dir", job.model.latent_upscaler.string()},
             {"defer_load", true},
             {"output_dtype", "u8"}};
  const Json all = accel_from(t);
  const auto take = [&](std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
      if (all.contains(k)) {
        up[k] = all[k];
      }
    }
  };
  std::string type;
  if (which == "kandinsky") {
    type = "kandinsky-image-sr";
    const double need = std::max(static_cast<double>(width) / gen_w,
                                 static_cast<double>(height) / gen_h);
    up["upscale_factor"] = need > 2.0 + 1e-9 ? 4 : 2;
    if (t.contains("creativity")) {
      up["creativity"] = t["creativity"];
    }
    take({"i8_gemm", "i8_gemm_tier", "sage_attn", "sage_pv8", "ane_ffn",
          "ane_qkv", "ane_rows", "ane_int8", "ane_int8_tier"});
  } else {
    type = "relayvsr-upscale";
    const int scale = which == "relayvsr-x2" ? 2 : 4;
    up["window"] = std::clamp(jget(t, "window", 16), 2, 64);
    up["seed"] = 42;  // the release's own
    up["output_width"] = scale * gen_w;
    up["output_height"] = scale * gen_h;
    if (scale == 2) {
      up["scale"] = 2;
    }
    take({"i8_gemm", "i8_gemm_tier", "sage_attn", "sage_pv8", "ane_ffn",
          "ane_rows"});
  }
  // The clip's int8 tier past Accurate in its place, as the head runs it:
  // half the weights to hold, and what it draws is noised again.
  if (which == "ultrasharp") {
    // Each frame's four times by its convolutions, in 16 bits: int8 is
    // slower on the matrix cores' conv, and it has no attention.
    type = "esrgan-upscale";
    up = {{"hf_dir", job.model.latent_upscaler.string()},
          {"output_dtype", "u8"}, {"tile", 256}, {"overlap", 16}};
  } else {
    up = merged(std::move(up), tiered);
  }
  stages.push_back(stage("draft-upscale", type,
                         Json::array({port("draft-decode")}),
                         std::move(up)));
  stages.push_back(stage("draft-fit", "image-resample",
                         Json::array({port("draft-upscale")}),
                         {{"width", width}, {"height", height},
                          {"fit", "stretch"}, {"algorithm", "lanczos"}}));
  // Each frame counted as it is done: the upscalers report a frame of
  // their own (or none of how many), the clip's count is Valtz's.
  stages.push_back(stage("draft-tap", ex::kTapType,
                         Json::array({port("draft-fit")}),
                         {{ex::kTapMaxFrames, 0}}));
  stages.push_back(stage(
      "draft-clip", "temporal-stack", Json::array({port("draft-tap")}),
      {{"mode", "video"},
       {"group_size", 0},
       {"max_mb", static_cast<std::int64_t>(frames) * width * height * 3 /
                          (1 << 20) + 64}}));
  stages.push_back(stage("draft-encode", "vae-encode",
                         Json::array({port("draft-clip"), port(vae)}),
                         with_vae({{"unload_when_idle", "destroy"}}, job)));
  return "draft-encode";
}

// The shape of vpipe's MiniMax H3 reference graphs
// (docs/pipelines/minimax-h3-text-to-video-turbo / -preview /
// -first-last-to-video / -last-frame-to-video), with the output written
// Apple-native:
//
//   text-prompt -> diffusion-conditioner -0-> generate-video
//   [first -> first-fit -> vae-encode] -5-> generate-video
//   [last -> last-fit -> vae-encode] -6-> generate-video
//   (a last alone: last-fit -3-> diffusion-conditioner too)
//   <family>-model-config -9-> generate-video
//   generate-video -0-> vae-decode (F16) -> avf-save-video (HEVC 10-bit)
//                  -1-> audio-vae-decode -> save-audio (WAV)
//                  -2-> preview-sink
Result<BuiltGraph>
build_video(const JobSpec& job, const std::optional<RefImage>& first,
            const std::vector<RefMedia>& refs,
            const std::optional<RefImage>& last,
            const EncodingCache* cache, const GuideMedia* guide,
            const ControlMedia* control, const std::vector<PinMedia>& pins)
{
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  std::string cfg_stage = jget<std::string>(vp, "config_stage", "");
  if (!vp.is_object() || vp.empty() || cfg_stage.empty()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no vpipe recipe for {}", job.model.id, job.op));
  }
  if (first && !jget(vp, "first_frame", false)) {
    return make_error(Code::Unsupported, std::format(
        "{} cannot start a clip from a picture", job.model.id));
  }
  // A last frame anchors the clip's end -- after a first (FL2VA), or
  // alone (L2VA: vpipe 4a4a1f3a's generate-video reads port 6 without
  // port 5 as one anchor at the end; an older one drops it, the clip
  // made from words).
  if (last && !jget(vp, "last_frame", false)) {
    return make_error(Code::Unsupported, std::format(
        "{} cannot end a clip on a picture", job.model.id));
  }
  std::string prompt = jget<std::string>(job.params, "prompt", "");
  if (prompt.empty()) {
    return make_error(Code::InvalidArgument, "prompt is empty");
  }
  const Json defaults = jget(vp, "defaults", Json::object());
  // vpipe rounds a clip's edges UP to the grid (and logs it); so does
  // this, so the first frame is fitted to the frame the model makes.
  const int align = std::max(16, jget(vp, "align", 32));
  const int width = ceil_to(
      jget(job.params, "width", jget(defaults, "width", 960)), align);
  const int height = ceil_to(
      jget(job.params, "height", jget(defaults, "height", 544)), align);
  const int frames = jget(job.params, "frames", jget(defaults, "frames", 124));
  const double fps = jget(job.params, "fps", jget(defaults, "fps", 24.0));
  const int steps = jget(job.params, "steps", jget(defaults, "steps", 8));
  const auto seed = jget<std::int64_t>(job.params, "seed", 0);
  // Past 768P the clip is DRAFTED at 768 on its short side (param
  // "draft") and REGENERATED at the size asked (DESIGN §4q): the draft's
  // latent itself enlarged and refined -- never decoded -- its
  // soundtrack the clip's.
  const Json draft = jget(job.params, "draft", Json());
  const bool regen = draft.is_object() && !job.model.regenerate_lora.empty();
  if (draft.is_object() && !regen) {
    return make_error(Code::InvalidArgument,
                      "a draft regenerated needs the refiner's files");
  }
  // References (Ref2VA) are the draft's to read; the refine runs on
  // the refiner's model against words of its own. A continuation is
  // drafted from the clip's own latents -- a regenerated clip keeps its
  // draft's -- and regenerated as the clip was.
  if (regen && job.model.latent_upscaler.empty()) {
    return make_error(Code::InvalidArgument,
                      "a draft regenerated needs its latent upscaler");
  }
  // DWD UltraFrame (Ref2VA's, catalog `ultraframe`; vpipe 483e1b2a): the
  // clip made in TWO STAGES under its adapter -- this generate-video the
  // DRAFT, at `draft_scale` of the size, its latent enlarged by the LMS
  // upscaler and REFINED at the size by a second, its soundtrack carried
  // (ultraframe_stages) -- decoded by the adapter's pixel head.
  const Json uf_spec = jget(vp, "ultraframe", Json());
  const Json tuned = jget(job.params, "tuning", Json::object());
  const bool ultra = uf_spec.is_object() &&
                     jget(tuned, "ultraframe", false);
  // ...its draft enlarged in PIXEL space instead (Custom's
  // `ultraframe_upscaler`; vpipe's minimax-h3-pixel-upscale/1): the draft
  // handed out as the pixel head's frames, each enlarged by RelayVSR or
  // Kandinsky ImageSR, fitted to the size and encoded back to a latent.
  const std::string uf_up =
      ultra ? jget<std::string>(tuned, "ultraframe_upscaler", "latent")
            : "latent";
  // TWO PASSES on the model's own DiT (Custom's `two_pass`, vpipe's
  // minimax-h3-second-pass/1), the same shape: a draft at its own share of
  // the size under the first pass's LoRAs, steps and schedule, enlarged --
  // its latent, or its frames by H3's VAE and a pixel upscaler -- and a
  // second generate-video from a moderate noise under the second pass's,
  // the draft's soundtrack carried. The references are read once: their
  // rows are their own size, the same in both passes. Keyframes and pins
  // are encoded again at the clip's.
  const bool twice = !ultra && jget(vp, "two_pass", Json()).is_object() &&
                     models::own_two_pass(tuned);
  const std::string up_way =
      twice ? jget<std::string>(tuned, "two_pass_upscaler", "latent") : uf_up;
  const bool pixel_up = up_way != "latent";
  if (twice && (regen || job.model.latent_upscaler.empty())) {
    return make_error(Code::InvalidArgument,
                      regen ? "two passes are a draft and a refine of their "
                              "own: no refiner after them"
                            : "two passes need what enlarges the draft");
  }
  if (twice && (control || (guide && !guide->sound_only))) {
    return make_error(Code::InvalidArgument,
                      "two passes follow no control clip and continue none");
  }
  if (ultra && (regen || job.model.latent_upscaler.empty())) {
    return make_error(Code::InvalidArgument,
                      regen ? "DWD UltraFrame is a draft and a refine of "
                              "its own: no refiner after it"
                            : "DWD UltraFrame needs its latent upscaler");
  }
  if (ultra && (first || last || guide || !pins.empty())) {
    return make_error(Code::InvalidArgument,
                      "DWD UltraFrame makes a clip from words or "
                      "references here");
  }
  // Keyframes and a guide BESIDE references (param
  // "keyframes_with_references", vpipe's minimax-h3-keyframes-with-
  // references/1): FL2VA reading references as Ref2VA does, a picture
  // it ends on and a clip it continues through its tail laid after them.
  const bool beside_refs =
      !refs.empty() && jget(job.params, "keyframes_with_references", false);
  if (guide && !guide->sound_only &&
      (first || (!refs.empty() && !beside_refs))) {
    return make_error(Code::InvalidArgument,
                      "a clip guided through a tail opens on nothing else");
  }
  // A control clip beside keyframes, references or a guide only where
  // the controller found vpipe laying it beside them (param
  // "control_beside", vpipe's minimax-h3-control-beside-conditions/1):
  // an older vpipe runs such a request WITHOUT the condition (the release
  // trained on text to video). Never with UltraFrame's two stages.
  if (control && ((control->clip.empty() && control->inpaint.empty()) ||
                  control->inpaint.empty() != control->mask.empty() ||
                  (control->clip.empty() && !control->more_clips.empty()) ||
                  job.model.controlnet.empty())) {
    return make_error(Code::InvalidArgument,
                      "a clip following a control clip, or inpainted, "
                      "needs its clips and the ControlNet's file");
  }
  const bool control_beside = jget(job.params, "control_beside", false);
  if (control &&
      (ultra || ((first || last || guide || !refs.empty()) &&
                 !control_beside))) {
    return make_error(Code::InvalidArgument,
                      "a clip following a control clip is made from "
                      "words alone");
  }
  if (guide && guide->sound_only && !guide->held && !refs.empty() &&
      !beside_refs) {
    return make_error(Code::InvalidArgument,
                      "a sound guides a clip from references only where "
                      "vpipe lays a guide beside them");
  }
  // A family that REFINES in its own denoise (catalog `refine`: MAGI-2's
  // 1080p refiner, set on its config stage): past `above` on the short
  // side its preview is made at `preview` there -- the shape asked, on the
  // grid -- and refined to the size asked (floored to the refine's cells)
  // at the refine's own rate.
  const Json rf = jget(vp, "refine", Json());
  const bool refined =
      rf.is_object() && !regen &&
      std::min(width, height) > jget(rf, "above", 512);
  int refine_w = 0, refine_h = 0;
  if (refined) {
    const int cell = std::max(1, jget(rf, "align", 16));
    const int want_w = jget(job.params, "width", width);
    const int want_h = jget(job.params, "height", height);
    refine_w = std::max(cell, want_w / cell * cell);
    refine_h = std::max(cell, want_h / cell * cell);
  }
  const auto preview_of = [&](int w, int h, bool along_w) {
    const double short_side = jget(rf, "preview", 512);
    const double s = short_side / std::min(width, height);
    return ceil_to(static_cast<int>(std::lround((along_w ? w : h) * s)),
                   align);
  };
  // The draft of two passes, its size as said (UltraFrame's own share the
  // release's, 768 x 1344 for 1440 x 2560), on the grid.
  const auto [first_w, first_h] = models::draft_size(
      tuned, width, height, align,
      twice ? 0.8 : jget(uf_spec, "draft_scale", 0.5333333));
  // The size the model makes: the draft's, the preview refined, or the
  // clip's.
  const int gen_w = regen ? ceil_to(jget(draft, "width", width), align)
                    : ultra || twice ? first_w
                    : refined ? preview_of(width, height, true)
                              : width;
  const int gen_h = regen ? ceil_to(jget(draft, "height", height), align)
                    : ultra || twice ? first_h
                    : refined ? preview_of(width, height, false)
                              : height;
  // The clip as written: a refined one at the refine's size and rate.
  const double out_fps = refined ? jget(rf, "fps", fps) : fps;

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                              kept.ext);
  g.audio_part = job.output_dir / std::format("{}-sound.wav", jid);
  g.sound = kept.sound;
  g.width = refined ? refine_w : width;
  g.height = refined ? refine_h : height;

  const Json rv = jget(vp, "references", Json());
  if (!refs.empty() && !rv.is_object()) {
    return make_error(Code::Unsupported, std::format(
        "{} does not read references", job.model.id));
  }
  if (!refs.empty() && (first || last) && !beside_refs) {
    return make_error(Code::InvalidArgument,
                      "a clip opens on a picture or reads references");
  }
  // A reference model asked for a clip from words (catalog
  // `references.prompt_only`): vpipe's prompt-only request, its encoder
  // handed an EMPTY reference list -- the Ref2VA weights refuse a
  // conditioning that carries none (diffusion-conditioner's), and its
  // sequence has no keyframe.
  const bool prompt_only = refs.empty() && rv.is_object() &&
                           jget(rv, "prompt_only", false);
  if (prompt_only && first) {
    return make_error(Code::InvalidArgument, std::format(
        "{} does not open on a picture", job.model.id));
  }

  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  // The words, read by whichever encoder runs (none, both kept).
  Json prompt_stage = stage("text-prompt", "text-prompt", Json::array(),
                            {{"text", prompt}});
  bool prompt_read = false;
  // What conditions the denoise, and the reference rows when there are
  // references.
  Json cond = port("diffusion-conditioner");
  Json ref_video = unwired(), ref_audio = unwired();
  // The first sound reference, when the clip keeps its sound.
  const RefMedia* song = nullptr;
  // The clip continued, stacked: what the new clip's seam is matched to.
  std::string seam_ref;

  // The pictures the clip opens and ends on: each decoded into a lease
  // at its own size (capped), cropped with Lanczos to fill the frame
  // exactly -- vpipe drops an anchor of another size, and the clip
  // silently becomes text-to-video. The first takes the look the request
  // lays on it (as an edit's base); the last comes as its asset looks.
  // (At the size the model makes; a second pass's, at the clip's.)
  const auto keyframe_fit = [&](bool full) {
    return Json{{"width", full ? width : gen_w},
                {"height", full ? height : gen_h},
                {"fit", "crop"}, {"algorithm", "lanczos"}};
  };
  auto keyframe_feed = [&](const RefImage& pic, const std::string& id,
                           bool opens, bool full = false) {
    RefFeed f;
    f.stage = id;
    f.path = pic.path;
    f.base = true;
    f.channels = 3;
    if (opens) {
      f.adjust = media::adjustments_from_json(
          jget(job.params, "base_adjust", Json::object()));
      f.crop = media::crop_from_json(
          jget(job.params, "base_crop", Json::object()));
    }
    const media::PixelSize own_size = picture_size(pic.size, f.crop);
    const double own =
        static_cast<double>(own_size.width) * own_size.height;
    f.size = own > kMaxFeedArea ? fit_area(own_size, kMaxFeedArea, 1)
                                : own_size;
    f.fitted = {full ? width : gen_w, full ? height : gen_h};
    return f;
  };
  // Its picture as fitted, laid once whoever reads it: the VAE that
  // anchors the denoise on it, the prompt encoder that is shown it.
  std::set<std::string> keyframes_laid;
  auto keyframe_picture = [&](const RefImage& pic, const std::string& id,
                              bool opens, bool full = false) {
    if (keyframes_laid.insert(id).second) {
      RefFeed f = keyframe_feed(pic, id, opens, full);
      stages.push_back(stage(f.stage, ex::kSourceType, Json::array(),
                             Json::object()));
      stages.push_back(stage(id + "-fit", "image-resample",
                             Json::array({port(f.stage)}),
                             keyframe_fit(full)));
      g.references.push_back(std::move(f));
    }
    return port(id + "-fit");
  };
  // Pika H3 Flex's recipe (vpipe's pika-h3-flex graphs): the keyframes
  // are SHOWN to the prompt encoder too, ahead of the words -- FL2VA's
  // own presentation, "<Picture 1>: ", the picture its prompts name. A
  // last frame alone is shown so whatever runs, as vpipe's
  // last-frame-to-video graph shows it: on the first picture's port, the
  // <Picture 1> its prompt names.
  const bool show_keyframes =
      refs.empty() && !prompt_only && (first || last) &&
      (!first ||
       jget(jget(job.params, "tuning", Json::object()), "pika_flex",
            false) ||
       // pi-H3's graphs show them too (vpipe's pi-h3-first-*-to-video).
       jget(jget(job.params, "tuning", Json::object()), "pi_h3", false) ||
       // ...and a family whose encoder always reads its picture (catalog
       // `keyframes_to_encoder`: MAGI-2's, "<Figure 1>").
       jget(vp, "keyframes_to_encoder", false));
  // Its CFG against the conditioner's second output, the negative prompt
  // (catalog `negative`: MAGI-2's fixed one) -- read where it is made,
  // so nothing of this clip's encodings is kept: a kept conditioning
  // carries the first output alone.
  const bool negative =
      jget<std::string>(vp, "negative", "") == "conditioner";
  if (negative) {
    cache = nullptr;
  }
  // UltraFrame reads its references twice -- the draft's at the draft's
  // area, the refine's up to a short edge (`refine_short_edge`) -- so
  // nothing of them is kept: one encoding would stand for two.
  if (ultra && !refs.empty()) {
    cache = nullptr;
  }
  // The refine's conditioning and reference rows (UltraFrame): the
  // draft's, unless the references are read again at its size.
  Json refine_cond, refine_ref_video, refine_ref_audio;
  if (refs.empty() && !prompt_only) {
    // The prompt encoder (Qwen3-VL-32B for H3) streams, and is dropped
    // before the denoise: the two never share the machine. KEPT
    // (encoding-cache.h): the words and its config are all it reads --
    // and the keyframes, shown it.
    const Json ccfg = jget(vp, "conditioner", Json::object());
    std::string key;
    if (cache) {
      Json doc = {{"stage", "diffusion-conditioner"},
                  {"config", ccfg},
                  {"prompt", prompt}};
      bool hashed = true;
      if (show_keyframes) {
        Json shown = Json::array();
        for (const auto& [pic, id, opens] :
             {std::tuple{first, "first", true},
              std::tuple{last, "last", false}}) {
          if (pic) {
            hashed = hashed && !pic->hash.is_zero();
            shown.push_back(picture_doc(pic->hash,
                                        keyframe_feed(*pic, id, opens),
                                        keyframe_fit(false)));
          }
        }
        doc["keyframes"] = std::move(shown);
      }
      if (hashed) {
        key = encoding_key("conditioning",
                           encoding_doc(*cache, job, "conditioning", doc));
      }
    }
    if (!key.empty() && cache->kept(key)) {
      stages.push_back(stage(kKeptConditioning, ex::kSourceType,
                             Json::array(), Json::object()));
      cond = port(kKeptConditioning);
      g.encodings.push_back({key, "conditioning", true,
                             {{"conditioning", kKeptConditioning}}});
    } else {
      prompt_read = true;
      // 0 text, 1 negative, 2 model, 3 / 4 the keyframes shown -- a
      // last alone on 3, its <Picture 1>.
      Json cin = Json::array({port("text-prompt"), unwired(),
                              port("model-select")});
      if (show_keyframes && first) {
        cin.push_back(keyframe_picture(*first, "first", true));
        cin.push_back(last ? keyframe_picture(*last, "last", false)
                           : unwired());
      } else if (show_keyframes) {
        cin.push_back(keyframe_picture(*last, "last", false));
      }
      stages.push_back(stage("diffusion-conditioner",
                             "diffusion-conditioner", std::move(cin),
                             with_encoder(ccfg, job)));
      if (!key.empty()) {
        stages.push_back(sink(kConditioningTap, cond, false));
        g.encodings.push_back({key, "conditioning", false,
                               {{"conditioning", kConditioningTap}}});
      }
    }
  } else {
    // vpipe's video-ref-encoder: the prompt and the references, read in
    // order -- its `references` list first, then its six ports, which is
    // the order the job lists them in (the controller's). Each port's
    // stages are gathered apart: KEPT, the encoder and what only it reads
    // go, and the seam's clip stays.
    Json files = Json::array();
    Json enc_in = Json::array({port("text-prompt"), port("model-select")});
    Json attach = Json::array();
    std::vector<std::pair<std::string, Json>> port_stages;  // id, stages
    Json made = Json::array();  // what each reference is, for its key
    bool hashed = true;
    int ref = 0;  // reference ports used, 1..6
    // The references the encoder keeps WHOLE, by their number in the
    // order it reads them -- the list, then the ports, a clip's sound
    // with it: the order they come in. It cuts every other one to the
    // clip's length (`frames`), as the model's makers' code does.
    Json whole = Json::array();
    for (std::size_t k = 0; k < refs.size(); ++k) {
      if (refs[k].whole) {
        whole.push_back(static_cast<int>(k) + 1);
      }
    }
    for (const auto& r : refs) {
      if (r.kind == "audio" && !song) {
        song = &r;
      }
      hashed = hashed && !r.hash.is_zero();
      made.push_back({{"hash", r.hash.hex()}, {"kind", r.kind},
                      {"list", r.list}, {"audio", r.audio},
                      {"first", r.first}, {"count", r.count},
                      {"fps", r.fps}, {"start_s", r.start_s},
                      {"duration_s", r.duration_s}, {"whole", r.whole},
                      {"alone", r.alone}});
      // Carried latents are part of what it reads: by their bytes and
      // the window taken.
      for (const auto& [k, w] : {std::pair{"latent", &r.latent},
                                 std::pair{"audio_latent",
                                           &r.audio_latent}}) {
        if (!w->empty()) {
          hashed = hashed && !w->hash.is_zero();
          made.back()[k] = {{"hash", w->hash.hex()}, {"start", w->start},
                            {"count", w->count}};
        }
      }
      if (r.refmod) {
        // A RefMod's member (DESIGN §4s), its latent carried whole.
        const auto latent = [&](const std::string& lid, Json sb) {
          sb["latent"] = true;
          Json ls = Json::array();
          ls.push_back(stage(lid, "load-tensor", Json::array(),
                             {{"path", r.latent.path.string()},
                              {"sideband", std::move(sb)}}));
          port_stages.emplace_back(lid, std::move(ls));
          enc_in.push_back(port(lid));
        };
        // The video model's ALONE (ComfyUI's RefMod Apply): the latent
        // on one port, not presented -- a picture's a still on the clock.
        if (r.alone) {
          Json sb = {{"present", false}};
          if (r.kind == "image") {
            sb["image"] = true;
          }
          latent(std::format("ref{}", ++ref), std::move(sb));
          continue;
        }
        if (r.kind == "audio") {
          latent(std::format("ref{}", ++ref), {{"attach", false}});
          continue;
        }
        // Its pixels for the vision tower: the latent decoded -- a clip
        // as one beat (vae-decode's `clip`), a picture its one frame.
        const std::string id = std::format("ref{}", ++ref);
        Json ps = Json::array();
        ps.push_back(stage(id + "-latent", "load-tensor", Json::array(),
                           {{"path", r.latent.path.string()}}));
        ps.push_back(stage(id, "vae-decode",
                           Json::array({port(id + "-latent"),
                                        port(vae_source(job, stages))}),
                           with_vae({{"unload_when_idle", "destroy"},
                                     {"fps", 24.0}}, job)));
        port_stages.emplace_back(id, std::move(ps));
        enc_in.push_back(port(id, r.kind == "video" ? 1 : 0));
        // Its rows: the RefMod's own, folded onto those pixels.
        latent(std::format("ref{}", ++ref), {{"attach", true}});
        continue;
      }
      if (r.list) {
        files.push_back(r.path.string());
        continue;
      }
      if (r.kind == "video") {
        const std::string id = std::format("ref{}", ++ref);
        Json ps = Json::array();
        ps.push_back(stage(id + "-read", "load-video", Json::array(),
                           {{"input_url", r.path.string()},
                            {"enable_audio", false}}));
        ps.push_back(stage(id + "-rgb", "video-to-rgb",
                           Json::array({port(id + "-read")}),
                           {{"output_dtype", "u8"}}));
        // Exact to the frame (a seek lands on a keyframe).
        std::string last = id + "-rgb";
        if (r.first > 0 || r.count > 0) {
          Json slice = {{"start", r.first}};
          if (r.count > 0) {
            slice["end"] = r.first + r.count;
          }
          ps.push_back(stage(id + "-span", "temporal-slice",
                             Json::array({port(last)}), slice));
          last = id + "-span";
        }
        // The whole span in one beat: its bytes, with room.
        const double mb = static_cast<double>(std::max<std::int64_t>(
                              r.count > 0 ? r.count : 362, 1)) *
                          3.0 * std::max(r.width, 1) *
                          std::max(r.height, 1) / (1024.0 * 1024.0);
        ps.push_back(stage(id, "temporal-stack",
                           Json::array({port(last)}),
                           {{"mode", "video"}, {"group_size", 0},
                            {"max_mb", std::max(256, static_cast<int>(
                                                         mb) + 64)}}));
        port_stages.emplace_back(id, std::move(ps));
        enc_in.push_back(port(id));
        if (r.continues) {
          seam_ref = id;
        }
        // Its own latents, CARRIED: a load-tensor window on a port of
        // its own, folded onto the clip (vpipe's `attach`) -- the video
        // rows the VAE would have made, the soundtrack's in place of its
        // sound.
        const auto carried = [&](const LatentWindow& w, int axis) {
          const std::string lid = std::format("ref{}", ++ref);
          Json sb = {{"latent", true}, {"attach", true}};
          if (axis == 1) {
            sb["fps"] = r.fps;
          }
          Json ls = Json::array();
          ls.push_back(stage(lid, "load-tensor", Json::array(),
                             {{"path", w.path.string()},
                              {"axis", axis},
                              {"start", w.start},
                              {"count", w.count},
                              {"sideband", sb}}));
          port_stages.emplace_back(lid, std::move(ls));
          enc_in.push_back(port(lid));
        };
        if (!r.latent.empty()) {
          carried(r.latent, 1);
        }
        if (!r.audio_latent.empty()) {
          carried(r.audio_latent, 2);
          continue;
        }
        if (!r.audio) {
          continue;
        }
      }
      // A sound on a port: a clip's own (attached to it), or a trimmed
      // one -- at the audio VAE's rate, stereo.
      const std::string id = std::format("ref{}", ++ref);
      Json read = {{"input_url", r.path.string()}};
      if (r.start_s > 0) {
        read["start_s"] = r.start_s;
      }
      if (r.duration_s > 0) {
        read["duration_s"] = r.duration_s;
      }
      Json ps = Json::array();
      ps.push_back(stage(id + "-read", "load-audio", Json::array(), read));
      ps.push_back(stage(id + "-pcm", "audio-to-pcm",
                         Json::array({port(id + "-read")}),
                         {{"output_sample_rate", 32000},
                          {"channels", 2},
                          {"chunk_duration_s",
                           r.duration_s > 0 ? r.duration_s : 30.0},
                          {"max_chunk_duration_s", 60.0}}));
      ps.push_back(stage(id, "temporal-stack",
                         Json::array({port(id + "-pcm")}),
                         {{"mode", "audio"}, {"group_size", 0}}));
      port_stages.emplace_back(id, std::move(ps));
      enc_in.push_back(port(id));
      if (r.kind == "video") {
        attach.push_back(ref);
      }
    }
    if (ref > jget(rv, "ports", 6)) {
      return make_error(Code::InvalidArgument, std::format(
          "{} reference ports wanted, {} there", ref, jget(rv, "ports", 6)));
    }
    Json enc = merged({{"frames", frames}},
                      jget(rv, "encoder", Json::object()));
    if (!attach.empty()) {
      enc["attach_audio"] = attach;
    }
    if (!whole.empty()) {
      enc["whole_references"] = whole;
    }
    // Its key: the words, its config, every reference as content (the
    // files' paths left out: their bytes say what they are).
    std::string key;
    if (cache && hashed) {
      key = encoding_key("references",
                         encoding_doc(*cache, job, "references",
                                      {{"stage", "video-ref-encoder"},
                                       {"config", enc},
                                       {"prompt", prompt},
                                       {"references", made}}));
    }
    // Prompt only, the list is there and empty: left out, the encoder
    // would take the request for an unwired graph and skip it.
    if (!files.empty() || prompt_only) {
      enc["references"] = files;
    }
    static constexpr std::array<const char*, 3> kRefPorts = {
        "conditioning", "ref_video", "ref_audio"};
    if (!key.empty() && cache->kept(key)) {
      EncodingIo io{key, "references", true, {}};
      std::array<Json, 3> fed;
      for (std::size_t k = 0; k < kRefPorts.size(); ++k) {
        const std::string id = std::format("references-kept-{}",
                                           kRefPorts[k]);
        stages.push_back(stage(id, ex::kSourceType, Json::array(),
                               Json::object()));
        io.ports.push_back({kRefPorts[k], id});
        fed[k] = port(id);
      }
      g.encodings.push_back(std::move(io));
      cond = fed[0];
      ref_video = fed[1];
      ref_audio = fed[2];
      // The clip continued is still read: its seam is matched to it.
      for (auto& [id, ps] : port_stages) {
        if (id == seam_ref) {
          for (auto& st : ps) {
            stages.push_back(std::move(st));
          }
        }
      }
    } else {
      prompt_read = true;
      for (auto& [id, ps] : port_stages) {
        for (auto& st : ps) {
          stages.push_back(std::move(st));
        }
      }
      // UltraFrame: the draft's references at its area, scaled to it
      // (the release's 'match'); the refine's read again by an encoder
      // of their own, up to a short edge and never scaled UP (its 'max':
      // a picture under it kept at its size).
      if (ultra && !refs.empty()) {
        Json renc = enc;
        renc["reference_image_short_edge"] =
            jget(uf_spec, "refine_short_edge", 2048);
        renc["reference_image_upscale"] = false;
        enc["reference_image_short_edge"] = 0;
        enc["reference_image_max_pixels"] =
            static_cast<std::int64_t>(gen_w) * gen_h;
        stages.push_back(stage("refine-ref-encoder", "video-ref-encoder",
                               enc_in,
                               with_vae(with_encoder(std::move(renc), job),
                                        job)));
        refine_cond = port("refine-ref-encoder", 0);
        refine_ref_video = port("refine-ref-encoder", 1);
        refine_ref_audio = port("refine-ref-encoder", 2);
      }
      stages.push_back(stage("video-ref-encoder", "video-ref-encoder",
                             std::move(enc_in),
                             with_vae(with_encoder(std::move(enc), job),
                                      job)));
      cond = port("video-ref-encoder", 0);
      ref_video = port("video-ref-encoder", 1);
      ref_audio = port("video-ref-encoder", 2);
      if (!key.empty()) {
        EncodingIo io{key, "references", false, {}};
        for (std::size_t k = 0; k < kRefPorts.size(); ++k) {
          const std::string id = std::format("references-tap-{}",
                                             kRefPorts[k]);
          stages.push_back(sink(id, port("video-ref-encoder",
                                         static_cast<int>(k)), false));
          io.ports.push_back({kRefPorts[k], id});
        }
        g.encodings.push_back(std::move(io));
      }
    }
  }
  if (prompt_read) {
    stages.insert(stages.begin() + 1, std::move(prompt_stage));
  }
  const bool keep_song = song && jget(job.params, "reference_sound", false);

  // The family's own knobs -- its sigma shifts, the run-time adapter, the
  // preview TAE -- ride one config beat into generate-video's port 9.
  Json cfg = jget(vp, "config", Json::object());
  lay_loras(cfg, job, twice ? 1 : 0);
  lay_dials(cfg, job, true);
  // Favor's Custom: the two schedules' shifts (whole numbers, sent as the
  // reals the stage declares), and the VDN branch beside the DiT (its
  // folder).
  {
    const Json t = jget(job.params, "tuning", Json::object());
    for (const char* k : {"video_shift", "audio_shift"}) {
      if (t.is_object() && t.contains(k) && t[k].is_number()) {
        cfg[k] = t[k].get<double>();
      }
    }
    // The schedules as run, the video's and the audio's (vpipe's
    // `sigmas`, `audio_sigmas`), in place of their shifts' grids -- the
    // draft's only: a 2K refine's config is its own.
    if (const auto v = run_sigmas_of(job, "video_sigmas"); !v.empty()) {
      cfg["sigmas"] = v;
    }
    if (const auto a = run_sigmas_of(job, "audio_sigmas"); !a.empty()) {
      cfg["audio_sigmas"] = a;
    }
    // TaoMate's method, said either way: its adapter in the first slot
    // runs the streaming method when on, and nothing else ever does --
    // but as a plain LoRA (`taomate_lora`): the ordinary denoise with it.
    if (t.is_object() && t.contains("taomate") &&
        t["taomate"].is_boolean()) {
      const bool method = t["taomate"].get<bool>() &&
                          !jget(t, "taomate_lora", false);
      cfg["taomate"] = method ? "on" : "off";
    }
  }
  if (!job.model.branch.empty()) {
    cfg["linear_branch"] = job.model.branch.string();
  }
  // The ControlNet beside the DiT, at Custom's strength (the release's
  // `control_context_scale`, 1 its own).
  if (control) {
    cfg["controlnet"] = job.model.controlnet.string();
    cfg["controlnet_scale"] = jget(tuned, "controlnet_scale", 1.0);
    // A strength each control, the first's first (the controller's
    // "controlnet_scales": given, or Custom's shared between them).
    if (const Json s = jget(job.params, "controlnet_scales", Json());
        s.is_array() && !s.empty()) {
      // The config stage's string, "0.3, 0.7" (as its `sigmas`).
      std::string list;
      for (const Json& v : s) {
        list += std::format("{}{}", list.empty() ? "" : ", ",
                            v.is_number() ? v.get<double>() : 1.0);
      }
      cfg["controlnet_scales"] = list;
      cfg["controlnet_scale"] = s[0];
    }
  }
  // UltraFrame's mode (vpipe's `two_stage_mode`): its steps and grid.
  if (ultra) {
    cfg["two_stage_mode"] =
        jget<std::string>(tuned, "ultraframe_mode", "fast");
    // The refine's noise, where it is not the mode's own (catalog
    // `noise`, rounded: left out, vpipe runs the release's to the digit).
    const double own = jget(
        jget(uf_spec, "noise", Json::object()),
        jget<std::string>(tuned, "ultraframe_mode", "fast").c_str(), 0.72);
    const double asked = jget(tuned, "ultraframe_noise", own);
    if (std::abs(asked - own) > 5e-4) {
      cfg["refine_start_sigma"] = asked;
    }
  }
  // A config stage that takes the steps over generate-video's (catalog
  // `config_steps`: MAGI-2's, its default 100 otherwise) and the flow
  // shift (`config_shift`, Custom's Shift); the refine's size.
  if (jget(vp, "config_steps", false)) {
    cfg["steps"] = steps;
  }
  if (vp.contains("config_shift")) {
    const Json t = jget(job.params, "tuning", Json::object());
    cfg["shift"] = t.is_object() && t.contains("shift") &&
                           t["shift"].is_number()
                       ? t["shift"].get<double>()
                       : jget(vp, "config_shift", 5.0);
  }
  if (refined) {
    cfg["refine_width"] = refine_w;
    cfg["refine_height"] = refine_h;
  }
  if (!job.model.preview.empty() && jget(job.params, "preview", true)) {
    cfg["preview_vae"] = job.model.preview.string();
    cfg["preview_every"] = jget(job.params, "preview_every", 1);
    cfg["preview_max_edge"] = jget(job.params, "preview_max_edge", 512);
    g.preview_sink = "preview-sink";
  }
  // A VIDEO TOKEN ATTENTION MAP (vpipe's minimax-h3-video-attention/1):
  // its chunks in latent frames, the controller's (assist::
  // attention_keys) -- and pinned pictures following their chunk.
  const Json vattn = jget(job.params, "video_attention", Json());
  if (vattn.is_object()) {
    cfg["video_attention_map"] = jget<std::string>(vattn, "map", "");
    cfg["video_attention_chunk_frames"] =
        jget<std::string>(vattn, "chunk_frames", "");
    if (jget<std::string>(vattn, "pins", "all") == "chunk") {
      cfg["video_attention_pins"] = "chunk";
    }
  }
  cfg = merged(cfg, declared_of(job, "config"));
  stages.push_back(stage(cfg_stage, cfg_stage, Json::array(), cfg));
  // Refined: its steps, the refine's as set or the option's default.
  if (refined && jget(vp, "config_steps", false)) {
    int own = 0;
    for (const auto& o : jget(vp, "options", Json::array())) {
      if (jget<std::string>(o, "key", "") == "refine_steps") {
        own = jget(o, "default", 0);
      }
    }
    g.preview_steps = steps;
    g.refine_steps = jget(cfg, "refine_steps", own);
  }

  // Each keyframe VAE-encoded, its latent the anchor.
  auto keyframe = [&](const RefImage& pic, const std::string& id,
                      bool opens, bool full = false) {
    // KEPT (encoding-cache.h): the picture as fitted is all it reads.
    std::string key;
    if (cache && !pic.hash.is_zero()) {
      key = encoding_key("keyframe",
                         encoding_doc(*cache, job, "keyframe",
                                      {{"stage", "vae-encode"},
                                       {"picture",
                                        picture_doc(pic.hash,
                                                    keyframe_feed(pic, id,
                                                                  opens,
                                                                  full),
                                                    keyframe_fit(full))}}));
    }
    if (!key.empty() && cache->kept(key)) {
      const std::string kept = id + "-latent-kept";
      stages.push_back(stage(kept, ex::kSourceType, Json::array(),
                             Json::object()));
      g.encodings.push_back({key, "keyframe", true, {{"latent", kept}}});
      return port(kept);
    }
    stages.push_back(stage(id + "-latent", "vae-encode",
                           Json::array({keyframe_picture(pic, id, opens,
                                                         full),
                                        port("model-select")}),
                           with_vae({{"unload_when_idle", "always"}}, job)));
    if (!key.empty()) {
      const std::string tap = id + "-latent-tap";
      stages.push_back(sink(tap, port(id + "-latent"), false));
      g.encodings.push_back({key, "keyframe", false, {{"latent", tap}}});
    }
    return port(id + "-latent");
  };
  // PINNED PICTURES, each an anchor at a frame of its own.
  Json pin_list = unwired(), pin_list_full = unwired();
  std::string pin_frames, pin_steps;
  if (!pins.empty()) {
    Json items = Json::array(), full = Json::array();
    for (std::size_t i = 0; i < pins.size(); ++i) {
      const PinMedia& p = pins[i];
      if (p.frame < 0 || p.frame >= frames || p.steps < 0) {
        return make_error(Code::InvalidArgument,
                          "a picture is pinned at a frame of the clip");
      }
      items.push_back(keyframe(p.picture, std::format("pin-{}", i + 1),
                               false));
      if (twice) {
        full.push_back(keyframe(p.picture,
                                std::format("pin-{}-full", i + 1), false,
                                true));
      }
      pin_frames += std::format("{}{}", i ? "," : "", p.frame);
      pin_steps += std::format("{}{}", i ? "," : "", p.steps);
    }
    stages.push_back(stage("pin-list", "tensor-list", items,
                           Json::object()));
    pin_list = port("pin-list");
    if (twice) {
      stages.push_back(stage("pin-list-full", "tensor-list", full,
                             Json::object()));
      pin_list_full = port("pin-list-full");
    }
  }
  Json anchor = unwired(), anchor_last = unwired();
  Json anchor_full = unwired(), anchor_last_full = unwired();
  if (first) {
    anchor = keyframe(*first, "first", true);
    if (twice) {
      anchor_full = keyframe(*first, "first-full", true, true);
    }
  }
  if (last) {
    anchor_last = keyframe(*last, "last", false);
    if (twice) {
      anchor_last_full = keyframe(*last, "last-full", false, true);
    }
  }

  // A GUIDE (FL2VA, DESIGN §4e): the clip continued's tail, its latent
  // frames and its soundtrack pinned over the new clip's first frames
  // (generate-video's guide ports, vpipe's frame 0 by default) -- the
  // windows of the latents it kept, else its tail encoded here: its
  // frames fitted to the clip's size and through the video VAE, its
  // sound through the audio VAE. Or a SOUND alone (`sound_only`): its
  // soundtrack pinned over the whole clip, the picture made to it.
  Json guide_video = unwired(), guide_audio = unwired();
  if (guide && guide->kept()) {
    stages.push_back(stage("guide-latent", "load-tensor", Json::array(),
                           {{"path", guide->latent.path.string()},
                            {"axis", 1},
                            {"start", guide->latent.start},
                            {"count", guide->latent.count}}));
    guide_video = port("guide-latent");
    if (!guide->audio_latent.empty()) {
      stages.push_back(stage("guide-audio", "load-tensor", Json::array(),
                             {{"path", guide->audio_latent.path.string()},
                              {"axis", 2},
                              {"start", guide->audio_latent.start},
                              {"count", guide->audio_latent.count}}));
      guide_audio = port("guide-audio");
    }
  } else if (guide && !guide->sound_only) {
    stages.push_back(stage("guide-read", "load-video", Json::array(),
                           {{"input_url", guide->clip.string()},
                            {"enable_audio", false}}));
    stages.push_back(stage("guide-rgb", "video-to-rgb",
                           Json::array({port("guide-read")}),
                           {{"output_dtype", "u8"}}));
    stages.push_back(stage("guide-span", "temporal-slice",
                           Json::array({port("guide-rgb")}),
                           {{"start", guide->first},
                            {"end", guide->first + guide->count}}));
    stages.push_back(stage("guide-fit", "image-resample",
                           Json::array({port("guide-span")}),
                           {{"width", gen_w}, {"height", gen_h},
                            {"fit", "crop"}, {"algorithm", "lanczos"}}));
    const double mb = static_cast<double>(std::max<std::int64_t>(
                          guide->count, 1)) *
                      3.0 * gen_w * gen_h / (1024.0 * 1024.0);
    stages.push_back(stage("guide-stack", "temporal-stack",
                           Json::array({port("guide-fit")}),
                           {{"mode", "video"}, {"group_size", 0},
                            {"max_mb", std::max(256, static_cast<int>(mb) +
                                                         64)}}));
    stages.push_back(stage("guide-latent", "vae-encode",
                           Json::array({port("guide-stack"),
                                        port("model-select")}),
                           with_vae({{"unload_when_idle", "always"}}, job)));
    guide_video = port("guide-latent");
  }
  if (guide && !guide->kept() && guide->audio) {
    Json read = {{"input_url", guide->clip.string()}};
    if (guide->start_s > 0) {
      read["start_s"] = guide->start_s;
    }
    if (guide->duration_s > 0) {
      read["duration_s"] = guide->duration_s;
    }
    stages.push_back(stage("guide-sound", "load-audio", Json::array(),
                           std::move(read)));
    stages.push_back(stage("guide-pcm", "audio-to-pcm",
                           Json::array({port("guide-sound")}),
                           {{"output_sample_rate", 32000},
                            {"channels", 2},
                            {"chunk_duration_s",
                             std::max(guide->duration_s, 1.0)},
                            {"max_chunk_duration_s", 60.0}}));
    stages.push_back(stage("guide-audio", "audio-vae-encode",
                           Json::array({port("guide-pcm"),
                                        port("model-select")}),
                           with_vae({{"unload_when_idle", "always"}},
                                    job)));
    guide_audio = port("guide-audio");
  }

  // The CONTROL CLIP (ControlNet): read, at the clip's rate, CUT to the
  // frames made, fitted to the frame the denoise makes (a 2K draft's),
  // stacked into one clip and encoded by the model's own video VAE.
  // INPAINTED, the clip kept outside its mask and the mask alike, the
  // two encoded together (vae-encode's `mask` port: the inpaint
  // condition). A mask picture masks every frame.
  const double clip_mb = static_cast<double>(std::max(frames, 1)) * 3.0 *
                         gen_w * gen_h / (1024.0 * 1024.0);
  auto clip_read = [&](const std::string& id, const fs::path& file) {
    stages.push_back(stage(id + "-read", "load-video", Json::array(),
                           {{"input_url", file.string()},
                            {"enable_audio", false}}));
    stages.push_back(stage(id + "-rgb", "video-to-rgb",
                           Json::array({port(id + "-read")}),
                           {{"output_dtype", "u8"}}));
    stages.push_back(stage(id + "-rate", "temporal-resample",
                           Json::array({port(id + "-rgb")}),
                           {{"output_fps", fps}, {"method", "nearest"}}));
    stages.push_back(stage(id + "-span", "temporal-slice",
                           Json::array({port(id + "-rate")}),
                           {{"start", 0}, {"end", frames}}));
    stages.push_back(stage(id + "-fit", "image-resample",
                           Json::array({port(id + "-span")}),
                           {{"width", gen_w}, {"height", gen_h},
                            {"fit", "crop"}, {"algorithm", "bilinear"}}));
    stages.push_back(stage(id + "-stack", "temporal-stack",
                           Json::array({port(id + "-fit")}),
                           {{"mode", "video"}, {"group_size", 0},
                            {"max_mb", std::max(256,
                                                static_cast<int>(clip_mb) +
                                                    64)}}));
    return port(id + "-stack");
  };
  Json control_latent = unwired();
  if (control && !control->clip.empty()) {
    const Json clip = clip_read("control", control->clip);
    stages.push_back(stage("control-latent", "vae-encode",
                           Json::array({clip, port("model-select")}),
                           with_vae({{"unload_when_idle", "always"}}, job)));
    control_latent = port("control-latent");
  }
  // FURTHER CONTROL CLIPS (vpipe's minimax-h3-several-controls/1): each
  // read and encoded alike, one list for generate-video's port 17.
  Json control_list = unwired();
  if (control && !control->more_clips.empty()) {
    Json items = Json::array();
    for (std::size_t i = 0; i < control->more_clips.size(); ++i) {
      const std::string id = "control-" + std::to_string(i + 2);
      const Json clip = clip_read(id, control->more_clips[i]);
      stages.push_back(stage(id + "-latent", "vae-encode",
                             Json::array({clip, port("model-select")}),
                             with_vae({{"unload_when_idle", "always"}},
                                      job)));
      items.push_back(port(id + "-latent"));
    }
    stages.push_back(stage("control-list", "tensor-list", items,
                           Json::object()));
    control_list = port("control-list");
  }
  Json inpaint_condition = unwired();
  if (control && !control->inpaint.empty()) {
    const Json clip = clip_read("inpaint", control->inpaint);
    Json mask;
    if (control->mask_still) {
      stages.push_back(stage("mask-read", "load-image", Json::array(),
                             {{"url", control->mask.string()},
                              {"dtype", "f16"},
                              {"decoder", "imageio"},
                              {"alpha", "drop"}}));
      stages.push_back(stage("mask-fit", "image-resample",
                             Json::array({port("mask-read")}),
                             {{"width", gen_w}, {"height", gen_h},
                              {"fit", "crop"}, {"algorithm", "bilinear"}}));
      mask = port("mask-fit");
    } else {
      mask = clip_read("mask", control->mask);
    }
    stages.push_back(stage("inpaint-latent", "vae-encode",
                           Json::array({clip, port("model-select"),
                                        unwired(), mask}),
                           with_vae({{"unload_when_idle", "always"}}, job)));
    inpaint_condition = port("inpaint-latent");
  }

  // generate-video: 0 cond, 1 neg (inert: H3 is guidance-distilled),
  // 2 model, 3 sampler (the person's, else its own; the re-noise seed
  // the clip's), 4 scheduler (H3 brings its own), 5 / 6 first / last
  // keyframe, 7 / 8 Ref2VA rows, 9 model_config -- and 12 / 13 a guide's
  // latent and soundtrack.
  const Json neg = negative && prompt_read
                       ? port("diffusion-conditioner", 1)
                       : unwired();
  const Json sampler = sampler_port(job, stages, 0);
  Json gen_in = Json::array({cond, neg, port("model-select"),
                             sampler, unwired(), anchor, anchor_last,
                             ref_video, ref_audio, port(cfg_stage)});
  if (guide || control) {
    for (const Json& j : {unwired(), unwired(), guide_video, guide_audio}) {
      gen_in.push_back(j);
    }
  }
  // ...14 a two-stage refine's soundtrack (UltraFrame's own), 15 the
  // control's latent, 16 the inpaint condition, 17 further controls.
  if (control) {
    gen_in.push_back(unwired());
    gen_in.push_back(control_latent);
    if (!control->inpaint.empty() || !control->more_clips.empty()) {
      gen_in.push_back(inpaint_condition);
    }
    if (!control->more_clips.empty()) {
      gen_in.push_back(control_list);
    }
  }
  // ...18 the pictures pinned, 19 a soundtrack held as the clip's own.
  const bool held = guide && guide->held;
  if (!pins.empty() || held) {
    if (held && gen_in.size() > 13) {
      gen_in[13] = unwired();
    }
    while (gen_in.size() < 18) {
      gen_in.push_back(unwired());
    }
    gen_in.push_back(pin_list);
    if (held) {
      gen_in.push_back(guide_audio);
    }
  }
  Json gen_cfg = {{"width", gen_w}, {"height", gen_h}, {"frames", frames},
                  {"fps", fps}, {"steps", steps}, {"seed", seed}};
  if (beside_refs && (first || last || guide)) {
    gen_cfg["keyframes_with_references"] = true;
  }
  if (!pins.empty()) {
    gen_cfg["pin_frames"] = pin_frames;
    gen_cfg["pin_steps"] = pin_steps;
  }
  gen_cfg = merged(gen_cfg, jget(vp, "generate", Json::object()));
  gen_cfg = merged(gen_cfg, accel_of(job));
  // A community DiT in place of the model's (Favor's Custom): a single
  // .safetensors (FP8 kept FP8) or a transformer folder.
  if (!job.model.dit.empty()) {
    gen_cfg["dit_dir"] = job.model.dit.string();
  }
  // pi-H3 on HyperFlow H3 Flash: the stock pruned DiT's curve and AdaLN
  // under Flash's blocks (vpipe's curve_dit).
  if (!job.model.curve_dit.empty()) {
    gen_cfg["curve_dit"] = job.model.curve_dit.string();
  }
  gen_cfg = merged(gen_cfg, declared_of(job, "generate"));
  gen_cfg = merged(gen_cfg, jget(job.params, "vpipe_generate",
                                 Json::object()));
  // One rank of a DiT split with another Mac (DESIGN §11c): the partial
  // sums through the plugin's transport -- and, with a `decode_share`,
  // its decode split alike (vae-decode's tensor_parallel).
  Json split_decode_tp;
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    gen_cfg["tensor_parallel"] =
        merged(tp, {{"transport", ex::kTpTransport}});
    if (tp.contains("decode_share")) {
      split_decode_tp = gen_cfg["tensor_parallel"];
      gen_cfg["tensor_parallel"].erase("decode_share");
    }
  }
  if (ultra && pixel_up && !jget(tuned, "ultraframe_vae", false)) {
    gen_cfg["dwd_output"] = "pixels";
  }
  // Its DiT kept BUILT for the next clip (DESIGN §4n), by this Mac's
  // rule -- a split rank's share too -- where vpipe finds room beside the
  // decode. Not a draft a 2K refine follows: the refine builds a DiT of
  // its own, which the draft's must make room for.
  if (const double keep = keep_models_s(job);
      keep > 0 && !regen && !ultra && !twice) {
    gen_cfg["keep_loaded"] = keep;
  }
  stages.push_back(stage("generate-video", "generate-video", gen_in,
                         gen_cfg));
  if (!g.preview_sink.empty()) {
    stages.push_back(sink(g.preview_sink, port("generate-video", 2),
                          /*latest_only=*/true));
  }
  // Its LATENTS kept beside it, asked for (param "keep_latents", where
  // the family can: `vpipe.keeps_latents`; DESIGN §4e): what a
  // continuation of it carries, never decoded again -- a regenerated
  // clip's its draft's, made at the size a continuation of it is drafted
  // at; its soundtrack the generated one's, unless the clip keeps a
  // song's.
  if (jget(vp, "keeps_latents", false) &&
      jget(job.params, "keep_latents", false)) {
    // (Of two passes, the second's: the clip's own.)
    const std::string made_by = twice ? "refine" : "generate-video";
    g.latent = job.output_dir / std::format("{}-latent.vpt", jid);
    stages.push_back(stage("latent-keep", "save-tensor",
                           Json::array({port(made_by, 0)}),
                           {{"path", g.latent.string()}}));
    if (!(song && jget(job.params, "reference_sound", false))) {
      g.audio_latent = job.output_dir /
                       std::format("{}-audio-latent.vpt", jid);
      stages.push_back(stage("audio-latent-keep", "save-tensor",
                             Json::array({port(made_by, 1)}),
                             {{"path", g.audio_latent.string()}}));
    }
  }

  // In context, the draft's pixels too: decoded whole, as one clip --
  // its stage preview read from that decode -- for the reference
  // encoder's vision tower.
  const auto draft_clip_of = [&]() {
    Json draft_clip;
    if (jget(regenerate_spec(job), "in_context", false)) {
      const std::string vae = vae_source(job, stages);
      stages.push_back(stage("draft-decode", "vae-decode",
                             Json::array({port("generate-video"),
                                          port(vae)}),
                             with_vae({{"unload_when_idle", "destroy"}},
                                      job)));
      stages.push_back(stage(
          "draft-clip", "temporal-stack",
          Json::array({port("draft-decode")}),
          {{"mode", "video"},
           {"group_size", 0},
           {"max_mb", static_cast<std::int64_t>(frames) * gen_w * gen_h *
                              3 / (1 << 20) + 64}}));
      draft_clip = port("draft-clip");
    }
    return draft_clip;
  };

  // One RANK of a DiT split with another Mac that does not keep the clip
  // (DESIGN §11c): its denoise alone -- the latent written, the proof it
  // ran -- nothing decoded, no sound, no file; the other rank makes the
  // clip (the soundtrack's port left unread, as a song's clip leaves it).
  // A clip past 768P: the draft and its refine, both split, the refine's
  // latent the one written (in context, the draft decoded for its
  // reference encoder, as the other rank's is).
  if (jget(job.params, "denoise_only", false)) {
    std::string last = "generate-video";
    if (regen) {
      last = regenerate_stages(job, cond, port("generate-video"), width,
                               height, frames, fps,
                               jget(job.params, "regenerate_tuning",
                                    Json::object()),
                               stages, draft_clip_of(), /*decode=*/false);
    }
    g.denoised = job.output_dir / std::format("{}-denoised.vpt", jid);
    g.video_part.clear();
    g.audio_part.clear();
    stages.push_back(stage("denoised", "save-tensor",
                           Json::array({port(last, 0)}),
                           {{"path", g.denoised.string()}}));
    // Its share of the DECODE too, where the two split it: its chunks
    // decoded and handed to the other rank, nothing emitted here.
    if (!regen && split_decode_tp.is_object()) {
      const std::string vae = vae_source(job, stages);
      Json dec = with_vae({{"dtype", "f16"}}, job);
      if (const double keep = keep_models_s(job); keep > 0) {
        dec["keep_loaded"] = keep;
      }
      dec["tensor_parallel"] = split_decode_tp;
      stages.push_back(stage("vae-decode", "vae-decode",
                             Json::array({port("generate-video"),
                                          port(vae)}),
                             std::move(dec)));
    }
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }

  // The picture: decoded in F16 and written in the project's intermediate
  // format -- ProRes (12 bits in 4444, 10 in 422) or HEVC Main10, never
  // the eight the FFmpeg path rounds to -- tagged BT.709, which is what
  // the model's sRGB-encoded BT.709 samples are taken as in video. A
  // draft is not decoded: its latent is regenerated at the size asked,
  // and that is decoded.
  std::string decoded = "vae-decode";
  // UltraFrame's refine: the draft's latent (written for no decode)
  // enlarged by its LMS upscaler, then denoised again at the size on the
  // rest of the mode's grid -- generate-video's init_latent (11), its
  // soundtrack carried from the draft (14, init_audio_latent) -- and
  // decoded by the adapter's pixel head. The same config beat, DiT and
  // conditioning (the refine's own references where they are read
  // again); its seed the next. The int8 tier, past Accurate, on the
  // upscaler and the head too, as vpipe's M5 graphs run them.
  std::string sound_from = "generate-video";
  Json tiered = Json::object();
  if (jget(tuned, "i8_gemm", false) &&
      jget<std::string>(tuned, "i8_gemm_tier", "accurate") != "accurate") {
    tiered = {{"i8_gemm", true},
              {"i8_gemm_tier", tuned["i8_gemm_tier"]}};
  }
  std::string enlarged = "latent-upscale";
  if (pixel_up) {
    enlarged = pixel_upscale_stages(job, up_way,
                                    twice ? "two_pass_upscale_tuning"
                                          : "ultraframe_upscale_tuning",
                                    port("generate-video"),
                                    gen_w, gen_h, width, height, frames,
                                    tiered, stages);
    g.frames_tap = "draft-tap";
    g.frames_out = frames;
  } else if (ultra || twice) {
    stages.push_back(stage("latent-upscale", "latent-upscale",
                           Json::array({port("generate-video")}),
                           merged({{"hf_dir",
                                    job.model.latent_upscaler.string()},
                                   {"width", width},
                                   {"height", height},
                                   {"frames", frames}},
                                  tiered)));
  }
  if (ultra) {
    Json rgen = gen_cfg;
    rgen.erase("dwd_output");
    rgen["width"] = width;
    rgen["height"] = height;
    rgen["seed"] = seed + 1;
    rgen["unload_when_idle"] = "always";
    rgen.erase("keep_loaded");
    const Json rc = refine_cond.is_null() ? cond : refine_cond;
    const Json rvid = refine_cond.is_null() ? ref_video : refine_ref_video;
    const Json raud = refine_cond.is_null() ? ref_audio : refine_ref_audio;
    Json rin = Json::array();
    for (int k = 0; k < 15; ++k) {
      rin.push_back(k == 0    ? rc
                    : k == 2  ? port("model-select")
                    : k == 3  ? sampler
                    : k == 7  ? rvid
                    : k == 8  ? raud
                    : k == 9  ? port(cfg_stage)
                    : k == 11 ? port(enlarged)
                    : k == 14 ? port("generate-video", 1)
                              : unwired());
    }
    stages.push_back(stage("refine", "generate-video", std::move(rin),
                           std::move(rgen)));
    sound_from = "refine";
    const std::string vae = vae_source(job, stages);
    stages.push_back(stage("vae-decode", "vae-decode",
                           Json::array({port("refine"), port(vae)}),
                           with_vae(merged({{"dtype", "f16"}}, tiered),
                                    job)));
  } else if (twice) {
    // THE SECOND PASS: a config of its own -- its LoRAs, where it starts
    // or its schedule -- everything else as the first's.
    Json rcfg = jget(vp, "config", Json::object());
    lay_loras(rcfg, job, 2);
    lay_dials(rcfg, job, true);
    for (const char* k : {"video_shift", "audio_shift"}) {
      if (cfg.contains(k)) {
        rcfg[k] = cfg[k];
      }
    }
    if (const auto s = run_sigmas_of(job, "two_pass_sigmas"); !s.empty()) {
      rcfg["sigmas"] = s;
    } else if (!second_grid(vp, tuned)) {
      rcfg["refine_start_sigma"] = jget(tuned, "two_pass_noise", 0.64);
    }
    if (cfg.contains("linear_branch")) {
      rcfg["linear_branch"] = cfg["linear_branch"];
    }
    // The map over the same frames: the second pass in the same chunks.
    for (const char* k : {"video_attention_map",
                          "video_attention_chunk_frames",
                          "video_attention_pins"}) {
      if (cfg.contains(k)) {
        rcfg[k] = cfg[k];
      }
    }
    rcfg = merged(rcfg, declared_of(job, "config"));
    stages.push_back(stage("refine-config", cfg_stage, Json::array(),
                           std::move(rcfg)));
    Json rgen = gen_cfg;
    rgen["width"] = width;
    rgen["height"] = height;
    rgen["steps"] = jget(tuned, "two_pass_steps", 3);
    rgen["seed"] = seed + 1;
    rgen["unload_when_idle"] = "always";
    // Its few steps are each their own: no cache over them.
    rgen.erase("motion_cache");
    Json rin = gen_in;
    while (rin.size() < 15) {
      rin.push_back(unwired());
    }
    rin[5] = anchor_full;
    rin[6] = anchor_last_full;
    rin[9] = port("refine-config");
    rin[11] = port(enlarged);
    rin[12] = rin[13] = unwired();  // a guide is the first pass's
    rin[14] = port("generate-video", 1);
    if (!pins.empty()) {
      rin[18] = pin_list_full;
    }
    stages.push_back(stage("refine", "generate-video", std::move(rin),
                           std::move(rgen)));
    sound_from = "refine";
    const std::string vae = vae_source(job, stages);
    Json dec = with_vae({{"dtype", "f16"}}, job);
    if (const double keep = keep_models_s(job); keep > 0) {
      dec["keep_loaded"] = keep;
    }
    stages.push_back(stage("vae-decode", "vae-decode",
                           Json::array({port("refine"), port(vae)}),
                           std::move(dec)));
  } else if (regen) {
    const Json draft_clip = draft_clip_of();
    decoded = regenerate_stages(job, cond, port("generate-video"), width,
                                height, frames, fps,
                                jget(job.params, "regenerate_tuning",
                                     Json::object()),
                                stages, draft_clip);
    if (jget(job.params, "preview", true) &&
        jget(job.params, "draft_preview", true)) {
      g.draft_sink = draft_preview_stages(job, port("generate-video"),
                                          gen_w, gen_h, frames, stages);
    }
  } else {
    const std::string vae = vae_source(job, stages);
    // The video decoder kept built for the next clip, by the Mac's rule
    // (DESIGN §4n), as its DiT is.
    Json dec = with_vae({{"dtype", "f16"}}, job);
    if (const double keep = keep_models_s(job); keep > 0) {
      dec["keep_loaded"] = keep;
    }
    if (split_decode_tp.is_object()) {
      dec["tensor_parallel"] = split_decode_tp;
    }
    stages.push_back(stage("vae-decode", "vae-decode",
                           Json::array({port("generate-video"), port(vae)}),
                           std::move(dec)));
  }
  // A continuation's SEAM: its frames matched to the tail the model was
  // given -- the step in tone (the shadows most) and in framing it came
  // back with, measured on the frames either side and taken out of every
  // frame (vpipe's content-aware-continuation, catalog
  // `references.seam`). What does not look like one shot it leaves as
  // it is, and says so.
  std::string picture = decoded;
  if (const Json seam = jget(rv, "seam", Json());
      !seam_ref.empty() && seam.is_object()) {
    stages.push_back(stage("seam", "content-aware-continuation",
                           Json::array({port(decoded),
                                        port(seam_ref)}),
                           seam));
    picture = "seam";
  }
  Json save = {{"path", g.video_part.string()},
               {"codec", kept.codec},
               {"alpha", "drop"},
               {"fps", out_fps},
               {"color_primaries", 1},
               {"color_transfer", 1},
               {"color_matrix", 1}};
  if (!media::is_prores(kept.codec)) {
    save["quality"] = jget(vp, "quality", 0.8);
  }
  stages.push_back(stage("save-video", "avf-save-video",
                         Json::array({port(picture)}), save));
  if (keep_song) {
    // The soundtrack is the song as it is, over the clip's length -- not
    // a generated one, so none is decoded.
    g.audio_part = song->path;
    g.audio_is_source = true;
    g.audio_start = song->start_s;
    g.audio_duration = static_cast<double>(frames) / fps;
  } else if (guide && guide->sound_only) {
    // Made to a sound: the sound itself is its soundtrack (the model's
    // own is that sound again, through its VAE).
    g.audio_part = guide->clip;
    g.audio_is_source = true;
    g.audio_start = guide->start_s;
    g.audio_duration = static_cast<double>(frames) / fps;
  } else {
    // The soundtrack (32 kHz stereo for H3), as a 16-bit WAV.
    stages.push_back(stage("audio-vae-decode", "audio-vae-decode",
                           Json::array({port(sound_from, 1),
                                        port("model-select")}),
                           with_vae(Json::object(), job)));
    stages.push_back(stage("save-audio", "save-audio",
                           Json::array({port("audio-vae-decode")}),
                           {{"output_path", g.audio_part.string()},
                            {"format", "wav"}}));
  }

  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// vpipe's docs/pipelines/vidu-s3-avatar / vidu-s3-editing, written
// Apple-native:
//
//   vidu-s3-generate -0-> avf-save-video (the intermediate, 24 fps)
//                    -1-> save-audio (Avatar: its soundtrack, WAV)
//                    -2-> preview-sink (taew2_2's, its TAE here)
//
// The task's folder is the model's (GensPI/Vidu-S3/avatar-pro, its
// refiner and LightVAE beside it); the text encoder, Wan2.2's VAE and
// wav2vec2 the supplements the controller found (ModelRef::parts).
Result<BuiltGraph>
build_vidu(const JobSpec& job, const ViduMedia& media)
{
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  const auto task = jget<std::string>(vp, "task", "");
  if (task != "avatar" && task != "editing") {
    return make_error(Code::Unsupported, std::format(
        "{} has no Vidu S3 task", job.model.id));
  }
  const bool avatar = task == "avatar";
  const std::string prompt = jget<std::string>(job.params, "prompt", "");
  if (prompt.empty()) {
    return make_error(Code::InvalidArgument, "prompt is empty");
  }
  if (avatar && (media.image.empty() || media.audio.empty())) {
    return make_error(Code::InvalidArgument,
                      "a Vidu S3 avatar needs a picture and a sound");
  }
  if (!avatar && media.video.empty()) {
    return make_error(Code::InvalidArgument,
                      "a Vidu S3 edit needs a clip");
  }
  const auto part = [&](const char* key) {
    const auto it = job.model.parts.find(key);
    return it == job.model.parts.end() ? std::string()
                                       : it->second.string();
  };
  Json cfg = {{"hf_dir", job.model.dir.string()},
              {"prompt", prompt},
              {"resolution",
               jget<std::string>(job.params, "resolution", "512")},
              {"seed", jget<std::int64_t>(job.params, "seed", 42)}};
  if (const auto te = part("text_encoder"); !te.empty()) {
    cfg["text_encoder_dir"] = te;
  }
  if (const auto vae = part("video_vae"); !vae.empty()) {
    cfg["video_vae"] = vae;
  }
  if (const auto w = part("wav2vec"); avatar && !w.empty()) {
    cfg["wav2vec_dir"] = w;
  }
  Json pictures = Json::array();
  for (const auto& p : media.pictures) {
    pictures.push_back(p.string());
  }
  if (avatar) {
    cfg["image"] = media.image.string();
    cfg["audio"] = media.audio.string();
    cfg["duration"] = media.duration;
    // Its pictures brought in from the first frame (up to three: the
    // release's reference timeline, one entry).
    if (!pictures.empty()) {
      cfg["reference_timeline"] =
          Json::array({{{"start", 0.0}, {"images", pictures}}});
    }
  } else {
    cfg["video"] = media.video.string();
    if (media.duration > 0) {
      cfg["duration"] = media.duration;
    }
    if (!pictures.empty()) {
      cfg["reference_images"] = pictures;
    }
  }
  // Favor's tiers as the stage spells them: Sage (and its int8 P·V) on
  // the backbone's and the refiner's attention, Sol-Attn on the
  // backbone's, T5Gemma's int8 tier -- each only on.
  const Json t = jget(job.params, "tuning", Json::object());
  const Json acc = accel_of(job);
  for (const char* k : {"sage_attn", "sage_pv8", "i8_gemm", "i8_gemm_tier",
                        "sol_tau_steps", "sol_threshold"}) {
    if (acc.contains(k)) {
      cfg[k] = acc[k];
    }
  }
  if (jget(t, "sol_attn", false)) {
    cfg["sol_attn"] = true;
    if (t.contains("sol_tau") && t["sol_tau"].is_number()) {
      cfg["sol_tau"] = t["sol_tau"].get<double>();
    } else if (acc.contains("sol_tau")) {
      cfg["sol_tau"] = acc["sol_tau"];
    }
  }
  // Its own (catalog `options`): the refine's Sol-Attn, the mark.
  const Json own = declared_of(job, "generate");
  if (jget(own, "refine_sol_attn", false)) {
    cfg["refine_sol_attn"] = true;
    if (own.contains("refine_sol_tau")) {
      cfg["refine_sol_tau"] = own["refine_sol_tau"];
    }
  }
  if (own.contains("watermark") && !jget(own, "watermark", true)) {
    cfg["watermark"] = false;
  }
  // One RANK of a clip split with another Mac (DESIGN §11c): its share
  // of the backbone's and the refiner's heads, the partials through the
  // plugin's transport. Every rank makes the whole clip; the other Mac's
  // is written and let go (`denoise_only`).
  const bool rank_only = jget(job.params, "denoise_only", false);
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    Json t = merged(tp, {{"transport", ex::kTpTransport}});
    t.erase("ffn");
    t.erase("decode_share");
    cfg["tensor_parallel"] = std::move(t);
  }
  // Its live preview: the backbone's clip so far, decoded by taew2_2 (the
  // backbone's latent is Wan2.2's, whitened) -- off by Custom's Live
  // Preview. Each render decodes the WHOLE clip so far, so they are
  // paced: none sooner than the one before takes to play, 20 a clip at
  // most, the last always (vidu-s3-generate's `preview_pace`,
  // `preview_limit`; a vpipe without them renders every step).
  const bool previews = !rank_only && !job.model.preview.empty() &&
                        jget(job.params, "preview", true);
  if (previews) {
    cfg["preview_vae"] = job.model.preview.string();
    cfg["preview_every"] = jget(job.params, "preview_every", 1);
    cfg["preview_limit"] = jget(job.params, "preview_limit", 20);
    cfg["preview_pace"] =
        jget<std::string>(job.params, "preview_pace", "playback");
    cfg["preview_max_edge"] = jget(job.params, "preview_max_edge", 512);
  }

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                              kept.ext);
  g.audio_part = job.output_dir / std::format("{}-sound.wav", jid);
  g.sound = kept.sound;
  g.width = jget(job.params, "width", 0);
  g.height = jget(job.params, "height", 0);

  Json stages = Json::array();
  stages.push_back(stage("generate", "vidu-s3-generate", Json::array(),
                         std::move(cfg)));
  // The other rank: its clip written as the proof it ran, then let go --
  // nothing joined or handed over (the clip is this request's sender's).
  if (rank_only) {
    g.denoised = job.output_dir / std::format("{}-rank.mp4", jid);
    g.video_part.clear();
    g.audio_part.clear();
    g.output.clear();
    stages.push_back(stage("save-video", "avf-save-video",
                           Json::array({port("generate")}),
                           {{"path", g.denoised.string()},
                            {"codec", "hevc"},
                            {"alpha", "drop"},
                            {"fps", 24.0},
                            {"quality", 0.5}}));
    if (avatar) {
      stages.push_back(stage(
          "save-audio", "save-audio", Json::array({port("generate", 1)}),
          {{"output_path",
            (job.output_dir / std::format("{}-rank.wav", jid)).string()},
           {"format", "wav"}}));
    }
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  Json save = {{"path", g.video_part.string()},
               {"codec", kept.codec},
               {"alpha", "drop"},
               {"fps", 24.0},
               {"color_primaries", 1},
               {"color_transfer", 1},
               {"color_matrix", 1}};
  if (!media::is_prores(kept.codec)) {
    save["quality"] = jget(vp, "quality", 0.8);
  }
  stages.push_back(stage("save-video", "avf-save-video",
                         Json::array({port("generate")}), save));
  if (previews) {
    g.preview_sink = "preview-sink";
    stages.push_back(sink(g.preview_sink, port("generate", 2),
                          /*latest_only=*/true));
  }
  if (avatar) {
    stages.push_back(stage("save-audio", "save-audio",
                           Json::array({port("generate", 1)}),
                           {{"output_path", g.audio_part.string()},
                            {"format", "wav"}}));
  } else if (media.video_sound) {
    // The clip's own sound over the part edited.
    g.audio_part = media.video;
    g.audio_is_source = true;
    g.audio_start = 0;
    g.audio_duration = media.duration;
  } else {
    g.audio_part.clear();
  }
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// vpipe's YuE2 graphs, with the song written as a WAV and its score read
// back in memory -- and MiniMax-Music3's (minimax-music3-text-to-music),
// the same shape: its description the style, its lyrics the beat, its
// vocoder the model's own folder (catalog `decoder`: itself), no score
// planned, so the score sink hears nothing:
//
//   [text-prompt (the lyrics)] -0-> generate-audio
//   generate-audio -0-> audio-vae-decode (the decoder) -> save-audio (WAV)
//                  -1-> score-sink
//
// ACE Music's (ace-music-text-to-music) adds its family's model-config
// stage on port 1 (catalog song.config_stage), only when it has
// something to say: the language model's precision and the lyrics'
// language -- Custom's, else the controller's guess from their script.
//
//   [ace-music-model-config] -1-> generate-audio
Result<BuiltGraph>
build_audio(const JobSpec& job)
{
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  if (!vp.is_object() || vp.empty()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no vpipe recipe for {}", job.model.id, job.op));
  }
  if (job.model.vae.empty()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no decoder", job.model.id));
  }
  const std::string style = jget<std::string>(job.params, "style", "");
  const std::string lyrics = jget<std::string>(job.params, "lyrics", "");
  if (style.empty() && lyrics.empty()) {
    return make_error(Code::InvalidArgument,
                      "a song needs a style or lyrics");
  }
  const Json defaults = jget(vp, "defaults", Json::object());
  // A model that plans no score (MiniMax-Music3: catalog song.score
  // false) is given no plan; YuE2's is its `cot`.
  const Json sb = jget(vp, "song", Json::object());
  const bool plans = jget(sb, "score", true);
  if (jget(sb, "lyrics_required", false) && lyrics.empty()) {
    return make_error(Code::InvalidArgument, std::format(
        "{} needs lyrics", job.model.id));
  }
  const std::string cot = jget<std::string>(
      job.params, "cot", jget<std::string>(defaults, "cot", "full"));
  if (plans && cot != "full" && cot != "melody" && cot != "off") {
    return make_error(Code::InvalidArgument, std::format(
        "'{}' is not a score plan (full, melody or off)", cot));
  }
  const std::string abc = jget<std::string>(job.params, "abc", "");
  if (!abc.empty() && (!plans || cot == "off")) {
    return make_error(Code::InvalidArgument,
                      "a score to follow needs a plan (full or melody)");
  }

  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.wav", jid);
  g.score_sink = "score-sink";

  Json stages = Json::array();
  Json gen_in = Json::array();
  if (!lyrics.empty()) {
    // One beat, the lyrics: the songs-from-lyrics shape (a plain string
    // beat IS the lyrics; the style stays the config's).
    stages.push_back(stage("lyrics", "text-prompt", Json::array(),
                           {{"text", lyrics}}));
    gen_in.push_back(port("lyrics"));
  }
  Json gen_cfg = {{"hf_dir", job.model.dir.string()},
                  {"style", style},
                  {"seed", jget<std::int64_t>(job.params, "seed", 0)},
                  {"ode_steps", jget(job.params, "steps",
                                     jget(defaults, "steps", 32))}};
  if (plans) {
    gen_cfg["cot"] = cot;
  }
  if (!abc.empty()) {
    gen_cfg["abc"] = abc;
  }
  if (const double s = jget(job.params, "max_seconds", 0.0); s > 0) {
    gen_cfg["max_seconds"] = s;
  }
  // Favor's tiers, those the stage has (the catalog's `accel`): the
  // flow matching's, under the image and video stages' own names.
  {
    const Json all = accel_of(job);
    const Json takes = jget(vp, "accel", Json::array());
    for (auto it = all.begin(); it != all.end(); ++it) {
      const std::string k =
          it.key() == "sol_tau" || it.key() == "sol_threshold"
              ? "sol_attn"
              : it.key();
      if (std::ranges::find(takes, Json(k)) != takes.end()) {
        gen_cfg[it.key()] = it.value();
      }
    }
  }
  gen_cfg = merged(gen_cfg, declared_of(job, "generate"));
  gen_cfg = merged(gen_cfg, jget(job.params, "vpipe_generate",
                                 Json::object()));
  // The family's model-config stage (ACE Music's): Custom's options of
  // stage "config", in vpipe's words; "auto" is the release's own.
  if (const auto cs = jget<std::string>(sb, "config_stage", "");
      !cs.empty()) {
    Json mc = Json::object();
    const Json d = declared_of(job, "config");
    for (auto it = d.begin(); it != d.end(); ++it) {
      if (it->is_string() && it->get<std::string>() == "auto") {
        continue;
      }
      if (it.key() == "lm_weights") {
        const std::string w = it->is_string() ? it->get<std::string>() : "";
        const char* lm = w == "bits4"  ? "lm-mlx-4bit"
                         : w == "bits8" ? "lm-mlx-8bit"
                         : w == "bf16"  ? "lm"
                                        : nullptr;
        if (lm != nullptr) {
          mc["lm"] = lm;
        }
        continue;
      }
      mc[it.key()] = it.value();
    }
    if (!mc.contains("language")) {
      if (const auto l = jget<std::string>(job.params, "lyrics_language",
                                           "");
          !l.empty()) {
        mc["language"] = l;
      }
    }
    if (!mc.empty()) {
      stages.push_back(stage("model-config", cs, Json::array(),
                             std::move(mc)));
      if (gen_in.empty()) {
        gen_in.push_back(unwired());
      }
      gen_in.push_back(port("model-config"));
    }
  }
  stages.push_back(stage("generate-audio", "generate-audio",
                         std::move(gen_in), std::move(gen_cfg)));
  // The decoder over the same latents: the model's own, or another
  // (YuE2's legacy one) in its place.
  stages.push_back(stage("audio-vae-decode", "audio-vae-decode",
                         Json::array({port("generate-audio")}),
                         {{"hf_dir", job.model.vae.string()}}));
  // 16 bits at the decoder's rate: what it made, kept whole.
  stages.push_back(stage("save-audio", "save-audio",
                         Json::array({port("audio-vae-decode")}),
                         {{"output_path", g.output.string()},
                          {"format", "wav"}}));
  stages.push_back(sink(g.score_sink, port("generate-audio", 1),
                        /*latest_only=*/false));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// SPEECH (MOSS-TTS, vpipe's moss-tts-v1.5-speak graph): the words in as
// one beat, spoken in one utterance and written as a WAV:
//
//   text-prompt (the words) -0-> text-to-speech -0-> save-audio (WAV)
//   [voice-read -> voice-pcm -> voice (one beat)] -1-> text-to-speech
//   sampler (the seed, MOSS's own sampling) -2-> text-to-speech
//
// The voice is read from its file by vpipe's own stages -- files in --
// mono at the codec's rate, stacked into ONE beat (the stage keeps the
// latest reference beat: a voice in chunks would clone its last one),
// and the stage waits for it before it speaks (wait_for_reference).
// One-shot (stream_chunk_frames 0): one PCM beat, so one file.
namespace {

// DRAMA 3 (vpipe's drama3-scene graph): the script in as one beat --
// read as written, its speaker tags and directions the model's own -- its
// voices from their files with the words said in them, one a speaker in
// order (a transcript's leading tag names its speaker; speaker 0 needs
// none), spoken in parts as Fish Audio's own server cuts a long text, a
// part's history the first and the latest, written as one WAV:
//
//   text-prompt (the script) -0-> text-to-speech -0-> save-audio (WAV)
//   sampler (the seed; the makers' own sampling) -2-> text-to-speech
//
// The model decides each part's length; max_frames caps a part (600:
// 28 s, the server's), so a take that never ends costs at most that.
Result<BuiltGraph>
build_drama3(const JobSpec& job, const Json& sp,
             const std::vector<fs::path>& voices)
{
  const std::string text = jget<std::string>(job.params, "text", "");
  if (text.empty()) {
    return make_error(Code::InvalidArgument, "speech needs its words");
  }
  const Json vs = jget(job.params, "voices", Json::array());
  if (voices.size() != (vs.is_array() ? vs.size() : 0)) {
    return make_error(Code::InvalidArgument,
                      "each voice needs its file and its words");
  }
  const double rate = jget(sp, "sample_rate", 44100.0);
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.wav", jid);

  Json refs = Json::array();
  double longest = jget(sp, "voice_seconds", 12.0);
  for (std::size_t i = 0; i < voices.size(); ++i) {
    const std::string words = jget<std::string>(vs[i], "text", "");
    if (words.empty()) {
      return make_error(Code::InvalidArgument,
                        "a voice to clone needs the words said in it");
    }
    refs.push_back({{"audio", voices[i].string()},
                    {"text", i == 0 ? words
                                    : std::format("<|speaker:{}|> {}", i,
                                                  words)}});
    longest = std::max(longest, jget(vs[i], "seconds", 0.0));
  }
  Json stages = Json::array();
  stages.push_back(stage("text", "text-prompt", Json::array(),
                         {{"text", text}}));
  // The makers' own sampling (their server's request defaults), seeded.
  stages.push_back(stage("sampler", "sampler-select", Json::array(),
                         {{"temperature", 1.0},
                          {"top_p", 0.9},
                          {"top_k", 30},
                          {"seed", jget<std::int64_t>(job.params, "seed",
                                                      0)}}));
  Json cfg = {{"hf_dir", job.model.dir.string()},
              {"chunk_text", true},
              {"context", "text"},
              {"max_frames", jget(sp, "max_frames", 600)},
              // A voice is cut here to the words said in it; the stage
              // keeps it whole.
              {"voice_ref_seconds", std::ceil(longest + 0.5)},
              {"stream_chunk_frames", 0},
              {"interrupt_on_new_text", false}};
  if (!refs.empty()) {
    cfg["references"] = std::move(refs);
  }
  cfg = merged(cfg, declared_of(job, "speak"));
  stages.push_back(stage("speak", "text-to-speech",
                         Json::array({port("text"), nullptr,
                                      port("sampler")}),
                         std::move(cfg)));
  stages.push_back(stage("save-audio", "save-audio",
                         Json::array({port("speak")}),
                         {{"output_path", g.output.string()},
                          {"format", "wav"},
                          {"sample_rate", static_cast<int>(rate)}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

}

Result<BuiltGraph>
build_speech(const JobSpec& job, const std::vector<fs::path>& voices)
{
  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  const Json sp = jget(vp, "speech", Json());
  if (!sp.is_object()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no vpipe recipe for {}", job.model.id, job.op));
  }
  if (jget<std::string>(sp, "format", "") == "drama3") {
    return build_drama3(job, sp, voices);
  }
  if (job.model.vae.empty()) {
    return make_error(Code::Unsupported, std::format(
        "{} has no audio codec", job.model.id));
  }
  const std::string text = jget<std::string>(job.params, "text", "");
  if (text.empty()) {
    return make_error(Code::InvalidArgument, "speech needs its words");
  }
  const double rate = jget(sp, "sample_rate", 24000.0);
  const double tps = jget(sp, "tokens_per_second", 12.5);

  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.wav", jid);

  Json stages = Json::array();
  stages.push_back(stage("text", "text-prompt", Json::array(),
                         {{"text", text}}));
  Json tts_in = Json::array({port("text")});
  const JobInput* voice = nullptr;
  for (const auto& in : job.inputs) {
    if (in.role == "voice") {
      voice = &in;
    }
  }
  if (voice) {
    // Read where its span starts, no further than the stage keeps.
    const double keep = jget(sp, "voice_seconds", 12.0);
    const double start = jget(job.params, "voice_start", 0.0);
    double secs = jget(job.params, "voice_seconds", 0.0);
    secs = secs > 0 ? std::min(secs, keep) : keep;
    Json read = {{"input_url", voice->path.string()},
                 {"duration_s", secs}};
    if (start > 0) {
      read["start_s"] = start;
    }
    stages.push_back(stage("voice-read", "load-audio", Json::array(),
                           std::move(read)));
    stages.push_back(stage("voice-pcm", "audio-to-pcm",
                           Json::array({port("voice-read")}),
                           {{"output_sample_rate", static_cast<int>(rate)},
                            {"channels", 1},
                            {"chunk_duration_s", secs},
                            {"max_chunk_duration_s", secs + 1.0}}));
    stages.push_back(stage("voice", "temporal-stack",
                           Json::array({port("voice-pcm")}),
                           {{"mode", "audio"}, {"group_size", 0}}));
    tts_in.push_back(port("voice"));
  } else {
    tts_in.push_back(nullptr);  // the reference slot, unwired
  }
  // MOSS's own audio sampling (greedy would loop in silence), seeded.
  stages.push_back(stage("sampler", "sampler-select", Json::array(),
                         {{"temperature", 1.7},
                          {"top_p", 0.8},
                          {"top_k", 25},
                          {"seed", jget<std::int64_t>(job.params, "seed",
                                                      0)}}));
  tts_in.push_back(port("sampler"));
  // Long enough for the duration asked for, else the catalog's longest.
  const int tokens = std::max(0, jget(job.params, "duration_tokens", 0));
  const double most = jget(sp, "max_seconds", 300.0);
  const int budget = std::max(
      jget(job.params, "max_new_tokens", 0),
      tokens > 0 ? tokens * 3 / 2 + 64
                 : static_cast<int>(std::ceil(most * tps)));
  // How the LM is held: Favor's 8-bit weights (Fast, Med) or its bf16
  // (Fine); an 8-bit pack loads as it sits either way.
  const Json tuning = jget(job.params, "tuning", Json::object());
  std::string lm_quant = jget<std::string>(
      job.params, "lm_quant", jget<std::string>(sp, "lm_quant", "w8"));
  if (tuning.is_object() && tuning.contains("w8_weights")) {
    lm_quant = jget(tuning, "w8_weights", true) ? "w8" : "bf16";
  }
  Json cfg = {{"hf_dir", job.model.dir.string()},
              {"codec_dir", job.model.vae.string()},
              {"max_new_tokens", budget},
              {"duration_tokens", tokens},
              {"stream_chunk_frames", 0},
              {"interrupt_on_new_text", false},
              {"wait_for_reference", voice != nullptr},
              {"lm_quant", lm_quant}};
  for (const char* k : {"instruction", "quality", "sound_event",
                        "ambient_sound", "language"}) {
    const std::string v = jget<std::string>(job.params, k, "");
    if (!v.empty()) {
      cfg[k] = v;
    }
  }
  // Favor's tiers the stage has (the catalog's `accel`).
  {
    const Json all = accel_of(job);
    const Json takes = jget(vp, "accel", Json::array());
    for (auto it = all.begin(); it != all.end(); ++it) {
      if (std::ranges::find(takes, Json(it.key())) != takes.end()) {
        cfg[it.key()] = it.value();
      }
    }
  }
  cfg = merged(cfg, declared_of(job, "speak"));
  stages.push_back(stage("speak", "text-to-speech", std::move(tts_in),
                         std::move(cfg)));
  stages.push_back(stage("save-audio", "save-audio",
                         Json::array({port("speak")}),
                         {{"output_path", g.output.string()},
                          {"format", "wav"},
                          {"sample_rate", static_cast<int>(rate)}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// vpipe's model-quantize (prepare-moss-tts-v1.5's last stage): the source
// folder in, an affine-quantized pack out, where the job says -- a path,
// so vpipe neither infers nor registers it. Its scales written in BF16,
// the dtype every model here runs in, and the codes fit to them (vpipe
// 9f74a0c2's `run_dtype`): an F16 pair fit to the f32 scale, rounded to
// bf16 at load, left the codes up to half a step off the scale the
// dequant uses -- MOSS-Image's w8 pack twice as far from its reference.
Result<BuiltGraph>
build_quantize_model(const JobSpec& job)
{
  const std::string out = jget<std::string>(job.params, "output", "");
  if (job.model.dir.empty() || out.empty()) {
    return make_error(Code::InvalidArgument,
                      "a quantize needs its source and its output");
  }
  BuiltGraph g;
  Json stages = Json::array();
  const Json base = {
      {"bits", jget(job.params, "bits", 8)},
      {"group_size", jget(job.params, "group_size", 64)},
      {"run_dtype", jget<std::string>(job.params, "run_dtype", "bf16")},
      {"skip_existing", false}};
  const Json parts = jget(job.params, "parts", Json::array());
  if (!parts.is_array() || parts.empty()) {
    Json cfg = base;
    cfg["src_model"] = job.model.dir.string();
    cfg["output_name"] = out;
    stages.push_back(stage("quantize", "model-quantize", Json::array(),
                           std::move(cfg)));
  }
  std::string src = job.model.dir.string();
  for (std::size_t i = 0; parts.is_array() && i < parts.size(); ++i) {
    const std::string target = jget<std::string>(parts[i], "target", "");
    if (target.empty()) {
      return make_error(Code::InvalidArgument,
                        "a compressed part names no target");
    }
    const std::string to = i + 1 == parts.size()
        ? out : std::format("{}.pass{}", out, i + 1);
    // The part's own keys (AWQ, the modulation) under the job's: the
    // source, the output and the width.
    Json cfg = jget(parts[i], "options", Json::object());
    if (!cfg.is_object()) {
      cfg = Json::object();
    }
    cfg.update(base);
    cfg["src_model"] = src;
    cfg["output_name"] = to;
    cfg["target"] = target;
    const std::string id = std::format("quantize-{}", i + 1);
    stages.push_back(stage(id, "model-quantize",
                           i == 0 ? Json::array()
                                  : Json::array({port(std::format(
                                        "quantize-{}", i))}),
                           std::move(cfg)));
    src = to;
  }
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

namespace {

// text-chat as the helper runs: loaded, kept and decoding as Settings
// say, its K/V pages alike for every use (one model warm for all).
// A reply's budget, and room for the reasoning a model writes before it
// whatever is asked (catalog engine.vpipe.reasoning_tokens: Inkling 2's,
// whose least effort still reasons): a reply cut in its reasoning has no
// answer to read.
int
reply_budget(const JobSpec& job, int asked)
{
  return asked + std::max(0, jget(job.params, "reasoning_tokens", 0));
}

}  // namespace

std::string
chat_finish(const JobSpec& job, const Json& turn)
{
  if (const auto f = jget<std::string>(turn, "finish", ""); !f.empty()) {
    return f;
  }
  // The budget build_chat gave it (its default the graph's).
  const int budget =
      reply_budget(job, jget(job.params, "max_new_tokens", 2048));
  const auto decoded = jget<std::int64_t>(turn, "decoded", 0);
  return budget > 0 && decoded + 1 >= budget ? "length" : "stop";
}

namespace {

Json
helper_chat_config(const JobSpec& job)
{
  Json chat_cfg = {
    {"hf_dir", job.model.dir.string()},
    {"disable_thinking", jget(job.params, "disable_thinking", true)},
    {"max_new_tokens",
     reply_budget(job, jget(job.params, "max_new_tokens", 1024))},
    // Its MTP head drafting ahead, verified token for token -- greedy or
    // sampled, penalties too (DESIGN §15 0k): the same reply, decoded
    // faster. Where the model has no head, vpipe decodes as ever.
    {"mtp", jget(job.params, "mtp", true)},
    // Kept loaded after the graph (vpipe's warm hold, DESIGN §15 0l): the
    // next request is handed the model -- no 16 GB read, no residency
    // warmup -- until a generation needs other weights or the time runs
    // out.
    {"keep_loaded", jget(job.params, "keep_loaded", 0.0)},
    // Its buffers wired as they load (vpipe's wire_weights, §15 0m): the
    // compressor never takes the weights mid-read -- a 27B's first
    // forward took 24-32 s bringing them back on a box short of free
    // memory, 1.8 s wired.
    {"wire_weights", true},
    // The stream port a piece at a time (vpipe's default is ~20-word
    // chunks for text-to-speech): the reply is watched as it is written.
    {"stream_words", 0},
    // Its K/V pages as every use of the helper has them: one model warm
    // for all.
    {"page_tokens", kHelperPageTokens},
    {"max_pages", helper_max_pages(job)},
  };
  // A long prefill's GEMMs in int8 (vpipe's i8_prefill), where the model
  // asks: Flash-Next's 7k-token prompt 2,900 -> 3,000 tok/s on an M5 Ultra.
  if (jget(job.params, "i8_prefill", false)) {
    chat_cfg["i8_prefill"] = true;
  }
  // The most it may hold (the agent's Memory: vpipe's memory_limit_mb,
  // DESIGN §15 0zzd) -- a Mixture of Experts' cache sized within it.
  if (const auto mb = jget<std::int64_t>(job.params, "memory_limit_mb", 0);
      mb > 0) {
    chat_cfg["memory_limit_mb"] = mb;
  }
  // Its experts' cache as asked (the Agent's Expert Cache: vpipe's
  // expert_cache_mb), at most that within the Memory and the Mac.
  if (const auto mb = jget<std::int64_t>(job.params, "expert_cache_mb", 0);
      mb > 0) {
    chat_cfg["expert_cache_mb"] = mb;
  }
  // Each picture held to that many tokens (vpipe's max_picture_tokens,
  // DESIGN §15 0zzzzy): the tower's encode booked at it, not at the
  // checkpoint's largest picture -- the room the expert cache gets.
  if (const auto t = jget<std::int64_t>(job.params, "max_picture_tokens", 0);
      t > 0) {
    chat_cfg["max_picture_tokens"] = t;
  }
  // Its n-gram table held in memory (the Agent's N-gram Table: vpipe's
  // ngram_resident, vpipe 29ef2378) -- taken where it fits, else read by
  // row from disk as before.
  if (jget(job.params, "ngram_resident", false)) {
    chat_cfg["ngram_resident"] = true;
  }
  // Far memory for its expert cache (vpipe's far_memory, DESIGN §11e):
  // another Mac's, through the plugin's valtz-far.
  // Only to a libvpipe with far-memory/1: an older one's text-chat
  // refuses a key it does not know.
  if (const Json fm = jget(job.params, "far_memory", Json());
      fm.is_object() && vpipe::genai::far_memory_available()) {
    chat_cfg["far_memory"] = fm;
  }
  // The dtype it computes in where the model wants one (Ternary-Bonsai's
  // f16, its scales' own); else vpipe's bf16.
  if (const auto d = jget<std::string>(job.params, "compute_dtype", "");
      !d.empty()) {
    chat_cfg["compute_dtype"] = d;
  }
  // A drafter shipped apart from the model (its conversion dropped the
  // head): vpipe's text-chat loads it beside the model.
  if (auto mm = jget<std::string>(job.params, "mtp_model", "");
      !mm.empty()) {
    chat_cfg["mtp_model"] = mm;
  }
  // A DFlash 2 block drafter, chosen in Settings: it takes over from MTP
  // (vpipe's draft_model), held at draft_bits; its round length adapts.
  if (auto dm = jget<std::string>(job.params, "draft_model", "");
      !dm.empty()) {
    chat_cfg["draft_model"] = dm;
    chat_cfg["draft_bits"] = jget(job.params, "draft_bits", 8);
  }
  // A vision tower the checkpoint does not carry (a DeepSeek-V4.1 GGUF's:
  // the release's, catalog `eyes`; vpipe's vision_model).
  if (auto vm = jget<std::string>(job.params, "vision_model", "");
      !vm.empty()) {
    chat_cfg["vision_model"] = vm;
  }
  return chat_cfg;
}

// The helper's own sampler (catalog engine.vpipe.sampling) on text-chat's
// sampler port, its stage pushed onto `stages`; false when it has none
// (greedy).
bool
helper_sampler(const JobSpec& job, Json& stages)
{
  const Json smp = jget(job.params, "sampling", Json::object());
  if (!smp.is_object() || smp.empty()) {
    return false;
  }
  Json cfg = Json::object();
  for (const char* k : {"temperature", "top_k", "top_p", "min_p",
                        "repetition_penalty", "presence_penalty"}) {
    if (smp.contains(k) && smp[k].is_number()) {
      cfg[k] = smp[k];
    }
  }
  cfg["seed"] = jget<std::uint64_t>(smp, "seed", 0);
  stages.push_back(stage("sampler", "sampler-select", Json::array(), cfg));
  return true;
}

}  // namespace

// An agent's turn (kOpAgentTurn): the whole conversation as text-chat's
// conversation beat -- a FlexData object, through text-prompt's `value`
// -- its pictures in the last user message as media markers.
Result<BuiltGraph>
build_agent_turn(const JobSpec& job)
{
  Json conv = jget(job.params, "conversation", Json::object());
  if (!conv.is_object() || !conv.contains("messages") ||
      !conv["messages"].is_array() || conv["messages"].empty()) {
    return make_error(Code::InvalidArgument, "the conversation is empty");
  }
  // Each message's own pictures (its "images": indexes among the job's
  // image inputs) ahead of its words -- the same text every turn, which
  // is how vpipe knows the context it kept holds that message.
  std::vector<const JobInput*> images;
  for (const auto& in : job.inputs) {
    if (in.role == "image") {
      images.push_back(&in);
    }
  }
  for (Json& m : conv["messages"]) {
    std::string pictures;
    for (const auto& i : jget(m, "images", Json::array())) {
      const auto k = i.is_number_integer() ? i.get<std::size_t>()
                                           : images.size();
      if (k < images.size()) {
        pictures += std::format("<|__vpipe_fs_im_start__|>{}"
                                "<|__vpipe_fs_im_end__|>",
                                images[k]->path.string());
      }
    }
    m.erase("images");
    if (!pictures.empty()) {
      m["content"] = pictures + "\n" + jget<std::string>(m, "content", "");
    }
  }
  BuiltGraph g;
  g.text_sink = "text-sink";
  g.result_sink = "result-sink";
  Json chat_cfg = helper_chat_config(job);
  chat_cfg["max_new_tokens"] = reply_budget(
      job, jget(conv, "max_new_tokens",
                jget(job.params, "max_new_tokens", 2048)));
  // Its live speed beside its words (vpipe's stream_speed: the last
  // prefill piece's, the decode's over its last 128 tokens) -- the chat's
  // meter. A vpipe without it reads no key: no meter.
  chat_cfg["stream_speed"] = true;
  // The inference provider's stream (DESIGN §9e): the words alone, its
  // reasoning and tool calls folded out of it (the reply whole carries
  // them), as the APIs stream a reply.
  if (jget(job.params, "stream_answer_only", false)) {
    chat_cfg["stream_answer_only"] = true;
  }
  // How hard it thinks, where thinking is asked for (a harness's
  // reasoning_effort).
  if (const auto e = jget<std::string>(job.params, "reasoning_effort", "");
      !e.empty() && !jget(job.params, "disable_thinking", true)) {
    chat_cfg["reasoning_effort"] = e;
  }
  Json stages = Json::array();
  stages.push_back(stage("turn", "text-prompt", Json::array(),
                         {{"value", conv}}));
  Json chat_in = Json::array({port("turn")});
  if (helper_sampler(job, stages)) {
    chat_in.push_back(port("sampler"));
  }
  stages.push_back(stage("text-chat", "text-chat", chat_in, chat_cfg));
  stages.push_back(sink(g.result_sink, port("text-chat", 0), false));
  stages.push_back(sink(g.text_sink, port("text-chat", 1), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_chat(const JobSpec& job)
{
  std::string text = jget<std::string>(job.params, "text", "");
  if (text.empty()) {
    return make_error(Code::InvalidArgument, "chat text is empty");
  }
  // Pictures to look at go ahead of the words, in order, as vpipe's
  // media-line markers (text-chat reads the file through the model's
  // vision tower; common/media-line.h): "<image1>" is the first one.
  std::string pictures;
  for (const auto& in : job.inputs) {
    if (in.role == "image") {
      pictures += std::format("<|__vpipe_fs_im_start__|>{}"
                              "<|__vpipe_fs_im_end__|>", in.path.string());
    }
  }
  if (!pictures.empty()) {
    text = pictures + "\n" + text;
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.text_sink = "text-sink";
  g.result_sink = "result-sink";

  Json chat_cfg = helper_chat_config(job);
  // How hard a reasoning model thinks, where its makers ask (a prompt
  // expander's request: "xhigh"); else the template's own.
  if (const auto e = jget<std::string>(job.params, "reasoning_effort", "");
      !e.empty() && !jget(job.params, "disable_thinking", true)) {
    chat_cfg["reasoning_effort"] = e;
  }
  Json stages = Json::array();
  // A system message of the makers' own (a prompt expander's): the turn
  // as text-chat's conversation beat, system then user; else the words.
  if (const auto sys = jget<std::string>(job.params, "system", "");
      !sys.empty()) {
    const Json conv = {
        {"messages", Json::array({{{"role", "system"}, {"content", sys}},
                                  {{"role", "user"}, {"content", text}}})}};
    stages.push_back(stage("text-prompt", "text-prompt", Json::array(),
                           {{"value", conv}}));
  } else {
    stages.push_back(stage("text-prompt", "text-prompt", Json::array(),
                           {{"text", text}}));
  }
  // The model's own sampler (catalog engine.vpipe.sampling: Qwen's
  // recommendation), on text-chat's sampler port; none, greedy. Its seed
  // 0 is a fresh one each time: asked again, the assistant may answer
  // otherwise.
  Json chat_in = Json::array({port("text-prompt")});
  if (helper_sampler(job, stages)) {
    chat_in.push_back(port("sampler"));
  }
  stages.push_back(stage("text-chat", "text-chat", chat_in, chat_cfg));
  stages.push_back(sink(g.result_sink, port("text-chat", 0), false));
  stages.push_back(sink(g.text_sink, port("text-chat", 1), false));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

namespace {

// A picture exported as it is: read, written as the format says.
// `suffix` names the stages of one among several (a still's pages).
void
picture_stages(const JobSpec& job, const JobInput& in, const fs::path& out,
               const std::string& suffix, Json& stages)
{
  const std::string name = jget<std::string>(job.params, "format", "");
  const bool alpha = in.info.frame.alpha != media::AlphaMode::None;
  const std::string read = kExportRead + suffix;
  // F16 whatever the source: 8 bits lose nothing in it, and 16-bit or
  // float sources keep what they have. ImageIO, so the file's colour
  // space is read as declared and written into the copy. A camera RAW
  // has none to declare: vpipe develops it, upright -- scene-linear for
  // OpenEXR (a linear format, which keeps the sensor's highlights above
  // 1), the camera's own look in sRGB for everything else.
  stages.push_back(stage(read, "load-image", Json::array(),
                         {{"url", in.path.string()},
                          {"dtype", "f16"},
                          {"decoder", "imageio"},
                          {"raw", name == "exr" ? "linear" : "rendered"},
                          {"alpha", alpha ? "keep" : "drop"}}));
  const bool deep = name == "png16" || name == "tiff16";
  Json cfg = {{"path", out.string()},
              {"format", name.starts_with("png")    ? "png"
                         : name.starts_with("tiff") ? "tiff"
                                                    : name},
              {"bit_depth", deep ? 16 : 8}};
  if (name == "exr") {
    cfg.erase("bit_depth");
  }
  if (const int q = jget(job.params, "quality", 0); q > 0) {
    cfg["quality"] = q;
  }
  Json save_in = Json::array({port(read)});
  // The source's EXIF goes with it, where the format can hold EXIF.
  if (name != "exr") {
    save_in.push_back(port(read, 1));
  }
  stages.push_back(stage(kExportWrite + suffix, "save-image",
                         std::move(save_in), std::move(cfg)));
}

}

Result<BuiltGraph>
build_export(const JobSpec& job)
{
  const std::string name = jget<std::string>(job.params, "format", "");
  const ExportFormat* f = export_format(name);
  if (!f) {
    return make_error(Code::InvalidArgument,
                      std::format("'{}' is not an export format", name));
  }
  // A sound is cut to the sample by the engine itself (media::
  // write_sound): no graph.
  if (f->sound) {
    return make_error(Code::Unsupported, std::format(
        "{} is a sound format: the engine writes it itself", name));
  }
  // A COMPOSITION on a timeline (DESIGN §6a): its layers drawn whole by
  // Valtz, frame by frame, at the size, rate and length the job gives;
  // its mix -- an input "sound", when anything in it sounds -- joined
  // after.
  if (const Json sj = jget(job.params, "stack", Json());
      sj.is_object() && jget(job.params, "composition", false)) {
    if (!f->video) {
      return make_error(Code::InvalidArgument, std::format(
          "{} is for pictures", name));
    }
    BuiltGraph g;
    const std::string jid = job.id.str();
    g.output = job.output_dir / std::format("{}.{}", jid, f->extension);
    fs::path written = g.output;
    for (const auto& in : job.inputs) {
      if (in.role == "sound") {
        g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                    f->extension);
        g.audio_part = in.path;
        g.audio_is_source = true;  // the mix stays where it is cached
        written = g.video_part;
      }
    }
    MovieFeed m;
    m.stage = kExportRead;
    m.stack = media::movie_stack_from_json(sj);
    const Rational rate = m.stack->rate.num > 0 ? m.stack->rate
                                                : Rational{24, 1};
    m.rate = rate;
    m.first = 0;
    m.count = std::max<std::int64_t>(1, jget<std::int64_t>(job.params,
                                                           "frames", 1));
    m.size = {jget<std::int32_t>(job.params, "width", 0),
              jget<std::int32_t>(job.params, "height", 0)};
    if (m.size.width <= 0 || m.size.height <= 0) {
      return make_error(Code::InvalidArgument, "a composition has no frame");
    }
    m.tags = {{"color_primaries", 1}, {"color_transfer", 1},
              {"color_matrix", 1}, {"color_full_range", true},
              {"fps_num", rate.num}, {"fps_den", rate.den}};
    // The PROJECT's output colour (an export of the project): drawn in
    // it, tagged so.
    if (const auto c = media::output_color(
            jget<std::string>(job.params, "color", ""))) {
      m.color = *c;
      m.tags["color_primaries"] = static_cast<int>(c->primaries);
      m.tags["color_transfer"] = static_cast<int>(c->transfer);
      m.tags["color_matrix"] = static_cast<int>(
          c->matrix == media::Matrix::Identity ? media::Matrix::BT709
                                               : c->matrix);
    }
    g.width = m.size.width;
    g.height = m.size.height;
    g.frames = m.count;
    g.movie = std::move(m);
    Json stages = Json::array();
    stages.push_back(stage(kExportRead, ex::kSourceType, Json::array(),
                           Json::object()));
    stages.push_back(stage(kExportWrite, "avf-save-video",
                           Json::array({port(kExportRead)}),
                           video_writer({{"path", written.string()},
                                         {"fps", rate.to_double()},
                                         {"frames", g.frames},
                                         {"progress", kExportReport}},
                                        job.params, name,
                                        rate.to_double())));
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  // A STILL'S PAGES (DESIGN §6a): each page's rendering written as the
  // format says, one chain a page, all in one graph -- a file a page.
  if (std::ranges::any_of(job.inputs, [](const JobInput& in) {
        return in.role == "page";
      })) {
    if (f->video) {
      return make_error(Code::InvalidArgument, std::format(
          "{} is for videos", name));
    }
    BuiltGraph g;
    const std::string jid = job.id.str();
    Json stages = Json::array();
    for (const auto& in : job.inputs) {
      if (in.role != "page") {
        continue;
      }
      const std::size_t n = g.pages.size();
      g.pages.push_back(job.output_dir /
                        std::format("{}-{}.{}", jid, n + 1, f->extension));
      picture_stages(job, in, g.pages.back(), std::format("-{}", n + 1),
                     stages);
    }
    g.output = g.pages.front();
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  if (job.inputs.size() != 1) {
    return make_error(Code::InvalidArgument, "an export takes one input");
  }
  const JobInput& in = job.inputs.front();
  const bool video = in.info.type == media::MediaType::Video;
  if (video != f->video) {
    return make_error(Code::InvalidArgument, std::format(
        "{} is for {}", name, f->video ? "videos" : "pictures"));
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.{}", jid, f->extension);
  const bool alpha = in.info.frame.alpha != media::AlphaMode::None;
  Json stages = Json::array();
  if (video) {
    // The picture goes through vpipe; a soundtrack -- which its stages do
    // not carry -- is joined back from the source by the engine.
    fs::path written = g.output;
    if (in.info.has_audio) {
      g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                  f->extension);
      g.audio_part = in.path;
      g.audio_is_source = true;
      written = g.video_part;
    }
    Json read = {{"url", in.path.string()},
                 {"dtype", "f16"},
                 {"alpha", alpha ? "keep" : "drop"}};
    // A trim (the asset's "trim" modifier): from the mark-in, exactly as
    // many frames as it keeps -- the sound the same span.
    const media::Trim trim = media::trim_from_json(
        jget(job.params, "trim", Json::object()));
    const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                          : trim.rate.num > 0        ? trim.rate
                                                     : Rational{24, 1};
    const double fps = rate.to_double();
    std::int64_t first = 0;
    std::int64_t count = -1;
    if (!trim.identity()) {
      const std::int64_t total = in.info.frame_count;
      first = std::max<std::int64_t>(0, trim.in);
      std::int64_t last = trim.out >= 0 ? trim.out
                          : total > 0   ? total - 1
                                        : -1;
      if (total > 0) {
        last = std::min(last, total - 1);
      }
      read["start_s"] = static_cast<double>(first) / fps;
      if (last >= first) {
        count = last - first + 1;
        read["max_frames"] = count;
        g.audio_duration = static_cast<double>(count) / fps;
      }
      g.audio_start = static_cast<double>(first) / fps;
    }
    // A LOOK (the clip's adjustment and crop tracks) is laid on by Valtz
    // as the frames are decoded, each at its own frame, and the frames go
    // in through a valtz-source: vpipe writes them, no file is made in
    // between. Without one, vpipe reads the clip itself.
    const auto adj = media::keyed_adjustments_from_json(
        jget(job.params, "adjust", Json::object()));
    const auto crop = media::keyed_crop_from_json(
        jget(job.params, "crop", Json::object()));
    // A clip's STACK -- its layers, its canvas, its timeline -- is drawn
    // whole by Valtz, frame by frame, and goes in as the look does.
    const Json sj = jget(job.params, "stack", Json());
    if (sj.is_object() && !jget(sj, "layers", Json::array()).empty()) {
      MovieFeed m;
      m.stage = kExportRead;
      m.path = in.path;
      m.stack = media::movie_stack_from_json(sj);
      m.rate = rate;
      m.first = first;
      m.count = count;
      // Untrimmed, the timeline runs as long as it was set to.
      if (trim.identity() && m.stack->frames > 0) {
        m.count = m.stack->frames;
      }
      const media::PixelSize own{in.info.frame.width, in.info.frame.height};
      const auto& bottom = m.stack->layers.front().crop;
      m.size = m.stack->canvas.set()
          ? media::PixelSize{m.stack->canvas.width, m.stack->canvas.height}
          : m.stack->canvas.framed() ? m.stack->canvas.frame()
          : bottom.empty() ? own : picture_size(own, bottom.at(0));
      const auto& c = in.info.frame.color;
      m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
                {"color_transfer", static_cast<int>(c.transfer)},
                {"color_matrix", static_cast<int>(c.matrix)},
                {"color_full_range", true},
                {"fps_num", rate.num},
                {"fps_den", rate.den}};
      g.width = m.size.width;
      g.height = m.size.height;
      g.frames = m.count > 0 ? m.count : in.info.frame_count;
      g.movie = std::move(m);
      stages.push_back(stage(kExportRead, ex::kSourceType, Json::array(),
                             Json::object()));
    } else if (!adj.identity() || !crop.identity() || in.info.turn > 0) {
      // Turned (a phone's portrait clip), it is drawn upright by Valtz:
      // vpipe's reader takes its picture as stored, its writer writes no
      // turn.
      MovieFeed m;
      m.stage = kExportRead;
      m.path = in.path;
      m.adjust = adj;
      m.crop = crop;
      m.rate = rate;
      m.first = first;
      m.count = count;
      const media::PixelSize own{in.info.frame.width, in.info.frame.height};
      m.size = crop.empty() ? own : picture_size(own, crop.at(0));
      const auto& c = in.info.frame.color;
      m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
                {"color_transfer", static_cast<int>(c.transfer)},
                {"color_matrix", static_cast<int>(c.matrix)},
                {"color_full_range", true},
                {"fps_num", rate.num},
                {"fps_den", rate.den}};
      g.width = m.size.width;
      g.height = m.size.height;
      g.frames = m.count > 0
          ? m.count
          : std::max<std::int64_t>(0, in.info.frame_count - m.first);
      g.movie = std::move(m);
      stages.push_back(stage(kExportRead, ex::kSourceType, Json::array(),
                             Json::object()));
    } else {
      stages.push_back(stage(kExportRead, "avf-load-video", Json::array(),
                             read));
      g.frames = count > 0
          ? count
          : std::max<std::int64_t>(0, in.info.frame_count - first);
      g.preview_from = in.path;
      g.preview_start = static_cast<double>(first) / fps;
      g.preview_fps = fps;
    }
    // The writer counts the frames against what it is told to expect:
    // the export's progress.
    Json write = {{"path", written.string()}, {"fps", fps},
                  {"progress", kExportReport}};
    if (g.frames > 0) {
      write["frames"] = g.frames;
    }
    stages.push_back(stage(kExportWrite, "avf-save-video",
                           Json::array({port(kExportRead)}),
                           video_writer(std::move(write), job.params, name,
                                        fps)));
  } else if (const Json aj = jget(job.params, "adjust", Json::object()),
                        cj = jget(job.params, "crop", Json::object());
             (aj.is_object() && !aj.empty()) ||
             (cj.is_object() && !cj.empty())) {
    // AN IMAGE MODIFIER (project::Modifier) goes into the file as it is
    // made, and only there: the engine decodes the picture WITH its
    // adjustments and its crop -- Core Image, as the stage shows them, a
    // RAW developed on the way -- into an F16 valtz-source lease, and
    // save-image writes that. Upright (the decode applies the EXIF
    // orientation), so the EXIF that goes with it says Orientation 1
    // (media::exif_block_for); OpenEXR gets it linear and unclamped.
    VALTZ_ASSIGN(media::PixelSize own, media::oriented_size(in.path));
    RefFeed f;
    f.stage = kExportRead;
    f.path = in.path;
    f.crop = media::crop_from_json(cj);
    // A crop's padding may be transparent: the file keeps alpha then.
    const bool clear = !f.crop.identity() && f.crop.pad[3] < 1;
    const media::PixelSize sz = picture_size(own, f.crop);
    f.size = sz;
    f.fitted = sz;
    f.channels = alpha || clear ? 4 : 3;
    f.adjust = media::adjustments_from_json(aj);
    f.linear = name == "exr";
    g.references.push_back(f);
    g.width = sz.width;
    g.height = sz.height;
    stages.push_back(stage(kExportRead, ex::kSourceType, Json::array(),
                           Json::object()));
    const bool deep = name == "png16" || name == "tiff16";
    Json cfg = {{"path", g.output.string()},
                {"format", name.starts_with("png")    ? "png"
                           : name.starts_with("tiff") ? "tiff"
                                                      : name}};
    if (name != "exr") {
      cfg["bit_depth"] = deep ? 16 : 8;
    }
    if (const int q = jget(job.params, "quality", 0); q > 0) {
      cfg["quality"] = q;
    }
    Json save_in = Json::array({port(kExportRead)});
    if (name != "exr") {
      g.exif_from = in.path;
      stages.push_back(stage(kExifSource, ex::kSourceType, Json::array(),
                             Json::object()));
      save_in.push_back(port(kExifSource));
    }
    stages.push_back(stage(kExportWrite, "save-image", std::move(save_in),
                           std::move(cfg)));
  } else {
    picture_stages(job, in, g.output, "", stages);
  }
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

namespace {

// A relayvsr-upscale stage's arithmetic -- Settings › Upscaling's (vpipe
// 81891d62): the int8 tiers, SageAttention and its int8 P*V, the ANE's
// feed-forward and its share -- and its SCALE where the folder holds both
// (ComfyUI's Comfy-Org/RelayVSR: the 2x model, RelayVSR's Model Scale x2;
// vpipe 1ebb0b3c). The release's folder is the 4x model alone.
void
relay_arithmetic(const JobSpec& job, int scale, Json& up_cfg)
{
  const Json all = accel_of(job);
  for (const char* k : {"i8_gemm", "i8_gemm_tier", "sage_attn",
                        "sage_pv8", "ane_ffn", "ane_rows"}) {
    if (all.contains(k)) {
      up_cfg[k] = all[k];
    }
  }
  if (scale == 2) {
    up_cfg["scale"] = 2;
  }
}

// RelayVSR's input size for an output of W x H at `scale`: the source's
// own where `own` (Read At's As It Is) and scale times it reaches W x H,
// else W x H over the scale (Read At's A Quarter of the Size, or a
// source too small) -- each side 8 at least.
media::PixelSize
relay_input(int W, int H, int scale, int SW, int SH, bool own)
{
  int IW = std::max(8, static_cast<int>(std::lround(
                           static_cast<double>(W) / scale)));
  int IH = std::max(8, static_cast<int>(std::lround(
                           static_cast<double>(H) / scale)));
  if (own && SW >= IW && SH >= IH) {
    IW = SW;
    IH = SH;
  }
  return {IW, IH};
}

// upscale-video by RelayVSR (the `upscale` block's `kind` "relayvsr";
// vpipe's relayvsr-upscale, DESIGN §4f): frames in, the same frames at
// exactly four times their size out, one for one. Read at the clip's
// own size where four times it reaches the size asked (`read_at`
// "source", the default: all of its detail read, the 4x frames fitted
// down by lanczos -- the ring of keys and values, what grows with the
// frame, larger), or at a quarter of the size asked ("quarter": the
// made frames that size, the least memory); fitted to the size where
// four times the read is not it. The frames go in 8-bit through a
// valtz-source GATED by a valtz-tap before the writer: a frame leaves at
// most `window` - 1 frames after it came in, its window complete.
Result<BuiltGraph>
build_relayvsr_video(const JobSpec& job, const Json& up)
{
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  const int scale = std::max(2, jget(up, "scale", 4));
  const Json t = jget(job.params, "tuning", Json::object());
  const int window = std::clamp(
      jget(t, "window", jget(up, "window", 16)), 2, 64);
  const bool own = jget<std::string>(t, "read_at", "source") != "quarter";
  const int SW = in.info.frame.width;
  const int SH = in.info.frame.height;
  const media::PixelSize is = relay_input(W, H, scale, SW, SH, own);
  const int IW = is.width, IH = is.height;
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  const std::int64_t total = in.info.frame_count;
  const std::int64_t first = std::max<std::int64_t>(
      0, jget<std::int64_t>(job.params, "first", 0));
  std::int64_t count = jget<std::int64_t>(job.params, "count", -1);
  if (count <= 0) {
    count = total > first ? total - first : 0;
  }
  if (total > 0) {
    count = std::min(count, total - first);
  }
  if (count <= 0) {
    return make_error(Code::InvalidArgument, "the clip has no frames there");
  }

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.sound = kept.sound;
  fs::path written = g.output;
  if (in.info.has_audio) {
    g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                kept.ext);
    g.audio_part = in.path;
    g.audio_is_source = true;
    g.audio_start = static_cast<double>(first) / fps;
    g.audio_duration = static_cast<double>(count) / fps;
    written = g.video_part;
  }
  g.width = W;
  g.height = H;
  g.frames = count;

  MovieFeed m;
  m.stage = "read";
  m.path = in.path;
  m.rate = rate;
  m.first = first;
  m.count = count;
  m.size = {SW, SH};
  m.sample = media::Sample::U8;
  const auto& c = in.info.frame.color;
  m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
            {"color_transfer", static_cast<int>(c.transfer)},
            {"color_matrix", static_cast<int>(c.matrix)},
            {"color_full_range", true},
            {"fps", fps},
            {"fps_num", rate.num},
            {"fps_den", rate.den}};
  // A group is a keyframe's span (window - 1 frames); the stage holds
  // back at most that and the keyframe closing it. One group more in
  // flight holds its frames read and made (the ring and the models are
  // the stage's own booking).
  const int G = window - 1;
  const std::uint64_t group_bytes =
      static_cast<std::uint64_t>(G) * 3 *
      (static_cast<std::uint64_t>(SW) * SH +
       static_cast<std::uint64_t>(IW) * IH +
       2 * static_cast<std::uint64_t>(scale * IW) * (scale * IH));
  m.gate = {"tap", G, window,
            std::max(0, jget(job.params, "ahead", jget(up, "ahead", 0))),
            group_bytes};
  g.movie = std::move(m);

  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  std::string last = "read";
  if (IW != SW || IH != SH) {
    // Bicubic, as its makers degrade their training clips' frames.
    stages.push_back(stage("fit-in", "image-resample",
                           Json::array({port("read")}),
                           {{"width", IW}, {"height", IH},
                            {"fit", "stretch"},
                            {"algorithm", "bicubic"}}));
    last = "fit-in";
  }
  const auto seed = jget<std::int64_t>(job.params, "seed", 0);
  Json up_cfg = {{"hf_dir", job.model.dir.string()},
                 {"window", window},
                 // The release's own seed where none is asked.
                 {"seed", seed > 0 ? seed : 42},
                 {"output_dtype", "u8"},
                 // The 4x frames it makes, so vpipe's plan books the ring
                 // at their read -- a VCD clip planned small on a 16 GB
                 // Mac, one too big refused before anything loads. (A vpipe
                 // from before the key books 960 x 544 whatever comes.)
                 {"output_width", scale * IW},
                 {"output_height", scale * IH}};
  relay_arithmetic(job, scale, up_cfg);
  stages.push_back(stage("upscale", "relayvsr-upscale",
                         Json::array({port(last)}), std::move(up_cfg)));
  last = "upscale";
  if (scale * IW != W || scale * IH != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port(last)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("tap", ex::kTapType, Json::array({port(last)}),
                         {{ex::kTapMaxFrames, count}}));
  stages.push_back(stage("write", "avf-save-video",
                         Json::array({port("tap")}),
                         {{"path", written.string()},
                          {"codec", kept.codec},
                          {"alpha", "drop"},
                          {"fps", fps},
                          {"frames", count}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// A seedvr2-upscale stage's config (the `upscale` block's `kind`
// "seedvr2"; vpipe d6072790, DESIGN §4f): ComfyUI's repack's folder,
// the transformer the block names (`variant` 3b | 7b | 7b_sharp,
// `dit_format` fp16 | int8_convrot), the frames resized to the size
// asked -- even sides, as the stage cuts them -- by its own Lanczos, one
// step at the job's seed (the template's where none), Settings ›
// Upscaling's colour fix, and its arithmetic.
Json
seedvr2_config(const JobSpec& job, const Json& up, int W, int H,
               bool pictures)
{
  const Json t = jget(job.params, "tuning", Json::object());
  const auto seed = jget<std::int64_t>(job.params, "seed", 0);
  Json cfg = {
      {"hf_dir", job.model.dir.string()},
      {"variant", jget<std::string>(up, "variant", "3b")},
      {"dit_format", jget<std::string>(up, "dit_format", "fp16")},
      {"mode", pictures ? "pictures" : "video"},
      {"output_width", std::max(16, W / 2 * 2)},
      {"output_height", std::max(16, H / 2 * 2)},
      {"seed", seed > 0 ? seed : std::int64_t{959948902156062}},
      {"color_correction",
       jget<std::string>(t, "color_fix", "wavelet")},
      {"output_dtype", "u8"}};
  if (!pictures) {
    if (const int o = jget(t, "temporal_overlap", 0); o > 0) {
      cfg["temporal_overlap"] = std::clamp(o, 0, 8);
    }
  }
  const Json all = accel_of(job);
  for (const char* k : {"i8_gemm", "i8_gemm_tier", "sage_attn", "sage_pv8",
                        "ane_ffn", "ane_qkv", "ane_rows", "ane_int8",
                        "ane_int8_tier"}) {
    if (all.contains(k)) {
      cfg[k] = all[k];
    }
  }
  return cfg;
}

// upscale-video by SEEDVR2: the clip's frames in at their own size (the
// stage resizes them itself, as ComfyUI's workflow does, then restores
// them a chunk at a time -- as many frames as this Mac holds, encoded as
// they come), out one for one, fitted to an odd size asked by lanczos.
// Not gated: the stage takes every frame as it comes (it holds a chunk's
// latents, not the frames), so the feed's backpressure alone paces it.
Result<BuiltGraph>
build_seedvr2_video(const JobSpec& job, const Json& up)
{
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  const int SW = in.info.frame.width;
  const int SH = in.info.frame.height;
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  const std::int64_t total = in.info.frame_count;
  const std::int64_t first = std::max<std::int64_t>(
      0, jget<std::int64_t>(job.params, "first", 0));
  std::int64_t count = jget<std::int64_t>(job.params, "count", -1);
  if (count <= 0) {
    count = total > first ? total - first : 0;
  }
  if (total > 0) {
    count = std::min(count, total - first);
  }
  if (count <= 0) {
    return make_error(Code::InvalidArgument, "the clip has no frames there");
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.sound = kept.sound;
  fs::path written = g.output;
  if (in.info.has_audio) {
    g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                kept.ext);
    g.audio_part = in.path;
    g.audio_is_source = true;
    g.audio_start = static_cast<double>(first) / fps;
    g.audio_duration = static_cast<double>(count) / fps;
    written = g.video_part;
  }
  g.width = W;
  g.height = H;
  g.frames = count;
  MovieFeed m;
  m.stage = "read";
  m.path = in.path;
  m.rate = rate;
  m.first = first;
  m.count = count;
  m.size = {SW, SH};
  m.sample = media::Sample::U8;
  const auto& c = in.info.frame.color;
  m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
            {"color_transfer", static_cast<int>(c.transfer)},
            {"color_matrix", static_cast<int>(c.matrix)},
            {"color_full_range", true},
            {"fps", fps},
            {"fps_num", rate.num},
            {"fps_den", rate.den}};
  g.movie = std::move(m);
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  Json cfg = seedvr2_config(job, up, W, H, false);
  const int OW = cfg["output_width"].get<int>();
  const int OH = cfg["output_height"].get<int>();
  stages.push_back(stage("upscale", "seedvr2-upscale",
                         Json::array({port("read")}), std::move(cfg)));
  std::string last = "upscale";
  if (OW != W || OH != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port(last)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("tap", ex::kTapType, Json::array({port(last)}),
                         {{ex::kTapMaxFrames, count}}));
  stages.push_back(stage("write", "avf-save-video",
                         Json::array({port("tap")}),
                         {{"path", written.string()},
                          {"codec", kept.codec},
                          {"alpha", "drop"},
                          {"fps", fps},
                          {"frames", count}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

}  // namespace

Result<BuiltGraph>
build_upscale_video(const JobSpec& job)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Video) {
    return make_error(Code::InvalidArgument,
                      "an upscale takes one clip (role \"source\")");
  }
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  if (W <= 0 || H <= 0) {
    return make_error(Code::InvalidArgument, "an upscale needs its size");
  }
  // FlashVSR's grid: both sides multiples of 128 (its window partition);
  // the restored frames are fitted back to the size asked for.
  const Json up = jget(jget(job.model.engine, "vpipe", Json::object()),
                       "upscale", Json::object());
  if (jget<std::string>(up, "kind", "") == "relayvsr") {
    return build_relayvsr_video(job, up);
  }
  if (jget<std::string>(up, "kind", "") == "seedvr2") {
    return build_seedvr2_video(job, up);
  }
  const int grid = std::max(16, jget(up, "grid", 128));
  const int PW = ceil_to(W, grid);
  const int PH = ceil_to(H, grid);
  // A group is a unit of memory, not a clip: the source encoder carries
  // one STREAM across the groups -- its projection, the denoiser's
  // windows and the decode's carries -- or, where a stream does not fit
  // the box, cuts the source into overlapping CLIPS of `clip_frames`
  // whose shared `blend_frames` the decode cross-fades (vpipe decides:
  // `continuity` auto). Either way it cuts the source itself, so the
  // groups are consecutive, any size, and the last as short as the clip
  // leaves it: the encoder pads the source's end and drops what that
  // makes.
  const int G = std::max(8, jget(job.params, "group", jget(up, "group", 24)));
  // A release's cadence, which no tensor says: the source frames its
  // stream's opening chunk reads, then each chunk after -- v1.1 25 then
  // 8, FlashVSR+ 17 then 16 (four latent frames a chunk from the first).
  const int open = std::max(5, jget(up, "open_frames", 25));
  const int chunk = std::max(4, jget(up, "chunk_frames", 8));
  const int L = std::max(open, jget(up, "clip_frames", 41));
  const int B = std::clamp(jget(up, "blend_frames", 8), 0, L - open);
  // What it holds back of the frames given: a stream's opening chunk
  // reads `open` frames, a clip L, before any comes out.
  const int lag = L - 1;
  // The most source frames one beat restores -- what the denoiser is
  // planned for: a clip; or a stream's first beat (its opening chunk
  // and the chunks the first groups complete past it), or a later one
  // (a group's chunks).
  const int first_beat = [&] {
    const int fed = (open + G - 1) / G * G;
    return open + chunk * ((fed - open) / chunk);
  }();
  const int beat_frames =
      std::max({L, first_beat, chunk * ((G + chunk - 1) / chunk)});
  // FlashVSR+'s tiny decoder reads the source pictures beside each
  // latent -- they travel from the encoder to the decode on a port of
  // their own (`color_reference`, the wavelet colour fix's too); unwired,
  // vpipe decodes with the Wan VAE, about three times slower. v1.1 sends
  // none: unwired, as vpipe's own v1.1 graph leaves it.
  const bool pictures = jget(up, "color_reference", false);
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  const std::int64_t total = in.info.frame_count;
  const std::int64_t first = std::max<std::int64_t>(
      0, jget<std::int64_t>(job.params, "first", 0));
  std::int64_t count = jget<std::int64_t>(job.params, "count", -1);
  if (count <= 0) {
    count = total > first ? total - first : 0;
  }
  if (total > 0) {
    count = std::min(count, total - first);
  }
  if (count <= 0) {
    return make_error(Code::InvalidArgument, "the clip has no frames there");
  }

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.sound = kept.sound;
  fs::path written = g.output;
  if (in.info.has_audio) {
    g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                kept.ext);
    g.audio_part = in.path;
    g.audio_is_source = true;
    g.audio_start = static_cast<double>(first) / fps;
    g.audio_duration = static_cast<double>(count) / fps;
    written = g.video_part;
  }
  g.width = W;
  g.height = H;
  g.frames = count;

  MovieFeed m;
  m.stage = "read";
  m.path = in.path;
  m.rate = rate;
  m.first = first;
  m.count = count;
  m.size = {in.info.frame.width, in.info.frame.height};
  m.sample = media::Sample::U8;
  const auto& c = in.info.frame.color;
  m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
            {"color_transfer", static_cast<int>(c.transfer)},
            {"color_matrix", static_cast<int>(c.matrix)},
            {"color_full_range", true},
            {"fps", fps},
            {"fps_num", rate.num},
            {"fps_den", rate.den}};
  // What one group more in flight holds: its frames at the model's size
  // (resampled, then stacked), the projection's rows (one row frame per
  // four frames, a token per 16 x 16 cell, the denoiser's width, bf16),
  // and its frames decoded and fitted (F16).
  const std::uint64_t px = static_cast<std::uint64_t>(PW) * PH;
  const std::uint64_t hidden = jget<std::uint64_t>(up, "hidden", 1536);
  // FlashVSR+'s pictures to the decode are its frames at the model's
  // size once more.
  const std::uint64_t group_bytes =
      (pictures ? 3 : 2) * G * px * 3 +
      static_cast<std::uint64_t>((G - 1) / 4 + 1) * (px / 256) * hidden * 2 +
      static_cast<std::uint64_t>(G) * 3 * 2 *
          (px + static_cast<std::uint64_t>(W) * H);
  m.gate = {"tap", G, lag,
            std::max(0, jget(job.params, "ahead", jget(up, "ahead", 0))),
            group_bytes};
  g.movie = std::move(m);

  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  // Bicubic, as the model was trained: it restores what the upsampling
  // blurred. 8-bit resamples on the GPU.
  stages.push_back(stage("upsample", "image-resample",
                         Json::array({port("read")}),
                         {{"width", PW}, {"height", PH}, {"fit", "stretch"},
                          {"algorithm", "bicubic"}}));
  const std::int64_t group_mb =
      static_cast<std::int64_t>(G) * PW * PH * 3 / (1 << 20) + 64;
  // No overlap: the encoder cuts the source itself (one it was given
  // twice it would drop, by the stack's `repeated`).
  stages.push_back(stage("stack", "temporal-stack",
                         Json::array({port("upsample")}),
                         {{"mode", "video"}, {"group_size", G},
                          {"overlap", 0}, {"max_mb", group_mb}}));
  // Its colour fix (Settings › Upscaling, a declared option on this
  // stage): each frame's colour taken back toward its source's -- v1.1's
  // AdaIN, FlashVSR+'s wavelet.
  stages.push_back(stage("encode", "flashvsr-src-encoder",
                         Json::array({port("stack"), port("model-select")}),
                         merged({{"clip_frames", L}, {"blend_frames", B}},
                                declared_of(job, "encode"))));
  stages.push_back(stage("generate", "generate-video",
                         Json::array({port("encode"), unwired(),
                                      port("model-select")}),
                         merged({{"width", PW},
                                 {"height", PH},
                                 {"frames", beat_frames},
                                 {"seed", jget<std::int64_t>(job.params,
                                                             "seed", 0)},
                                 {"unload_when_idle", "auto"}},
                                accel_of(job))));
  Json decode_in = Json::array({port("generate"), port("model-select")});
  if (pictures) {
    decode_in.push_back(port("encode", 1));
  }
  stages.push_back(stage("decode", "vae-decode", std::move(decode_in),
                         Json::object()));
  std::string last = "decode";
  if (PW != W || PH != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port("decode")}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  // The frames out are counted -- what the feed waits on -- and cut at
  // the clip's own (the encoder drops its padding's: a guard).
  stages.push_back(stage("tap", ex::kTapType, Json::array({port(last)}),
                         {{ex::kTapMaxFrames, count}}));
  stages.push_back(stage("write", "avf-save-video",
                         Json::array({port("tap")}),
                         {{"path", written.string()},
                          {"codec", kept.codec},
                          {"alpha", "drop"},
                          {"fps", fps},
                          {"frames", count}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_interpolate_video(const JobSpec& job)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Video) {
    return make_error(Code::InvalidArgument,
                      "an interpolation takes one clip (role \"source\")");
  }
  const JobInput& in = job.inputs.front();
  const double out_fps = jget(job.params, "fps", 0.0);
  if (out_fps <= 0 || job.model.dir.empty()) {
    return make_error(Code::InvalidArgument,
                      "an interpolation needs its rate and its model");
  }
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  const std::int64_t total = in.info.frame_count;
  const std::int64_t first = std::max<std::int64_t>(
      0, jget<std::int64_t>(job.params, "first", 0));
  std::int64_t count = jget<std::int64_t>(job.params, "count", -1);
  if (count <= 0) {
    count = total > first ? total - first : 0;
  }
  if (total > 0) {
    count = std::min(count, total - first);
  }
  if (count <= 0) {
    return make_error(Code::InvalidArgument, "the clip has no frames there");
  }
  // Its length kept: each output time k / fps up to the end of its last
  // frame's interval (vpipe repeats that frame past it).
  const auto made = static_cast<std::int64_t>(
      std::ceil(static_cast<double>(count) * out_fps / fps - 1e-6));

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.sound = kept.sound;
  fs::path written = g.output;
  if (in.info.has_audio) {
    g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                kept.ext);
    g.audio_part = in.path;
    g.audio_is_source = true;
    g.audio_start = static_cast<double>(first) / fps;
    g.audio_duration = static_cast<double>(count) / fps;
    written = g.video_part;
  }
  g.width = in.info.frame.width;
  g.height = in.info.frame.height;
  g.frames = made;

  MovieFeed m;
  m.stage = "read";
  m.path = in.path;
  m.rate = rate;
  m.first = first;
  m.count = count;
  m.size = {in.info.frame.width, in.info.frame.height};
  m.sample = media::Sample::U8;
  const auto& c = in.info.frame.color;
  // Its rate on every frame: what the stage resamples from.
  m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
            {"color_transfer", static_cast<int>(c.transfer)},
            {"color_matrix", static_cast<int>(c.matrix)},
            {"color_full_range", true},
            {"fps", fps},
            {"fps_num", rate.num},
            {"fps_den", rate.den}};
  g.movie = std::move(m);

  // Settings › Frame Interpolation's FLOW SCALE (a choice: vpipe's
  // `rife_scale`, the release's --scale; auto its advice by the frame's
  // size) and SCENE CUT threshold (declared on the stage itself).
  const auto scale = jget<std::string>(
      jget(job.params, "tuning", Json::object()), "flow_scale", "auto");
  const double rife_scale = scale == "quarter"     ? 0.25
                            : scale == "half"      ? 0.5
                            : scale == "full"      ? 1.0
                            : scale == "double"    ? 2.0
                            : scale == "quadruple" ? 4.0
                                                   : 0.0;
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  stages.push_back(stage(
      "resample", "temporal-resample", Json::array({port("read")}),
      merged({{"output_fps", out_fps},
              {"input_fps", fps},
              {"method", "rife"},
              {"hf_dir", job.model.dir.string()},
              {"rife_scale", rife_scale}},
             declared_of(job, "resample"))));
  stages.push_back(stage("write", "avf-save-video",
                         Json::array({port("resample")}),
                         {{"path", written.string()},
                          {"codec", kept.codec},
                          {"alpha", "drop"},
                          {"fps", out_fps},
                          {"frames", made}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_to_3d(const JobSpec& job)
{
  const bool mesh = job.op == kOpMakeMesh;
  if (!mesh && job.op != kOpMakeGaussians) {
    return make_error(Code::InvalidArgument, "not a To 3D op");
  }
  if (job.model.dir.empty()) {
    return make_error(Code::InvalidArgument, "To 3D needs its model");
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir /
             std::format("{}.{}", jid, mesh ? "glb" : "ply");
  const std::int64_t seed = jget<std::int64_t>(job.params, "seed", 0);
  Json stages = Json::array();
  // A SCENE's Gaussians (Depth Anything 3, vpipe's views-to-gaussians
  // graph): its views -- a picture, or a clip's frames -- read whole (no
  // alpha), stacked as one beat, read at `process_res` on the long side;
  // its int8 tiers, never Sage (outside the model's accuracy bar).
  if (!mesh && jget(job.params, "scene", false)) {
    const Json files = jget(job.params, "view_files", Json::array());
    if (!files.is_array() || files.empty()) {
      return make_error(Code::InvalidArgument,
                        "a scene needs its views (param \"view_files\")");
    }
    const bool moving = jget(job.params, "moving", false);
    const double far_keep =
        std::clamp(jget(job.params, "far_keep", 0.85), 0.5, 1.0);
    // The photo's own lens (EXIF), where the engine found one: a photo's
    // cloud alone. Never given to generate-gaussians: the Giant's Gaussians
    // from ONE posed view have no scale (Umeyama on one camera: NaN in the
    // reference, a cloud scaled tens of times over here).
    const double lens = jget(job.params, "lens_f_px", 0.0);
    const int vw = jget(job.params, "view_width", 0);
    const int vh = jget(job.params, "view_height", 0);
    const bool given = lens > 0 && vw > 0 && vh > 0 && files.size() == 1;
    // A PHOTO'S CLOUD (Depth Anything 3's depth, not its Gaussian head):
    // each view's depth, confidence and camera from depth-estimate -- a
    // clip's frames as one video, its cameras in one world -- and the
    // views' own pixels, placed by the engine (media/photo-cloud.h).
    if (!moving && jget<std::string>(job.params, "output", "") == "photo") {
      stages.push_back(stage("read", "load-image", Json::array(),
                             {{"url", files}}));
      // DEPTH PRO 2: its own config, its focal-length estimator where it
      // is here (else no estimate: the lens given, or depth relative);
      // its arithmetic its own (Sage allowed). Depth Anything 3 else.
      const bool pro = jget(job.params, "depth_pro", false);
      Json accel = accel_of(job);
      if (pro) {
        const auto focal = jget<std::string>(job.params, "focal_dir", "");
        stages.push_back(stage(
            "config", "depth-pro2-model-config", Json::array(),
            {{"focal_dir", focal.empty() ? "none" : focal}}));
      } else {
        stages.push_back(stage(
            "config", "depth-anything-3-model-config", Json::array(),
            {{"process_res", jget(job.params, "process_res", 504)}}));
        accel.erase("sage_attn");
        accel.erase("sage_pv8");
      }
      Json depth_cfg = {{"hf_dir", job.model.dir.string()},
                        {"mode", files.size() > 1 ? "video" : "picture"}};
      // The lens given to the model itself where vpipe takes it
      // (depth-anything3-picture/1: the backbone conditioned on it, its
      // cameras port the given K); else the engine places the depths
      // through it.
      if (given && jget(job.params, "lens_to_model", false)) {
        depth_cfg["f_px"] = lens;
      }
      stages.push_back(stage(
          "depth", "depth-estimate",
          Json::array({port("read"), unwired(), port("config")}),
          merged(depth_cfg, accel)));
      BuiltGraph::Photo ph;
      ph.depth_sink = "depth-sink";
      ph.confidence_sink = "confidence-sink";
      ph.pixels_sink = "pixels-sink";
      ph.far_keep = far_keep;
      ph.drop_confidence = std::clamp(
          jget(job.params, "drop_confidence", 0.4), 0.0, 0.95);
      if (given) {
        ph.f_px = lens;
        ph.view_width = vw;
        ph.view_height = vh;
      }
      g.cameras_sink = "cameras-sink";
      stages.push_back(sink(ph.depth_sink, port("depth", 0), false));
      stages.push_back(sink(ph.confidence_sink, port("depth", 3), false));
      stages.push_back(sink(g.cameras_sink, port("depth", 4), false));
      stages.push_back(sink(ph.pixels_sink, port("read"), false));
      // A single-picture model's SKY (DA3 Mono / Metric: port 5).
      if (jget(job.params, "sky", false)) {
        ph.sky_sink = "sky-sink";
        stages.push_back(sink(ph.sky_sink, port("depth", 5), false));
      }
      g.photo = ph;
      g.spec = {{"id", "valtz-" + jid},
                {"stages", stages},
                {"subpipelines", Json::array()}};
      return g;
    }
    stages.push_back(stage("read", "load-image", Json::array(),
                           {{"url", files}}));
    stages.push_back(stage("views", "temporal-stack",
                           Json::array({port("read")}),
                           {{"mode", "video"},
                            {"group_size", files.size()}}));
    // A MOVING scene (NoPo4D): the clip's frames one camera's, evenly
    // over its time 0..1, the colour's DC term alone (Valtz draws no view
    // dependence); its record kept whole through a sink -- the engine
    // writes it as Valtz's moving cloud, no frame baked.
    if (moving) {
      stages.push_back(stage(
          "config", "nopo4d-model-config", Json::array(),
          {{"cameras", 1},
           {"process_res", jget(job.params, "process_res", 448)},
           {"sh_degree", 0}}));
    } else {
      // The model's own Gaussians, every depth kept here: the engine cuts
      // them at `far_keep` by where each landed (photo-views.h).
      stages.push_back(stage(
          "config", "depth-anything-3-model-config", Json::array(),
          {{"process_res", jget(job.params, "process_res", 504)},
           {"depth_percentile", 1.0}}));
      g.far_keep = far_keep;
    }
    Json accel = accel_of(job);
    accel.erase("sage_attn");
    accel.erase("sage_pv8");
    stages.push_back(stage(
        "gaussians", "generate-gaussians",
        Json::array({port("views"), unwired(), unwired(), port("config")}),
        merged({{"hf_dir", job.model.dir.string()}, {"seed", seed}},
               accel)));
    if (moving) {
      g.gaussians_sink = "gaussians-sink";
      g.moving_duration = jget(job.params, "moving_duration", 0.0);
      stages.push_back(sink(g.gaussians_sink, port("gaussians"), false));
    } else {
      stages.push_back(stage("write", "save-gaussians",
                             Json::array({port("gaussians")}),
                             {{"path", g.output.string()}}));
      g.cameras_sink = "cameras-sink";
      stages.push_back(sink(g.cameras_sink, port("gaussians", 1), false));
    }
    g.spec = {{"id", "valtz-" + jid},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  const auto picture = jget<std::string>(job.params, "picture", "");
  if (picture.empty()) {
    return make_error(Code::InvalidArgument,
                      "To 3D needs its cut-out picture (param \"picture\")");
  }
  // Pixal3D reads POSED VIEWS from a folder (`views`), no picture port.
  const auto views = mesh ? jget<std::string>(job.params, "views", "")
                          : std::string();
  const bool posed = !views.empty() && views != "true";
  if (!posed) {
    stages.push_back(stage("read", "load-image", Json::array(),
                           {{"url", Json::array({picture})},
                            {"alpha", "keep"}}));
  }
  if (mesh) {
    Json cfg = {{"hf_dir", job.model.dir.string()},
                {"pipeline", jget<std::string>(job.params, "pipeline",
                                               "1024_cascade")},
                {"texture", jget<std::string>(job.params, "texture", "uv")},
                {"faces", jget(job.params, "faces", 1000000)},
                {"texture_size", jget(job.params, "texture_size", 2048)},
                {"seed", seed}};
    if (const int steps = jget(job.params, "steps", 0); steps > 0) {
      cfg["steps"] = steps;
    }
    for (const auto& [k, from] :
         {std::pair{"ss_decoder", "ss_decoder_dir"},
          std::pair{"image_encoder", "image_encoder_dir"},
          std::pair{"naf", "naf_dir"}}) {
      if (const auto d = jget<std::string>(job.params, from, "");
          !d.empty()) {
        cfg[k] = d;
      }
    }
    if (posed) {
      cfg["views"] = views;
    }
    stages.push_back(stage("mesh", "generate-mesh",
                           posed ? Json::array()
                                 : Json::array({port("read")}),
                           merged(cfg, accel_of(job))));
    stages.push_back(stage("write", "save-mesh",
                           Json::array({port("mesh")}),
                           {{"path", g.output.string()}}));
  } else {
    stages.push_back(stage(
        "config", "triposplat-model-config", Json::array(),
        {{"steps", jget(job.params, "steps", 20)},
         {"guidance_scale", jget(job.params, "guidance_scale", 3.0)},
         {"gaussians", jget(job.params, "gaussians", 262144)}}));
    // TripoSplat takes no Sage: its int8 tiers alone.
    Json accel = accel_of(job);
    accel.erase("sage_attn");
    accel.erase("sage_pv8");
    stages.push_back(stage(
        "gaussians", "generate-gaussians",
        Json::array({port("read"), unwired(), unwired(), port("config")}),
        merged({{"hf_dir", job.model.dir.string()}, {"seed", seed}},
               accel)));
    stages.push_back(stage("write", "save-gaussians",
                           Json::array({port("gaussians")}),
                           {{"path", g.output.string()}}));
  }
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_guide(const JobSpec& job)
{
  if (job.inputs.size() != 1 ||
      (job.inputs.front().info.type != media::MediaType::Video &&
       job.inputs.front().info.type != media::MediaType::Image)) {
    return make_error(Code::InvalidArgument,
                      "a guide takes one picture or clip (role \"source\")");
  }
  const bool depth = job.op == kOpEstimateDepth;
  const bool edges = job.op == kOpExtractEdges;
  const bool clay = job.op == kOpExtractClay;
  if (!depth && !edges && !clay && job.op != kOpEstimatePose) {
    return make_error(Code::InvalidArgument, "not a guide's op");
  }
  if (!edges && job.model.dir.empty()) {
    return make_error(Code::InvalidArgument, "a guide needs its model");
  }
  const JobInput& in = job.inputs.front();
  const bool clip = in.info.type == media::MediaType::Video;
  media::PixelSize own{in.info.frame.width, in.info.frame.height};
  if (!clip) {
    VALTZ_ASSIGN(own, media::oriented_size(in.path));
  }
  if (own.width <= 0 || own.height <= 0) {
    return make_error(Code::InvalidArgument, "a guide's source has no size");
  }
  // The size it is read at -- and made: a short side asked for, or, a
  // picture at its own, 4 MP at most (Depth Pro 2's working set grows
  // with the pixels); never enlarged; even.
  const int short_side = jget(job.params, "short_side", 0);
  double k = 1.0;
  if (short_side > 0) {
    k = std::min(1.0, static_cast<double>(short_side) /
                          std::min(own.width, own.height));
  } else if (!clip) {
    k = std::min(1.0, std::sqrt(4194304.0 / (static_cast<double>(
                                                own.width) * own.height)));
  }
  const auto even = [](double x) {
    return std::max(2, static_cast<int>(std::lround(x / 2)) * 2);
  };
  const media::PixelSize size{even(own.width * k), even(own.height * k)};

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir /
             (clip ? std::format("{}.{}", jid, kept.ext)
                   : std::format("{}.png", jid));
  g.width = size.width;
  g.height = size.height;
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  if (clip) {
    const std::int64_t count = in.info.frame_count;
    if (count <= 0) {
      return make_error(Code::InvalidArgument, "the clip has no frames");
    }
    g.frames = count;
    MovieFeed m;
    m.stage = "read";
    m.path = in.path;
    m.rate = rate;
    m.first = 0;
    m.count = count;
    m.size = size;
    m.sample = media::Sample::U8;
    m.tags = {{"color_primaries", 1},
              {"color_transfer", 13},
              {"color_matrix", 0},
              {"color_full_range", true},
              {"fps", fps},
              {"fps_num", rate.num},
              {"fps_den", rate.den}};
    g.movie = std::move(m);
  } else {
    RefFeed f;
    f.stage = "read";
    f.path = in.path;
    f.size = size;
    f.fitted = size;
    f.channels = 3;
    f.sample = media::Sample::U8;
    g.references.push_back(f);
  }

  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  std::string last;
  int last_port = 0;
  if (edges) {
    // Canny, as OpenCV's cv2.Canny -- what ControlNet's annotator calls --
    // on the GPU: white edges on black, three planes.
    stages.push_back(stage(
        "edges", "edge-detect", Json::array({port("read")}),
        {{"method", "canny"},
         {"low_threshold", jget(job.params, "low_threshold", 100.0)},
         {"high_threshold", jget(job.params, "high_threshold", 200.0)},
         {"aperture", jget(job.params, "aperture", 3)},
         {"l2_gradient", jget(job.params, "l2_gradient", false)},
         {"channels", jget<std::string>(job.params, "channels", "color")},
         {"invert", jget(job.params, "invert", false)},
         {"output_channels", 3}}));
    last = "edges";
  } else if (clay) {
    // A 2-D CLAY MODEL (the plugin's clay.h): people's normals by the
    // job's model (Sapiens 2's normal-estimate), the rest's by a depth
    // model's depth -- per frame, its scale nothing to the normals; the
    // picture beside both, for Vision's person mask.
    const auto subject = jget<std::string>(job.params, "subject", "people");
    const bool people = subject != "scene";
    const bool scene = subject != "people";
    const auto depth_dir = subject == "scene"
        ? job.model.dir.string()
        : jget<std::string>(job.params, "depth_dir", "");
    if (scene && depth_dir.empty()) {
      return make_error(Code::InvalidArgument,
                        "a clay model of the scene needs a depth model");
    }
    Json clay_in = Json::array({port("read")});
    if (people) {
      stages.push_back(stage(
          "normals", "normal-estimate", Json::array({port("read")}),
          merged({{"hf_dir", job.model.dir.string()}}, accel_of(job))));
      clay_in.push_back(port("normals"));
    } else {
      clay_in.push_back(unwired());
    }
    if (scene) {
      // One frame at a time: a window held ahead would wait on the clay,
      // which reads its picture beside it.
      stages.push_back(stage("depth-config", "depth-pro2-model-config",
                             Json::array(),
                             {{"focal_dir", "none"},
                              {"video_mode", "unbuffered"}}));
      stages.push_back(stage(
          "depth", "depth-estimate",
          Json::array({port("read"), unwired(), port("depth-config")}),
          {{"hf_dir", depth_dir}, {"mode", clip ? "video" : "picture"}}));
      clay_in.push_back(port("depth"));
    }
    stages.push_back(stage(
        "clay", ex::kClayType, std::move(clay_in),
        {{ex::kClayLight, jget<std::string>(job.params, "light", "left")},
         {ex::kClayVideo, clip}}));
    last = "clay";
  } else if (depth) {
    // No focal length estimated: a guide is the depth's shape, and a
    // relative depth draws the same grey (scaled by its own near end).
    const int window = std::clamp(jget(job.params, "window", 16), 2, 64);
    stages.push_back(stage(
        "depth-config", "depth-pro2-model-config", Json::array(),
        {{"focal_dir", "none"},
         {"video_mode", jget<std::string>(job.params, "video_mode",
                                          "buffered")},
         {"window", window},
         {"overlap", std::max(1, window / 4)}}));
    stages.push_back(stage(
        "depth", "depth-estimate",
        Json::array({port("read"), unwired(), port("depth-config")}),
        merged({{"hf_dir", job.model.dir.string()},
                {"mode", clip ? "video" : "picture"}},
               accel_of(job))));
    if (jget<std::string>(job.params, "look", "gray") == "color") {
      // Turbo's colours, vpipe's own (port 2): to look at, not to guide.
      last = "depth";
      last_port = 2;
    } else {
      stages.push_back(stage("map", ex::kDepthMapType,
                             Json::array({port("depth", 1)}),
                             Json::object()));
      last = "map";
    }
  } else {
    const auto detector = jget<std::string>(job.params, "detector_path", "");
    const bool rtmw = jget<std::string>(job.params, "family", "") == "rtmw";
    const double conf = jget(job.params, "confidence", 0.3);
    std::string boxes;
    if (!detector.empty()) {
      stages.push_back(stage("detect", "yolo-detection",
                             Json::array({port("read")}),
                             {{"model_path", detector},
                              {"confidence_threshold", conf}}));
      boxes = "detect";
      if (clip) {
        stages.push_back(stage("track", "byte-track",
                               Json::array({port("detect")}),
                               Json::object()));
        boxes = "track";
      }
    }
    stages.push_back(stage(
        "pose-config",
        rtmw ? "rtmw-pose-model-config" : "sapiens-pose-model-config",
        Json::array(),
        {{"flip_test", jget(job.params, "flip_test", rtmw)},
         {"batch", std::clamp(jget(job.params, "batch", 4), 1, 16)}}));
    // A folder of several checkpoints (the gated mirror): its file.
    fs::path at = job.model.dir;
    if (const auto f = jget<std::string>(job.params, "checkpoint", "");
        !f.empty() && fs::exists(at / f)) {
      at /= f;
    }
    // `keypoint_score` is on 0...1 whatever the model: its scores are
    // scaled so by the tidy stage below (the plugin's pose-tidy.h).
    // pose-estimate's own cut (its overlay, unused here) on its scale.
    const double kp = jget(job.params, "keypoint_score", 0.3);
    const double scale = jget(job.params, "score_scale", 1.0);
    Json pose_cfg = {{"hf_dir", at.string()},
                     {"min_box_score", conf},
                     {"min_keypoint_score", kp / scale}};
    if (!rtmw) {
      pose_cfg.update(accel_of(job));
    }
    stages.push_back(stage(
        "pose", "pose-estimate",
        Json::array({port("read"), boxes.empty() ? unwired() : port(boxes),
                     port("pose-config")}),
        std::move(pose_cfg)));
    const bool over = jget<std::string>(job.params, "over", "black") ==
                      "picture";
    // Every pose guide's records TIDIED first: scores on 0...1, a
    // sprawled hand -- a hidden one guessed -- taken out (pose-tidy.h).
    stages.push_back(stage("tidy", ex::kPoseTidyType,
                           Json::array({port("pose")}),
                           {{ex::kPoseTidyScale, scale}}));
    Json draw_in = Json::array({port("tidy")});
    if (over) { draw_in.push_back(port("read")); }
    if (jget(job.params, "mirror", false)) {
      // A dancer and their mirror (the plugin's mirror-pose.h): the
      // reflection's readout taken out, the kept one filled from it. The
      // pictures pass through it, held as its records are.
      Json mirror_in = Json::array({port("tidy")});
      if (over) { mirror_in.push_back(port("read")); }
      stages.push_back(stage(
          "mirror", ex::kMirrorPoseType, std::move(mirror_in),
          {{ex::kMirrorPoseWindow,
            std::clamp(jget(job.params, "mirror_window", 90), 1, 900)},
           {ex::kMirrorPoseScore, kp}}));
      draw_in = Json::array({port("mirror")});
      if (over) { draw_in.push_back(port("mirror", 1)); }
    }
    stages.push_back(stage(
        "draw", "skeleton-to-video", std::move(draw_in),
        {{"style", jget<std::string>(job.params, "style", "openpose")},
         {"width", size.width},
         {"height", size.height},
         {"background", "#000000"},
         {"min_keypoint_score", kp},
         {"body", jget(job.params, "body", true)},
         {"hands", jget(job.params, "hands", true)},
         {"face", jget(job.params, "face", true)},
         {"feet", jget(job.params, "feet", false)},
         {"line_scale", jget(job.params, "line_scale", 1.0)}}));
    last = "draw";
  }
  if (clip) {
    stages.push_back(stage("write", "avf-save-video",
                           Json::array({port(last, last_port)}),
                           {{"path", g.output.string()},
                            {"codec", kept.codec},
                            {"alpha", "drop"},
                            {"fps", fps},
                            {"frames", g.frames}}));
  } else {
    stages.push_back(stage("write", "save-image",
                           Json::array({port(last, last_port)}),
                           {{"path", g.output.string()},
                            {"format", "png"},
                            {"bit_depth", 8}}));
  }
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_regenerate_video(const JobSpec& job)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Video) {
    return make_error(Code::InvalidArgument,
                      "a regenerate takes one clip (role \"source\")");
  }
  if (job.model.regenerate_lora.empty() ||
      job.model.latent_upscaler.empty()) {
    return make_error(Code::InvalidArgument,
                      "a regenerate needs the refiner's files");
  }
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  const Json enc = jget(job.params, "encode", Json::object());
  const int ew = jget(enc, "width", 0);
  const int eh = jget(enc, "height", 0);
  if (W <= 0 || H <= 0 || ew <= 0 || eh <= 0) {
    return make_error(Code::InvalidArgument,
                      "a regenerate needs its size and the size it reads");
  }
  const std::string prompt = jget<std::string>(job.params, "prompt", "");
  if (prompt.empty()) {
    return make_error(Code::InvalidArgument, "prompt is empty");
  }
  const Rational rate = in.info.frame_rate.num > 0 ? in.info.frame_rate
                                                   : Rational{24, 1};
  const double fps = rate.to_double();
  const std::int64_t total = in.info.frame_count;
  const std::int64_t first = std::max<std::int64_t>(
      0, jget<std::int64_t>(job.params, "first", 0));
  std::int64_t count = jget<std::int64_t>(job.params, "count", -1);
  if (count <= 0) {
    count = total > first ? total - first : 0;
  }
  if (total > 0) {
    count = std::min(count, total - first);
  }
  if (count <= 0) {
    return make_error(Code::InvalidArgument, "the clip has no frames there");
  }

  BuiltGraph g;
  const std::string jid = job.id.str();
  const ClipFormat kept = clip_format(job);
  g.output = job.output_dir / std::format("{}.{}", jid, kept.ext);
  g.sound = kept.sound;
  fs::path written = g.output;
  if (in.info.has_audio) {
    g.video_part = job.output_dir / std::format("{}-picture.{}", jid,
                                                kept.ext);
    g.audio_part = in.path;
    g.audio_is_source = true;
    g.audio_start = static_cast<double>(first) / fps;
    g.audio_duration = static_cast<double>(count) / fps;
    written = g.video_part;
  }
  g.width = W;
  g.height = H;
  g.frames = count;

  // The clip whole, in 8-bit, upright, at its own size: the VAE reads it
  // in one beat (its posterior sampled, as the release samples a draft's).
  MovieFeed m;
  m.stage = "read";
  m.path = in.path;
  m.rate = rate;
  m.first = first;
  m.count = count;
  m.size = {in.info.frame.width, in.info.frame.height};
  m.sample = media::Sample::U8;
  const auto& c = in.info.frame.color;
  m.tags = {{"color_primaries", static_cast<int>(c.primaries)},
            {"color_transfer", static_cast<int>(c.transfer)},
            {"color_matrix", static_cast<int>(c.matrix)},
            {"color_full_range", true},
            {"fps", fps},
            {"fps_num", rate.num},
            {"fps_den", rate.den}};
  g.movie = std::move(m);

  const Json vp = jget(job.model.engine, "vpipe", Json::object());
  const Json spec = regenerate_spec(job);
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  // Fitted to the size it is read at -- its short side at most 768, as
  // the release fits a draft (cover-scaled, bilinear, centre-cropped).
  std::string fitted = "read";
  if (ew != in.info.frame.width || eh != in.info.frame.height) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port("read")}),
                           {{"width", ew}, {"height", eh}, {"fit", "crop"},
                            {"algorithm", "bilinear"}}));
    fitted = "fit";
  }
  const std::int64_t clip_mb =
      count * ew * eh * 3 / (1 << 20) + 64;
  stages.push_back(stage("stack", "temporal-stack",
                         Json::array({port(fitted)}),
                         {{"mode", "video"}, {"group_size", 0},
                          {"max_mb", clip_mb}}));
  stages.push_back(stage("encode", "vae-encode",
                         Json::array({port("stack"), port("model-select")}),
                         with_vae({{"posterior", "sample"},
                                   {"posterior_seed",
                                    jget(spec, "posterior_seed", 42)},
                                   {"unload_when_idle", "destroy"}},
                                  job)));
  // Its words, read by the model's own encoder (dropped before the
  // refine: the two never share the machine) -- in context, by its
  // reference encoder beside the clip as it was read.
  const bool ic = jget(spec, "in_context", false);
  if (!ic) {
    stages.push_back(stage("text-prompt", "text-prompt", Json::array(),
                           {{"text", prompt}}));
    stages.push_back(stage("diffusion-conditioner",
                           "diffusion-conditioner",
                           Json::array({port("text-prompt"), unwired(),
                                        port("model-select")}),
                           with_encoder(jget(vp, "conditioner",
                                             Json::object()),
                                        job)));
  }
  const std::string decoded = regenerate_stages(
      job, ic ? Json() : port("diffusion-conditioner"), port("encode"), W,
      H, static_cast<int>(count), fps,
      jget(job.params, "tuning", Json::object()), stages,
      ic ? port("stack") : Json());
  // The upscaler makes whole 32-pixel cells, rounded as Python rounds: a
  // size rounded up comes back cut to the size (its crop box), one
  // rounded down is fitted to it here.
  auto cells = [](int v) {
    return static_cast<int>(std::nearbyint(std::nearbyint(v / 32.0) * 2)) *
           16;
  };
  std::string shown = decoded;
  if (cells(W) < W || cells(H) < H) {
    stages.push_back(stage("fit-out", "image-resample",
                           Json::array({port(decoded)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    shown = "fit-out";
  }
  // Cut at the clip's own frames (the encoder pads a length the VAE does
  // not take; the refine says how many are real): a guard.
  stages.push_back(stage("tap", ex::kTapType, Json::array({port(shown)}),
                         {{ex::kTapMaxFrames, count}}));
  // The model's samples, tagged as a clip it makes is: BT.709.
  Json write = {{"path", written.string()},
                {"codec", kept.codec},
                {"alpha", "drop"},
                {"fps", fps},
                {"frames", count},
                {"color_primaries", 1},
                {"color_transfer", 1},
                {"color_matrix", 1}};
  if (!media::is_prores(kept.codec)) {
    write["quality"] = jget(vp, "quality", 0.8);
  }
  stages.push_back(stage("write", "avf-save-video",
                         Json::array({port("tap")}), std::move(write)));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

namespace {

// upscale-image by RelayVSR (the `upscale` block's `kind` "relayvsr";
// DESIGN §4f): the picture a clip of ONE frame -- its keyframe the
// frame, the decoder its 4x (or 2x) -- read as Read At says, fitted to
// the size asked by lanczos, written as an 8-bit PNG (the stage's u8
// frames: the release writes its frames so).
Result<BuiltGraph>
build_relayvsr_image(const JobSpec& job, const Json& up)
{
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  const int scale = std::max(2, jget(up, "scale", 4));
  const Json t = jget(job.params, "tuning", Json::object());
  const bool own = jget<std::string>(t, "read_at", "source") != "quarter";
  VALTZ_ASSIGN(media::PixelSize src, media::oriented_size(in.path));
  const media::PixelSize is =
      relay_input(W, H, scale, src.width, src.height, own);
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);
  g.width = W;
  g.height = H;
  // read at the size RelayVSR takes (bicubic, as its makers degrade
  // their training frames, where that is not the picture's own)
  RefFeed f;
  f.stage = "read";
  f.path = in.path;
  f.size = src;
  f.fitted = src;
  f.channels = 3;
  g.references.push_back(f);
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  std::string last = "read";
  if (is.width != src.width || is.height != src.height) {
    stages.push_back(stage("fit-in", "image-resample",
                           Json::array({port("read")}),
                           {{"width", is.width}, {"height", is.height},
                            {"fit", "stretch"}, {"algorithm", "bicubic"}}));
    last = "fit-in";
  }
  const auto seed = jget<std::int64_t>(job.params, "seed", 0);
  Json up_cfg = {{"hf_dir", job.model.dir.string()},
                 {"seed", seed > 0 ? seed : 42},
                 {"output_dtype", "u8"},
                 {"output_width", scale * is.width},
                 {"output_height", scale * is.height}};
  relay_arithmetic(job, scale, up_cfg);
  stages.push_back(stage("upscale", "relayvsr-upscale",
                         Json::array({port(last)}), std::move(up_cfg)));
  last = "upscale";
  if (scale * is.width != W || scale * is.height != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port(last)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("write", "save-image", Json::array({port(last)}),
                         {{"path", g.output.string()},
                          {"format", "png"},
                          {"bit_depth", 8}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// upscale-image by SEEDVR2: the picture read at its own size, resized by
// the stage to the size asked (even sides) and restored in one step
// (`mode` pictures), fitted to an odd size by lanczos, written as an
// 8-bit PNG (the stage's u8, as ComfyUI saves it).
Result<BuiltGraph>
build_seedvr2_image(const JobSpec& job, const Json& up)
{
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  VALTZ_ASSIGN(media::PixelSize src, media::oriented_size(in.path));
  if (src.width <= 0 || src.height <= 0) {
    return make_error(Code::InvalidArgument, "an upscale needs a picture");
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);
  g.width = W;
  g.height = H;
  RefFeed f;
  f.stage = "read";
  f.path = in.path;
  f.size = src;
  f.fitted = src;
  f.channels = 3;
  g.references.push_back(f);
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  Json cfg = seedvr2_config(job, up, W, H, true);
  const int OW = cfg["output_width"].get<int>();
  const int OH = cfg["output_height"].get<int>();
  stages.push_back(stage("upscale", "seedvr2-upscale",
                         Json::array({port("read")}), std::move(cfg)));
  std::string last = "upscale";
  if (OW != W || OH != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port(last)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("write", "save-image", Json::array({port(last)}),
                         {{"path", g.output.string()},
                          {"format", "png"},
                          {"bit_depth", 8}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// upscale-image by KANDINSKY IMAGESR 2.0 (the `upscale` block's `kind`
// "kandinsky"; vpipe's kandinsky-image-sr, DESIGN §4f): one step a
// 1024-pixel tile, the picture made at exactly one of its factors (the
// block's `factors`: 2, 4) times what it reads. Read at the picture's
// own size -- all its detail -- at the least factor that reaches the
// size asked (the largest where none does), the result fitted to that
// size by lanczos; no seed (it draws no noise), written as an 8-bit PNG
// (the stage's u8, as the release saves). Its Creativity (0-8, the
// release's presets) and the arithmetic of Settings › Upscaling go on
// the stage.
// By an ESRGAN too ("esrgan": 4x-UltraSharp on vpipe's esrgan-upscale):
// the same graph at its one factor, in windows of the block's `tile`.
Result<BuiltGraph>
build_factor_image(const JobSpec& job, const Json& up)
{
  const bool esrgan = jget<std::string>(up, "kind", "") == "esrgan";
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  VALTZ_ASSIGN(media::PixelSize src, media::oriented_size(in.path));
  if (src.width <= 0 || src.height <= 0) {
    return make_error(Code::InvalidArgument, "an upscale needs a picture");
  }
  std::vector<int> factors;
  for (const auto& f : jget(up, "factors", Json::array({2, 4}))) {
    if (f.is_number_integer() && f.get<int>() >= 1) {
      factors.push_back(f.get<int>());
    }
  }
  std::ranges::sort(factors);
  if (factors.empty()) {
    factors = {4};
  }
  const double need = std::max(static_cast<double>(W) / src.width,
                               static_cast<double>(H) / src.height);
  int factor = factors.back();
  for (const int f : factors) {
    if (f + 1e-9 >= need) {
      factor = f;
      break;
    }
  }
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);
  g.width = W;
  g.height = H;
  RefFeed f;
  f.stage = "read";
  f.path = in.path;
  f.size = src;
  f.fitted = src;
  f.channels = 3;
  g.references.push_back(f);
  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  Json up_cfg = {{"hf_dir", job.model.dir.string()},
                 {"output_dtype", "u8"}};
  if (esrgan) {
    up_cfg["tile"] = jget(up, "tile", 256);
    up_cfg["overlap"] = jget(up, "overlap", 16);
  } else {
    up_cfg["upscale_factor"] = factor;
  }
  up_cfg = merged(std::move(up_cfg), declared_of(job, "upscale"));
  const Json all = accel_of(job);
  for (const char* k : {"i8_gemm", "i8_gemm_tier", "sage_attn", "sage_pv8",
                        "ane_ffn", "ane_qkv", "ane_rows", "ane_int8",
                        "ane_int8_tier"}) {
    if (all.contains(k)) {
      up_cfg[k] = all[k];
    }
  }
  stages.push_back(stage("upscale",
                         esrgan ? "esrgan-upscale" : "kandinsky-image-sr",
                         Json::array({port("read")}), std::move(up_cfg)));
  std::string last = "upscale";
  if (factor * src.width != W || factor * src.height != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port(last)}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("write", "save-image", Json::array({port(last)}),
                         {{"path", g.output.string()},
                          {"format", "png"},
                          {"bit_depth", 8}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

}  // namespace

Result<BuiltGraph>
build_upscale_image(const JobSpec& job)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Image) {
    return make_error(Code::InvalidArgument,
                      "an upscale takes one picture (role \"source\")");
  }
  const JobInput& in = job.inputs.front();
  const int W = jget(job.params, "width", 0);
  const int H = jget(job.params, "height", 0);
  if (W <= 0 || H <= 0) {
    return make_error(Code::InvalidArgument, "an upscale needs its size");
  }
  const Json up = jget(jget(job.model.engine, "vpipe", Json::object()),
                       "upscale", Json::object());
  if (jget<std::string>(up, "kind", "") == "relayvsr") {
    return build_relayvsr_image(job, up);
  }
  if (jget<std::string>(up, "kind", "") == "seedvr2") {
    return build_seedvr2_image(job, up);
  }
  if (const auto kind = jget<std::string>(up, "kind", "");
      kind == "kandinsky" || kind == "esrgan") {
    return build_factor_image(job, up);
  }
  // The restorer's latent is in patches of two: sides of 16.
  const int grid = std::max(8, jget(up, "grid", 16));
  const int PW = ceil_to(W, grid);
  const int PH = ceil_to(H, grid);
  VALTZ_ASSIGN(media::PixelSize own, media::oriented_size(in.path));
  BuiltGraph g;
  const std::string jid = job.id.str();
  g.output = job.output_dir / std::format("{}.png", jid);
  g.width = W;
  g.height = H;
  RefFeed f;
  f.stage = "read";
  f.path = in.path;
  f.size = own;
  f.fitted = own;
  f.channels = 3;
  g.references.push_back(f);

  Json stages = Json::array();
  stages.push_back(stage("read", ex::kSourceType, Json::array(),
                         Json::object()));
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  stages.push_back(stage("upsample", "image-resample",
                         Json::array({port("read")}),
                         {{"width", PW}, {"height", PH}, {"fit", "stretch"},
                          {"algorithm", "bicubic"}}));
  // DINOv2 reads the picture (its own folder: ModelRef::encoder), the VAE
  // encodes it; the restorer takes both.
  Json cond = {{"unload_when_idle", "park"}};
  if (!job.model.encoder.empty()) {
    cond["encoder_dir"] = job.model.encoder.string();
  }
  stages.push_back(stage("condition", "diffusion-conditioner",
                         Json::array({unwired(), unwired(),
                                      port("model-select"),
                                      port("upsample")}),
                         std::move(cond)));
  stages.push_back(stage("encode", "vae-encode",
                         Json::array({port("upsample"),
                                      port("model-select")}),
                         Json::object()));
  // Its own config (catalog upscale.config_stage: vosr-model-config) --
  // Settings › Upscaling's COLOUR FIX (the release's: wavelet, adain,
  // none) and TILING: at the grid it was distilled at (tile_size unset,
  // vpipe's default) or one pass (0), the tiles' overlap.
  const std::string cfg_stage = jget<std::string>(up, "config_stage", "");
  if (!cfg_stage.empty()) {
    Json c = declared_of(job, "config");
    const bool one_pass = jget<std::string>(c, "tiles", "") == "one_pass";
    c.erase("tiles");
    if (one_pass) {
      c["tile_size"] = 0;
      c.erase("tile_overlap");
    }
    stages.push_back(stage("config", cfg_stage, Json::array(),
                           std::move(c)));
  }
  stages.push_back(stage("generate", "generate-image",
                         Json::array({port("condition"), unwired(),
                                      port("model-select"), unwired(),
                                      unwired(), port("encode"), unwired(),
                                      cfg_stage.empty() ? unwired()
                                                        : port("config")}),
                         // Settings › Upscaling's arithmetic (the
                         // recipe's tuning): int8 GEMMs, Sage, Sol.
                         merged({{"seed", jget<std::int64_t>(job.params,
                                                             "seed", 0)}},
                                accel_of(job))));
  // The colour fix runs in the decode, against the very pixels the
  // restorer saw -- the resample's -- on its color_reference input
  // (vpipe 3f640a2c; unwired, the decode went out uncorrected: the
  // release's `nofix`).
  Json decode_in = Json::array({port("generate"), port("model-select")});
  if (!cfg_stage.empty()) {
    decode_in.push_back(port("upsample"));
  }
  stages.push_back(stage("decode", "vae-decode", std::move(decode_in),
                         {{"dtype", "f16"}}));
  std::string last = "decode";
  if (PW != W || PH != H) {
    stages.push_back(stage("fit", "image-resample",
                           Json::array({port("decode")}),
                           {{"width", W}, {"height", H}, {"fit", "stretch"},
                            {"algorithm", "lanczos"}}));
    last = "fit";
  }
  stages.push_back(stage("write", "save-image", Json::array({port(last)}),
                         {{"path", g.output.string()},
                          {"format", "png"},
                          {"bit_depth", 16}}));
  g.spec = {{"id", "valtz-" + jid},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// The sound's packets (load-audio) decoded into 32 ms pieces of PCM
// (audio-to-pcm), which the voice detector (audio-segment: Silero) cuts
// into stretches of speech for the speech model (audio-transcribe:
// Qwen3-ASR), a line each to the transcript's sink; the same PCM, with
// a tagger, into AudioSet's labels every 8 s over 10 s (audio-tagging:
// BEATs) to the events' sink. A file is read faster than it plays: the
// transcriber keeps the longest PCM it can (300 s) and takes every
// stretch, however late it comes, rather than drop one.
Result<BuiltGraph>
build_transcribe(const JobSpec& job, const fs::path& wav,
                 const fs::path& voice)
{
  const auto vad = jget<std::string>(job.params, "vad_path", "");
  const auto tagger = jget<std::string>(job.params, "tagger_path", "");
  if (job.model.dir.empty() || vad.empty()) {
    return make_error(Code::InvalidArgument,
                      "a transcription needs its speech model and its "
                      "voice detector");
  }
  BuiltGraph g;
  g.transcript_sink = "transcript-sink";
  Json stages = Json::array();
  stages.push_back(stage("load", "load-audio", Json::array(),
                         {{"input_url", wav.string()}}));
  // A file decodes far faster than the voice detector reads its 32 ms
  // chunks: the PCM waits for it, a few seconds ahead at most (on the
  // default depth it ran 2048 chunks -- 65 s -- ahead, gave up, and the
  // transcription never ended: §15 0zr).
  stages.push_back(stage("pcm", "audio-to-pcm",
                         Json::array({port("load")}),
                         {{"output_sample_rate", 16000},
                          {"chunk_duration_s", 0.032},
                          {"oport_capacity", 256},
                          {"channels", 1}}));
  // The voice apart, where it is given (the music taken out): what the
  // voice detector and the speech model hear.
  const char* speech = "pcm";
  if (!voice.empty()) {
    stages.push_back(stage("load-voice", "load-audio", Json::array(),
                           {{"input_url", voice.string()}}));
    stages.push_back(stage("pcm-voice", "audio-to-pcm",
                           Json::array({port("load-voice")}),
                           {{"output_sample_rate", 16000},
                            {"chunk_duration_s", 0.032},
                            {"oport_capacity", 256},
                            {"channels", 1}}));
    speech = "pcm-voice";
  }
  stages.push_back(stage("voice", "audio-segment",
                         Json::array({port(speech)}),
                         {{"model_path", vad}}));
  Json asr = {{"hf_dir", job.model.dir.string()},
              {"pcm_buffer_s", 300.0},
              {"late_marker_skip", false}};
  if (const auto lang = jget<std::string>(job.params, "language", "");
      !lang.empty()) {
    asr["language_hint"] = lang;
  }
  stages.push_back(stage("asr", "audio-transcribe",
                         Json::array({port(speech), port("voice")}),
                         std::move(asr)));
  stages.push_back(sink(g.transcript_sink, port("asr"), false));
  if (!tagger.empty()) {
    g.events_sink = "events-sink";
    stages.push_back(stage("tags", "audio-tagging",
                           Json::array({port("pcm")}),
                           {{"model_path", tagger},
                            {"model_kind", "beats"},
                            {"top_k", 5},
                            {"score_threshold", 0.1}}));
    stages.push_back(sink(g.events_sink, port("tags"), false));
  }
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// The sound's packets (load-audio) decoded into 10 s pieces of PCM at
// the model's rate (audio-to-pcm: the wav is that rate already, two
// channels), separated as they come by vpipe's audio-separate -- MSST's
// overlapping chunks cross-faded, the output trailing the input by about
// a chunk -- its two outputs streamed to sinks of their own: what the
// model takes out (`stem`) and the mix without it (`residual`).
Result<BuiltGraph>
build_separate(const JobSpec& job, const fs::path& wav)
{
  const Json sep = jget(jget(job.model.engine, "vpipe", Json::object()),
                        "separate", Json::object());
  const int rate = jget(sep, "rate", 44100);
  if (job.model.dir.empty() || wav.empty()) {
    return make_error(Code::InvalidArgument,
                      "a separation needs its model and a sound");
  }
  BuiltGraph g;
  g.stem_sink = "stem-sink";
  g.residual_sink = "residual-sink";
  Json stages = Json::array();
  stages.push_back(stage("load", "load-audio", Json::array(),
                         {{"input_url", wav.string()}}));
  stages.push_back(stage("pcm", "audio-to-pcm",
                         Json::array({port("load")}),
                         {{"output_sample_rate", rate},
                          {"channels", 2},
                          {"chunk_duration_s", 10.0},
                          {"flush_on_eos", true}}));
  // The checkpoint by its folder and its file: one repository may hold
  // several models (BS-RoFormer Resurrection: vocals and instrumental).
  // Its YAML named where the catalog names it: one not named for its
  // checkpoint, beside another (becruily's karaoke model ships two).
  Json cfg = {{"hf_dir", job.model.dir.string()}};
  if (const auto ckpt = jget<std::string>(job.params, "checkpoint", "");
      !ckpt.empty()) {
    cfg["checkpoint"] = ckpt;
  }
  if (const auto yaml = jget<std::string>(sep, "config", "");
      !yaml.empty()) {
    cfg["config"] = yaml;
  }
  stages.push_back(stage("separate", "audio-separate",
                         Json::array({port("pcm")}), std::move(cfg)));
  stages.push_back(sink(g.stem_sink, port("separate", 0), false));
  stages.push_back(sink(g.residual_sink, port("separate", 1), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// The sound's packets (load-audio) decoded into 10 s pieces of PCM at
// the tracker's own rate (audio-to-pcm: the wav is one channel at 22050
// Hz already, so beat-track converts nothing), its beats found over the
// whole of it -- `whole`, librosa's answer for all of it; a stream's
// beats are decided as it goes and may differ near its ends -- handed
// out in seconds, 256 an object, to the beats' sink.
Result<BuiltGraph>
build_track_beats(const JobSpec& job, const fs::path& wav)
{
  if (wav.empty()) {
    return make_error(Code::InvalidArgument, "beats need a sound");
  }
  BuiltGraph g;
  g.beats_sink = "beats-sink";
  Json stages = Json::array();
  stages.push_back(stage("load", "load-audio", Json::array(),
                         {{"input_url", wav.string()}}));
  stages.push_back(stage("pcm", "audio-to-pcm",
                         Json::array({port("load")}),
                         {{"output_sample_rate", 22050},
                          {"channels", 1},
                          {"chunk_duration_s", 10.0},
                          {"flush_on_eos", true}}));
  stages.push_back(stage("beats", "beat-track", Json::array({port("pcm")}),
                         {{"mode", "whole"},
                          {"units", "time"},
                          {"channels", "mix"},
                          {"sample_rate", 22050},
                          {"group", 256}}));
  stages.push_back(sink(g.beats_sink, port("beats"), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

// The training graph as vpipe's own ready ones lay it out
// (pipelines/qwen-image-2.1-train-lora.vpipeline, minimax-h3-train-lora*,
// minimax-h3-image-train-lora-edit), each stage's config the job's
// settled keys with the folders laid on; nothing registered in vpipe's
// registry -- the adapter is Valtz's, in its models folder. By the
// model's `shape` (catalog `train`):
//
//   ""        dataset -1-> diffusion-conditioner, -0-> vae-encode
//   h3        the same on FL2VA; clips' soundtracks -3-> audio-vae-encode
//             -> train's 5; keyframe tasks' stills -4-> the conditioner's
//             ref_image, shown to Qwen3-VL as generate-video's are
//   h3-ref2va video-ref-encoder in the conditioner's place, each caption
//             its sample's Ref2VA request: its rows -0-> train's 0, its
//             references' video and audio rows -1,2-> train's 6, 7
//   h3-image  the conditioner on MiniMax-H3's text encoder (another
//             model's: `encoder_dir`); edit pairs through video-ref-
//             encoder as Ref2VA's, no soundtrack (train's 5 unwired)
//
namespace {

// A training's two ranks as train-lora takes them: the plan's
// `tensor_parallel` (DESIGN §11c) -- a share of the DiT each -- or, its
// `mode` "data", vpipe's `data_parallel` (each Mac the whole model, its
// `samples` of every step's): the key, and its value with the transport.
std::pair<std::string, Json>
train_parallel(const Json& tp)
{
  if (jget<std::string>(tp, "mode", "") == "data") {
    Json dp = {{"rank", jget(tp, "rank", 0)},
               {"ranks", jget(tp, "ranks", 2)},
               {"samples", jget(tp, "samples", Json::array({1, 1}))},
               {"transport", ex::kTpTransport},
               {"params", jget(tp, "params", Json::object())}};
    return {"data_parallel", std::move(dp)};
  }
  Json t = merged(tp, {{"transport", ex::kTpTransport}});
  t.erase("needs");
  return {"tensor_parallel", std::move(t)};
}

}  // namespace

// Previews: a still's through vae-decode into PNGs, a clip's (a clip in
// the dataset) through vae-decode, rgb-to-video and -- train's 3 -- its
// soundtrack's audio-vae-decode into an MP4.
Result<BuiltGraph>
build_train_lora(const JobSpec& job)
{
  // RANK 1 OF A RUN TRAINED SPLIT (DESIGN §11c): a train-lora stage
  // alone -- the dataset, encoded, and the run's settings are rank 0's,
  // handed over the cables -- writing only its resume state; the
  // adapter is rank 0's, whole.
  if (jget(job.params, "train_follower", false)) {
    const Json tr = jget(job.params, "train", Json::object());
    const Json tp = jget(job.params, "tensor_parallel", Json());
    const std::string out = jget<std::string>(tr, "output_dir", "");
    const std::string name = jget<std::string>(tr, "name", "");
    if (job.model.dir.empty() || out.empty() || name.empty() ||
        !tp.is_object()) {
      return make_error(Code::InvalidArgument,
                        "a training's other rank needs its model, where it "
                        "keeps its state, the run's name and its share");
    }
    BuiltGraph g;
    g.metrics_sink = "metrics-sink";
    g.checkpoint_sink = "checkpoint-sink";
    g.command_stage = "train";
    Json stages = Json::array();
    const auto [pkey, pval] = train_parallel(tp);
    stages.push_back(stage(g.command_stage, "train-lora", Json::array(),
                           {{"hf_dir", job.model.dir.string()},
                            {"output_dir", out},
                            {"name", name},
                            {"register", false},
                            {"resume", jget<std::string>(tr, "resume",
                                                         "auto")},
                            {pkey, pval}}));
    stages.push_back(sink(g.checkpoint_sink, port(g.command_stage, 1),
                          false));
    stages.push_back(sink(g.metrics_sink, port(g.command_stage, 2), false));
    g.spec = {{"id", "valtz-" + job.id.str()},
              {"stages", stages},
              {"subpipelines", Json::array()}};
    return g;
  }
  Json ds = jget(job.params, "dataset", Json::object());
  Json opt = jget(job.params, "optimizer", Json::object());
  Json tr = jget(job.params, "train", Json::object());
  if (!ds.is_object() || !opt.is_object() || !tr.is_object()) {
    return make_error(Code::InvalidArgument,
                      "a training's dataset, optimizer and train are "
                      "objects");
  }
  const std::string out = jget<std::string>(tr, "output_dir", "");
  const std::string name = jget<std::string>(tr, "name", "");
  if (job.model.dir.empty() || jget<std::string>(ds, "dir", "").empty() ||
      out.empty() || name.empty()) {
    return make_error(Code::InvalidArgument,
                      "a training needs its model, its dataset's folder, "
                      "where it goes and its name");
  }
  const std::string shape = jget<std::string>(job.params, "shape", "");
  if (!shape.empty() && shape != "h3" && shape != "h3-ref2va" &&
      shape != "h3-image") {
    return make_error(Code::Unsupported,
                      std::format("no training graph of shape '{}'", shape));
  }
  const bool h3 = !shape.empty();
  const bool clips = h3 && shape != "h3-image" &&
                     jget(job.params, "clips", false);
  const bool refs = shape == "h3-ref2va" ||
                    (shape == "h3-image" && jget(job.params, "edit", false));
  if (shape == "h3-image" && job.model.encoder.empty()) {
    return make_error(Code::InvalidArgument,
                      "MiniMax-H3-Image trains on MiniMax-H3's text "
                      "encoder, which the job does not name");
  }
  // Keyframe tasks (FL2VA's task_mix past t2va): their stills shown to
  // the conditioner too.
  bool keyframes = false;
  if (shape == "h3") {
    // A local: items() of jget's temporary dangles.
    const Json mix = jget(ds, "task_mix", Json::object());
    for (const auto& [k, v] : mix.items()) {
      keyframes = keyframes || (k != "t2va" && v.is_number() &&
                                v.get<double>() > 0);
    }
  }
  tr["register"] = false;
  // RANK 0 OF A RUN TRAINED ON TWO MACS: its share of the DiT, or of each
  // step's samples; the cables to rank 1.
  if (const Json tp = jget(job.params, "tensor_parallel", Json());
      tp.is_object()) {
    const auto [pkey, pval] = train_parallel(tp);
    tr[pkey] = pval;
  }
  BuiltGraph g;
  g.metrics_sink = "metrics-sink";
  g.checkpoint_sink = "checkpoint-sink";
  g.command_stage = "train";
  g.output = fs::path(out) / (name + ".safetensors");
  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  stages.push_back(stage("dataset", "training-dataset",
                         Json::array({port("model-select")}), ds));
  stages.push_back(stage("optimizer", "optimizer-select", Json::array(),
                         opt));
  std::string cond = "conditioner";
  if (refs) {
    cond = "video-ref-encoder";
    Json rc = {{"references_from_prompt", true}};
    if (shape == "h3-ref2va") {
      const Json fr = jget(ds, "frames", Json::array({39}));
      rc["frames"] = fr.is_array() && !fr.empty() ? fr.front() : fr;
      if (const int e = jget(job.params, "reference_short_edge", 0); e > 0) {
        rc["reference_image_short_edge"] = e;
      }
    } else {
      // The edit's posterior, as an edit graph's (vpipe's example's).
      rc["seed"] = 42;
      rc["encoder_dir"] = job.model.encoder.string();
    }
    stages.push_back(stage(cond, "video-ref-encoder",
                           Json::array({port("dataset", 1),
                                        port("model-select")}),
                           rc));
  } else {
    Json cc = Json::object();
    if (shape == "h3-image") {
      cc["encoder_dir"] = job.model.encoder.string();
    }
    Json ins = Json::array({port("dataset", 1), unwired(),
                            port("model-select")});
    if (keyframes) {
      ins.push_back(port("dataset", 4));
    }
    stages.push_back(stage(cond, "diffusion-conditioner", ins, cc));
  }
  stages.push_back(stage("vae-encode", "vae-encode",
                         Json::array({port("dataset", 0),
                                      port("model-select")}),
                         Json::object()));
  if (clips) {
    stages.push_back(stage("audio-vae-encode", "audio-vae-encode",
                           Json::array({port("dataset", 3),
                                        port("model-select")}),
                           Json::object()));
  }
  Json tin = Json::array({port(cond), port("vae-encode"),
                          port("dataset", 2), port("model-select"),
                          port("optimizer")});
  if (clips || refs) {
    tin.push_back(clips ? port("audio-vae-encode") : unwired());
  }
  if (refs) {
    tin.push_back(port(cond, 1));
    tin.push_back(port(cond, 2));
  }
  stages.push_back(stage(g.command_stage, "train-lora", tin, tr));
  stages.push_back(stage("vae-decode", "vae-decode",
                         Json::array({port(g.command_stage, 0),
                                      port("model-select")}),
                         Json::object()));
  const fs::path previews = fs::path(out) / "previews" /
      jget<std::string>(job.params, "run", "run");
  if (clips) {
    stages.push_back(stage("audio-vae-decode", "audio-vae-decode",
                           Json::array({port(g.command_stage, 3),
                                        port("model-select")}),
                           Json::object()));
    stages.push_back(stage("rgb-to-video", "rgb-to-video",
                           Json::array({port("vae-decode")}),
                           {{"fps", jget(ds, "fps", 24.0)}}));
    stages.push_back(stage("save-preview", "save-video",
                           Json::array({port("rgb-to-video"),
                                        port("audio-vae-decode")}),
                           {{"output_url", previews.string() + "-%04d.mp4"},
                            {"enable_video", true},
                            {"enable_audio", true}}));
  } else {
    stages.push_back(stage("save-preview", "save-image",
                           Json::array({port("vae-decode")}),
                           {{"path", previews.string() + "-%04d.png"},
                            {"format", "png"}}));
  }
  stages.push_back(sink(g.checkpoint_sink, port(g.command_stage, 1),
                        false));
  stages.push_back(sink(g.metrics_sink, port(g.command_stage, 2), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

namespace {

// A guide's frames, one tensor of them: what they weigh in memory as
// f16, with room (temporal-stack refuses past its `max_mb`).
int
frames_mb(const JobSpec& job, std::int64_t frames)
{
  const double mb = static_cast<double>(std::max<std::int64_t>(frames, 1)) *
                    3.0 * 2.0 * jget(job.params, "width", 0) *
                    jget(job.params, "height", 0) / (1024.0 * 1024.0);
  return std::max(256, static_cast<int>(mb) + 64);
}

}  // namespace

Result<BuiltGraph>
build_clean_decode(const JobSpec& job)
{
  const auto latent = jget<std::string>(job.params, "latent", "");
  const auto count = jget<std::int64_t>(job.params, "count", 0);
  if (job.model.dir.empty() || latent.empty() || count <= 0) {
    return make_error(Code::InvalidArgument,
                      "a guide is decoded from its latents by its model");
  }
  BuiltGraph g;
  g.output = job.output_dir / (job.id.str() + "-frames.vpt");
  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  const std::string vae = vae_source(job, stages);
  stages.push_back(stage("latent", "load-tensor", Json::array(),
                         {{"path", latent},
                          {"axis", 1},
                          {"start", jget<std::int64_t>(job.params, "start",
                                                       0)},
                          {"count", count}}));
  // A frame a beat, 0..1 (vpipe's F16 picture), stacked in order.
  stages.push_back(stage("decode", "vae-decode",
                         Json::array({port("latent"), port(vae)}),
                         with_vae({{"dtype", "f16"},
                                   {"unload_when_idle", "always"}},
                                  job)));
  stages.push_back(stage("stack", "temporal-stack",
                         Json::array({port("decode")}),
                         {{"mode", "video"}, {"group_size", 0},
                          {"max_mb", frames_mb(job, 5 * count)}}));
  stages.push_back(stage("save", "save-tensor", Json::array({port("stack")}),
                         {{"path", g.output.string()}}));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_clean_encode(const JobSpec& job)
{
  const auto frames = jget<std::string>(job.params, "frames", "");
  if (job.model.dir.empty() || frames.empty()) {
    return make_error(Code::InvalidArgument,
                      "a guide is encoded from its frames by its model");
  }
  BuiltGraph g;
  g.output = job.output_dir / (job.id.str() + "-latent.vpt");
  g.frames_stage = "frames";
  g.frames_file = frames;
  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  const std::string vae = vae_source(job, stages);
  // The frames as the engine feeds them -- f16, 0..1, exact: no file
  // re-read, no 8-bit step (the tail's own encode reads its movie's
  // bytes) -- stacked into one clip, as the tail's encode stacks its.
  stages.push_back(stage(g.frames_stage, ex::kSourceType, Json::array(),
                         Json::object()));
  stages.push_back(stage("stack", "temporal-stack",
                         Json::array({port(g.frames_stage)}),
                         {{"mode", "video"}, {"group_size", 0},
                          {"max_mb", frames_mb(job, jget<std::int64_t>(
                                                        job.params, "count",
                                                        22))}}));
  stages.push_back(stage("encode", "vae-encode",
                         Json::array({port("stack"), port(vae)}),
                         with_vae({{"unload_when_idle", "always"}}, job)));
  stages.push_back(stage("save", "save-tensor", Json::array({port("encode")}),
                         {{"path", g.output.string()}}));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_make_refmod(const JobSpec& job)
{
  if (job.model.dir.empty() || job.inputs.empty()) {
    return make_error(Code::InvalidArgument,
                      "a RefMod needs MiniMax H3's VAEs and a source");
  }
  const Json srcs = jget(job.params, "sources", Json::array());
  BuiltGraph g;
  g.output = job.output_dir / (job.id.str() + ".safetensors");
  Json stages = Json::array();
  stages.push_back(stage("model-select", "model-select", Json::array(),
                         {{"hf_dir", job.model.dir.string()}}));
  const Json vae = {{"unload_when_idle", "destroy"}};
  for (std::size_t k = 0; k < job.inputs.size(); ++k) {
    const auto& in = job.inputs[k];
    const Json s = k < srcs.size() ? srcs[k] : Json::object();
    const std::string id = std::format("src{}", k);
    const fs::path file =
        job.output_dir / std::format("{}-refmod{}.vpt", job.id.str(), k);
    RefModPart part{file, true, false};
    if (in.role == "sound") {
      // At the audio VAE's 32 kHz, stereo, its span.
      Json read = {{"input_url", in.path.string()}};
      const double start = jget(s, "start_s", 0.0);
      const double secs = jget(s, "duration_s", 0.0);
      if (start > 0) {
        read["start_s"] = start;
      }
      if (secs > 0) {
        read["duration_s"] = secs;
      }
      stages.push_back(stage(id + "-read", "load-audio", Json::array(),
                             std::move(read)));
      stages.push_back(stage(id + "-pcm", "audio-to-pcm",
                             Json::array({port(id + "-read")}),
                             {{"output_sample_rate", 32000},
                              {"channels", 2},
                              {"chunk_duration_s", 10.0},
                              {"flush_on_eos", true}}));
      Json enc = vae;
      enc["max_seconds"] = std::max(1.0, secs > 0 ? secs + 1.0 : 600.0);
      stages.push_back(stage(id, "audio-vae-encode",
                             Json::array({port(id + "-pcm"),
                                          port("model-select")}),
                             std::move(enc)));
      part.visual = false;
    } else {
      // The pixels as the pack resizes them: Lanczos, stretched onto
      // its 32-pixel grid, or -- one canvas for several -- covered and
      // centre-cropped.
      const Json fit = {{"width", jget(s, "width", 0)},
                        {"height", jget(s, "height", 0)},
                        {"fit", jget<std::string>(s, "fit", "stretch")},
                        {"algorithm", "lanczos"}};
      std::string last;
      if (in.role == "picture") {
        stages.push_back(stage(id + "-read", "load-image", Json::array(),
                               {{"url", in.path.string()},
                                {"dtype", "u8"}}));
        last = id + "-read";
      } else {
        // A clip's frames: every `step`th from `first`, `count` of them
        // -- one alone a picture.
        const std::int64_t first = jget<std::int64_t>(s, "first", 0);
        const std::int64_t step =
            std::max<std::int64_t>(1, jget<std::int64_t>(s, "step", 1));
        const std::int64_t count =
            std::max<std::int64_t>(1, jget<std::int64_t>(s, "count", 1));
        stages.push_back(stage(id + "-read", "load-video", Json::array(),
                               {{"input_url", in.path.string()},
                                {"enable_audio", false}}));
        stages.push_back(stage(id + "-rgb", "video-to-rgb",
                               Json::array({port(id + "-read")}),
                               {{"output_dtype", "u8"}}));
        stages.push_back(stage(id + "-span", "temporal-slice",
                               Json::array({port(id + "-rgb")}),
                               {{"start", first},
                                {"step", step},
                                {"end", first + step * (count - 1) + 1}}));
        last = id + "-span";
        part.video = count > 1;
      }
      stages.push_back(stage(id + "-fit", "image-resample",
                             Json::array({port(last)}), fit));
      last = id + "-fit";
      if (part.video) {
        const double mb = 3.0 * jget(s, "width", 1) * jget(s, "height", 1) *
                          static_cast<double>(jget(s, "count", 1)) /
                          (1024.0 * 1024.0);
        stages.push_back(stage(id + "-clip", "temporal-stack",
                               Json::array({port(last)}),
                               {{"mode", "video"}, {"group_size", 0},
                                {"max_mb", static_cast<int>(mb) + 64}}));
        last = id + "-clip";
      }
      stages.push_back(stage(id, "vae-encode",
                             Json::array({port(last),
                                          port("model-select")}),
                             with_vae(vae, job)));
    }
    stages.push_back(stage(id + "-save", "save-tensor",
                           Json::array({port(id)}),
                           {{"path", file.string()}}));
    g.refmod_parts.push_back(std::move(part));
  }
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_summarize_video(const JobSpec& job, media::PixelSize size)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Video) {
    return make_error(Code::InvalidArgument,
                      "a summary takes one clip (role \"source\")");
  }
  if (job.model.dir.empty() || size.width <= 0 || size.height <= 0) {
    return make_error(Code::InvalidArgument,
                      "a summary needs its model and a frame size");
  }
  // A clip's own frames may come faster than ten a second (every two of
  // a 24 fps clip: 1/12 s).
  const double every = std::max(1.0 / 120, jget(job.params, "every", 1.0));
  BuiltGraph g;
  g.summary_sink = "summary-sink";
  g.samples = SampleFeed{"frames", job.inputs.front().path, every, size};

  Json cfg = {{ex::kSummaryModel, job.model.dir.string()},
              {ex::kSummaryEvery, every},
              {ex::kSummaryLanguage,
               jget<std::string>(job.params, "language", "English")},
              {ex::kSummaryScenePrompt,
               jget<std::string>(job.params, "prompt", "") == "shots"
                   ? assist::kSummaryShotPrompt
                   : assist::kSummaryScenePrompt},
              {ex::kSummaryOverallPrompt, assist::kSummaryOverallPrompt},
              {ex::kSummaryKeepLoaded, jget(job.params, "keep_loaded", 0.0)},
              {ex::kSummaryWireWeights, true},
              {ex::kSummaryPageTokens, kHelperPageTokens},
              {ex::kSummaryMaxPages, helper_max_pages(job)}};
  // A shot told in moments too: room for them (and for a model that
  // reasons before it answers, thinking off: Qwen4's 300 tokens first).
  if (jget<std::string>(job.params, "prompt", "") == "shots") {
    cfg[ex::kSummaryMaxTokens] = 1024;
  }
  // Loaded as the helper's chat loads it, so either is handed the model
  // the other kept warm.
  if (auto mm = jget<std::string>(job.params, "mtp_model", "");
      !mm.empty()) {
    cfg[ex::kSummaryMtpModel] = mm;
  }
  if (auto dm = jget<std::string>(job.params, "draft_model", "");
      !dm.empty()) {
    cfg[ex::kSummaryDraftModel] = dm;
    cfg[ex::kSummaryDraftBits] = jget(job.params, "draft_bits", 8);
  }
  if (const auto mb = jget<std::int64_t>(job.params, "memory_limit_mb", 0);
      mb > 0) {
    cfg[ex::kSummaryMemoryLimitMb] = mb;
  }
  if (const auto mb = jget<std::int64_t>(job.params, "expert_cache_mb", 0);
      mb > 0) {
    cfg[ex::kSummaryExpertCacheMb] = mb;
  }
  if (jget(job.params, "ngram_resident", false)) {
    cfg[ex::kSummaryNgramResident] = true;
  }
  if (const auto d = jget<std::string>(job.params, "compute_dtype", "");
      !d.empty()) {
    cfg[ex::kSummaryComputeDtype] = d;
  }
  // A scene's frames at most: as many as two fifths of the helper's
  // context holds, up to 512 -- no lower cap of our own (24 once, from a
  // small context's day: read at eight a second, a shot got three seconds
  // of it). A Qwen3-VL tower merges two frames into one block (vpipe's
  // VideoTurn pairs them), a token a 32 x 32 cell: 90 a frame at 576 x
  // 320, 405 at 864 x 480, 360 at 1152 x 640 (two of them one block).
  // A tower reading each frame alone (catalog video_frames: Muse
  // Glimmer's, a token a 28-pixel cell, 256 at most -- VideoTurn's frame
  // budget) counts so: two fifths of the context then hold as many
  // frames as it reads.
  std::int64_t frame_tokens = std::max<std::int64_t>(
      1, static_cast<std::int64_t>(size.width / 32) * (size.height / 32) /
             2);
  if (const Json vf = jget(job.params, "video_frames", Json());
      vf.is_object()) {
    const int cell = std::max(1, jget(vf, "cell", 32));
    const auto most = jget<std::int64_t>(vf, "most", 0);
    std::int64_t t = static_cast<std::int64_t>(
        (size.width + cell - 1) / cell) * ((size.height + cell - 1) / cell);
    if (jget(vf, "pairs", true)) { t /= 2; }
    if (most > 0) { t = std::min(t, most); }
    frame_tokens = std::max<std::int64_t>(1, t);
  }
  const std::int64_t context = static_cast<std::int64_t>(
      helper_max_pages(job)) * kHelperPageTokens;
  int scene = static_cast<int>(std::clamp<std::int64_t>(
      context * 2 / 5 / frame_tokens, 4, 512));
  // And within what the tower's processor reads of one video: Qwen3-VL's
  // video_max_pixels, its repos' 25,165,824 -- a scene's frames' pixels
  // summed (about 12,288 tokens). The model was taught on video read so:
  // past it, at twice, a shot lost its order (vpipe-plugin frame-fit.h).
  // A shot cut at given cuts keeps every frame, each shrunk to fit; a
  // scene cut where the picture changes is closed sooner instead (its
  // frames are watched as they come).
  const std::int64_t pixels = jget<std::int64_t>(
      job.params, "scene_pixels", kVideoMaxPixels);
  Json at = Json::array();
  if (const Json cuts = jget(job.params, "cuts", Json()); cuts.is_array()) {
    for (const auto& c : cuts) {
      if (c.is_number()) {
        at.push_back(c.get<double>());
      }
    }
  }
  if (!at.empty()) {
    cfg[ex::kSummaryScenePixels] = pixels;
  } else if (pixels > 0) {
    const std::int64_t fits =
        pixels / std::max<std::int64_t>(1, std::int64_t{size.width} *
                                               size.height) / 2 * 2;
    scene = static_cast<int>(std::clamp<std::int64_t>(fits, 4, scene));
  }
  if (const int sf = jget(job.params, "scene_frames", 0); sf > 0) {
    scene = sf;
  }
  cfg[ex::kSummarySceneFrames] = scene;
  // Cut where the shots begin (DESIGN §4ab), not where the picture seems
  // to change.
  if (!at.empty()) {
    cfg[ex::kSummaryCuts] = std::move(at);
  }
  // A scene's frames at least before a cut ends it: two, or a second's
  // where more come a second -- a flash, a fast turn, is not a scene.
  cfg[ex::kSummaryMinFrames] = std::max(
      2, static_cast<int>(std::lround(1.0 / every)));
  Json stages = Json::array();
  stages.push_back(stage("frames", ex::kSourceType, Json::array(),
                         Json::object()));
  Json in = Json::array({port("frames")});
  // The model's own sampler (catalog engine.vpipe.sampling), as the chat
  // has it; none, greedy.
  if (const Json smp = jget(job.params, "sampling", Json::object());
      smp.is_object() && !smp.empty()) {
    Json sc = Json::object();
    for (const char* k : {"temperature", "top_k", "top_p", "min_p",
                          "repetition_penalty", "presence_penalty"}) {
      if (smp.contains(k) && smp[k].is_number()) {
        sc[k] = smp[k];
      }
    }
    sc["seed"] = jget<std::uint64_t>(smp, "seed", 0);
    stages.push_back(stage("sampler", "sampler-select", Json::array(), sc));
    in.push_back(port("sampler"));
  }
  stages.push_back(stage("summary", ex::kSummaryType, std::move(in),
                         std::move(cfg)));
  stages.push_back(sink(g.summary_sink, port("summary"), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_detect_shots(const JobSpec& job, media::PixelSize size, double every)
{
  if (job.inputs.size() != 1 ||
      job.inputs.front().info.type != media::MediaType::Video) {
    return make_error(Code::InvalidArgument,
                      "shots are found in one clip (role \"source\")");
  }
  if (size.width <= 0 || size.height <= 0 || !(every > 0)) {
    return make_error(Code::InvalidArgument,
                      "shots need a frame size and a frame time");
  }
  BuiltGraph g;
  g.shots_sink = "shots-sink";
  g.samples = SampleFeed{"frames", job.inputs.front().path, every, size};
  Json cfg = Json::object();
  if (const double c = jget(job.params, "cut_threshold", 0.0); c > 0) {
    cfg[ex::kShotCutAt] = c;
  }
  if (const int m = jget(job.params, "min_shot_frames", 0); m > 0) {
    cfg[ex::kShotMinFrames] = m;
  }
  // The picture's area, its bars left out (vpipe-engine finds it).
  if (const Json a = jget(job.params, "area", Json()); a.is_array() &&
                                                       a.size() == 4) {
    const char* keys[] = {ex::kShotAreaX0, ex::kShotAreaY0, ex::kShotAreaX1,
                          ex::kShotAreaY1};
    for (std::size_t k = 0; k < 4; ++k) {
      cfg[keys[k]] = a[k].is_number() ? a[k].get<double>() : (k < 2 ? 0 : 1);
    }
  }
  Json stages = Json::array();
  stages.push_back(stage("frames", ex::kSourceType, Json::array(),
                         Json::object()));
  // PEOPLE, where their models are here: YOLOX finds them, ByteTrack
  // follows them, PersonViT names each across the clip's cuts (its
  // gallery) -- their records into the shot stage, which leaves their
  // boxes out of the camera and says who is in each shot.
  Json in = Json::array({port("frames")});
  const auto detector = jget<std::string>(job.params, "detector_path", "");
  const auto reid = jget<std::string>(job.params, "reid_dir", "");
  if (!detector.empty() && !reid.empty()) {
    Json det = {{"model_path", detector}, {"confidence_threshold", 0.3}};
    // CoreML's compute units: the GPU's (1) by default -- on the M5 Max
    // 6% faster a frame than CoreML's own choice (2), the Neural Engine
    // (3) slower by half; `detector_units` another.
    det["compute_units"] = jget(job.params, "detector_units", 1);
    stages.push_back(stage("detect", "yolo-detection",
                           Json::array({port("frames")}), std::move(det)));
    stages.push_back(stage("track", "byte-track",
                           Json::array({port("detect")}), Json::object()));
    stages.push_back(stage("reid", "person-reid",
                           Json::array({port("frames"), port("track")}),
                           {{"hf_dir", reid}, {"emit_embeddings", false}}));
    in.push_back(port("reid"));
  }
  stages.push_back(stage("shots", ex::kShotType, std::move(in),
                         std::move(cfg)));
  stages.push_back(sink(g.shots_sink, port("shots"), false));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_fetch_model(const JobSpec& job)
{
  auto hf_path = jget<std::string>(job.params, "hf_path", "");
  auto base = jget<std::string>(job.params, "base_path", "");
  if (hf_path.empty() || base.empty()) {
    return make_error(Code::InvalidArgument,
                      "fetch-model needs hf_path and base_path");
  }
  BuiltGraph g;
  Json cfg = {
    {"base_path", base},
    {"model_path", hf_path},
    {"verify_checksums", true},
    {"skip_existing_files", true},
  };
  // Which of the repo's models: a repo may publish several.
  if (auto v = jget<std::string>(job.params, "variant", ""); !v.empty()) {
    cfg["model_variant"] = v;
  }
  // A gated repo's access token (Controller::download_model): sent by
  // the stage as the requests' bearer, in this spec in memory only.
  if (auto t = jget<std::string>(job.params, "hf_token", ""); !t.empty()) {
    cfg["hf_token"] = t;
  }
  // Where from (Controller::download_model): a model-source name -- the
  // same model, the same folder, whichever serves it.
  if (auto s = jget<std::string>(job.params, "source", ""); !s.empty()) {
    cfg["source"] = s;
  }
  Json stages = Json::array();
  stages.push_back(stage("model-fetch", "model-fetch", Json::array(), cfg));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

Result<BuiltGraph>
build_remux(const JobSpec& job)
{
  if (job.inputs.size() != 1 || job.output_dir.empty()) {
    return make_error(Code::InvalidArgument,
                      "a remux copies one file (role \"source\") into "
                      "an output folder");
  }
  BuiltGraph g;
  const fs::path& src = job.inputs.front().path;
  g.output = job.output_dir / (src.stem().string() + ".mov");
  // A file cut short by a read error is no import: refused, not kept.
  Json cfg = {{"src_path", src.string()},
              {"dst_path", g.output.string()},
              {"format", "mov"},
              {"on_read_error", "fail"}};
  Json stages = Json::array();
  stages.push_back(stage("remux", "media-remux", Json::array(), cfg));
  g.spec = {{"id", "valtz-" + job.id.str()},
            {"stages", stages},
            {"subpipelines", Json::array()}};
  return g;
}

void
lay_parts_apart(const JobSpec& job, Json& graph)
{
  if (job.model.parts.empty() || job.model.parts_for.empty()) {
    return;
  }
  // vpipe's stages that read an H3 part from the model they are given.
  static constexpr std::string_view kReaders[] = {
      "diffusion-conditioner", "video-ref-encoder", "vae-encode",
      "vae-decode",            "audio-vae-encode",  "audio-vae-decode",
      "generate-video",        "train-lora",
  };
  // (A folder named with a trailing separator is the same folder.)
  const auto norm = [](const fs::path& p) {
    fs::path n = p.lexically_normal();
    return n.has_filename() || !n.has_parent_path() ? n : n.parent_path();
  };
  const auto ours = [&](const std::string& dir) {
    if (dir.empty()) {
      return false;
    }
    const fs::path d = norm(dir);
    return std::ranges::any_of(job.model.parts_for, [&](const auto& r) {
      return norm(r) == d;
    });
  };
  // A graph's stages, and those of the subpipelines it holds -- the
  // model-selects of every level known to all (a subpipeline's stage may
  // be wired to its parent's).
  std::set<std::string> selects;
  auto find = [&](auto& self, const Json& g) -> void {
    for (const auto& st : jget(g, "stages", Json::array())) {
      if (jget<std::string>(st, "type", "") == "model-select" &&
          ours(jget<std::string>(jget(st, "config", Json::object()),
                                 "hf_dir", ""))) {
        selects.insert(jget<std::string>(st, "id", ""));
      }
    }
    for (const auto& sub : jget(g, "subpipelines", Json::array())) {
      self(self, sub);
    }
  };
  find(find, graph);
  auto lay = [&](auto& self, Json& g) -> void {
    if (!g.is_object()) {
      return;
    }
    if (g.contains("stages") && g["stages"].is_array()) {
      for (Json& st : g["stages"]) {
        const auto type = jget<std::string>(st, "type", "");
        if (std::ranges::find(kReaders, type) == std::ranges::end(kReaders)) {
          continue;
        }
        bool reads = ours(jget<std::string>(jget(st, "config",
                                                 Json::object()),
                                            "hf_dir", ""));
        for (const auto& in : jget(st, "iports", Json::array())) {
          reads = reads ||
                  selects.contains(jget<std::string>(in, "src", ""));
        }
        if (!reads) {
          continue;
        }
        for (const auto& [part, at] : job.model.parts) {
          st["config"][part + "_dir"] = at.string();
        }
      }
    }
    if (g.contains("subpipelines") && g["subpipelines"].is_array()) {
      for (Json& sub : g["subpipelines"]) {
        self(self, sub);
      }
    }
  };
  lay(lay, graph);
}

void
untune_stages(const JobSpec& job, Json& graph)
{
  if (jget(jget(job.params, "tuning", Json::object()), "autotune", true)) {
    return;
  }
  // vpipe's stages that build a model whose kernels are tuned by timing.
  static constexpr std::string_view kTuned[] = {
      "generate-image",  "generate-video",        "generate-audio",
      "text-to-speech",  "vae-decode",            "vae-encode",
      "latent-upscale",  "diffusion-conditioner", "video-ref-encoder",
      "relayvsr-upscale", "kandinsky-image-sr", "esrgan-upscale",
      "seedvr2-upscale",
  };
  // A graph's stages, and those of the subpipelines it holds.
  auto walk = [&](auto& self, Json& g) -> void {
    if (!g.is_object()) {
      return;
    }
    if (g.contains("stages") && g["stages"].is_array()) {
      for (Json& st : g["stages"]) {
        const auto type = jget<std::string>(st, "type", "");
        if (std::ranges::find(kTuned, type) != std::ranges::end(kTuned)) {
          st["config"]["autotune"] = false;
        }
      }
    }
    if (g.contains("subpipelines") && g["subpipelines"].is_array()) {
      for (Json& sub : g["subpipelines"]) {
        self(self, sub);
      }
    }
  };
  walk(walk, graph);
}

}
