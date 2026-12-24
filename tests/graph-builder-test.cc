// The vpipe graph builder: how edit graphs are wired and sized for each
// family, straight from the built-in catalog. No engine, no models.

#include "testing.h"

#include "engine/vpipe/encoding-cache.h"
#include "engine/vpipe/graph-builder.h"
#include "engine/vpipe/guide-clean.h"
#include "engine/vpipe/job-progress.h"
#include "engine/vpipe/moving-cloud.h"
#include "engine/vpipe/photo-views.h"
#include "valtz/media/model-input.h"
#include "valtz/assist/video-summary.h"
#include "valtz/cache/cache-store.h"
#include "valtz/models/catalog.h"
#include "valtz-vpipe/exchange.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cstring>
#include <format>
#include <fstream>
#include <set>

using namespace valtz;
using namespace valtz::engine;
namespace ex = valtz::exchange;
namespace fs = std::filesystem;

namespace {

JobSpec
job_for(const std::string& model, std::string_view op)
{
  static auto cat = models::Catalog::builtin();
  JobSpec j;
  j.id = JobId::make();
  j.op = std::string(op);
  if (const auto* e = cat.ok() ? cat->find(model) : nullptr) {
    j.model.id = e->id;
    j.model.family = e->family;
    j.model.engine = e->engine;
  }
  j.model.dir = "/models/" + model;
  j.params = {{"prompt", "a scarf"}, {"steps", 20}, {"seed", 7}};
  j.output_dir = "/tmp/out";
  return j;
}

const Json*
find_stage(const Json& spec, const std::string& id)
{
  for (const auto& s : spec["stages"]) {
    if (jget<std::string>(s, "id", "") == id) {
      return &s;
    }
  }
  return nullptr;
}

std::string
src_of(const Json* stage, std::size_t port)
{
  if (!stage || !(*stage)["iports"].is_array() ||
      port >= (*stage)["iports"].size()) {
    return "<none>";
  }
  return jget<std::string>((*stage)["iports"][port], "src", "");
}

int
oport_of(const Json* stage, std::size_t port)
{
  if (!stage || !(*stage)["iports"].is_array() ||
      port >= (*stage)["iports"].size()) {
    return -1;
  }
  return jget((*stage)["iports"][port], "oport", -1);
}

// The fitted pictures the list stage gathers, in list order.
std::vector<std::string>
list_items(const Json& spec)
{
  std::vector<std::string> out;
  const Json* l = find_stage(spec, vp::kRefList);
  if (!l) {
    return out;
  }
  for (const auto& e : (*l)["iports"]) {
    out.push_back(jget<std::string>(e, "src", ""));
  }
  return out;
}

// One list, both sides: the conditioner's ref_images (6) and one
// vae-encode whose latents list (oport 1) is generate-image's
// ref_latents (8). `to_cond`: the family's text encoder sees pictures.
void
check_lists(const Json& spec, bool to_cond)
{
  const Json* lst = find_stage(spec, vp::kRefList);
  REQUIRE(lst);
  CHECK(jget<std::string>(*lst, "type", "") == "tensor-list");
  const Json* enc = find_stage(spec, vp::kRefLatents);
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0).empty());                 // no single image
  CHECK(src_of(enc, 2) == vp::kRefList);          // the list
  const Json* gen = find_stage(spec, "generate-image");
  CHECK(src_of(gen, 8) == vp::kRefLatents);
  CHECK(oport_of(gen, 8) == 1);
  CHECK(src_of(gen, 5).empty());                  // the single ports idle
  CHECK(src_of(gen, 6).empty());
  const Json* cond = find_stage(spec, "diffusion-conditioner");
  CHECK(src_of(cond, 3).empty());
  CHECK(src_of(cond, 4).empty());
  if (to_cond) {
    CHECK(src_of(cond, 6) == vp::kRefList);
  } else {
    CHECK(src_of(cond, 6) != vp::kRefList);
  }
}

Json
config_of(const Json* stage)
{
  return stage ? jget((*stage), "config", Json::object()) : Json::object();
}

const Json*
config_stage(const Json& spec)
{
  return find_stage(spec, "qwen-image-21-model-config");
}

}

// Qwen-Image 2.1, editing a BASE: the picture is fed at its own size and
// ONE Lanczos resample -- cropped to the output's frame -- feeds both the
// VLM conditioner and vae-encode; the output follows the base's shape at
// ~1 MP on a 32-pixel grid. The config stage's vision bounds cover the
// fitted picture, so the tower reads exactly what the VAE reads.
TEST(graph_builder, qwen_base_is_resampled_once_for_both_encoders)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  REQUIRE(!job.model.engine.empty());
  auto g = vp::build_image_edit(job, {{"/in/photo.heic", {4032, 3024},
                                       false, /*base=*/true}});
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 1);
  const auto& f = g->references[0];
  CHECK(f.base);
  CHECK(f.size.width == 4032);            // fed at its own size
  CHECK(f.size.height == 3024);
  CHECK(g->width == 1152);
  CHECK(g->height == 864);
  CHECK(f.fitted.width == g->width);       // fitted to the output frame
  CHECK(f.fitted.height == g->height);
  CHECK(f.channels == 3);

  const Json& spec = g->spec;
  const Json* src = find_stage(spec, f.stage);
  REQUIRE(src);
  CHECK(jget<std::string>(*src, "type", "") == exchange::kSourceType);
  const Json* fit = find_stage(spec, f.stage + "-fit");
  REQUIRE(fit);
  CHECK(jget<std::string>(*fit, "type", "") == "image-resample");
  CHECK(src_of(fit, 0) == f.stage);
  const Json fc = config_of(fit);
  CHECK(jget(fc, "width", 0) == 1152);
  CHECK(jget(fc, "height", 0) == 864);
  CHECK(jget<std::string>(fc, "fit", "") == "crop");
  CHECK(jget<std::string>(fc, "algorithm", "") == "lanczos");
  // The same fitted picture into both encoders, through one list.
  CHECK(list_items(spec) == std::vector<std::string>{f.stage + "-fit"});
  check_lists(spec, /*to_cond=*/true);

  const Json cc = config_of(config_stage(spec));
  CHECK(jget(cc, "vl_max_pixels", 0) >= 1152 * 864);
  CHECK(jget(cc, "vl_pixel_budget", 0) >= 1152 * 864);
  CHECK(jget(cc, "vl_min_pixels", 1 << 30) <= 1152 * 864);
}

// SNAPPED BACK as Ideogram's edits are: the decoded result against the
// base as fitted to its frame -- the same size and framing -- every pixel
// the edit left alone put back (vpipe's diff-snapback); not with Keep
// Unchanged Pixels off, a transparent result, or no base (a composition
// of references); the Turbo alike.
TEST(graph_builder, a_qwen_image_edit_is_snapped_back_against_its_fitted_base)
{
  for (const char* id : {"qwen-image-2.1", "qwen-image-2.1-turbo"}) {
    auto job = job_for(id, kOpEditImage);
    job.params["width"] = 1024;
    job.params["height"] = 768;
    const std::vector<vp::RefImage> pics = {
        {"/in/photo.png", {1600, 1200}, false, true}};
    auto g = vp::build_image_edit(job, pics);
    REQUIRE_OK(g);
    const Json* snap = find_stage(g->spec, "snapback");
    REQUIRE(snap);
    CHECK(jget<std::string>(*snap, "type", "") == "diff-snapback");
    CHECK(src_of(snap, 0) == "vae-decode");
    CHECK(src_of(snap, 1) == "ref-0-fit");
    CHECK(!config_of(snap).contains("size_rule"));   // the same size
    // Looser than Ideogram's 15 (catalog): Qwen redraws a pixel off.
    CHECK(jget(config_of(snap), "threshold", 0.0) == 25.0);
    CHECK(src_of(find_stage(g->spec, "save-image"), 0) == "snapback");
    CHECK(g->width == 1024 && g->height == 768);
    // Still made at the size asked (not at the picture's own).
    CHECK(jget(config_of(find_stage(g->spec, "generate-image")), "width",
               0) == 1024);
    JobSpec off = job;
    off.params["tuning"] = {{"snapback", false}};
    auto o = vp::build_image_edit(off, pics);
    REQUIRE_OK(o);
    CHECK(!find_stage(o->spec, "snapback"));
    CHECK(src_of(find_stage(o->spec, "save-image"), 0) == "vae-decode");
    JobSpec clear = job;
    clear.params["transparent"] = true;
    auto c = vp::build_image_edit(clear, pics);
    REQUIRE_OK(c);
    CHECK(!find_stage(c->spec, "snapback"));
    // A base fitted under a `base_area` (smaller than the output): the
    // snapback resizes it to the picture.
    JobSpec small = job;
    small.model.engine["vpipe"]["edit"]["base_area"] = 400000;
    auto s = vp::build_image_edit(small, pics);
    REQUIRE_OK(s);
    CHECK(jget<std::string>(config_of(find_stage(s->spec, "snapback")),
                            "size_rule", "") == "fit");
    auto compose = vp::build_image_edit(
        job, {{"/in/fox.png", {512, 512}, false, /*base=*/false}});
    REQUIRE_OK(compose);
    CHECK(!find_stage(compose->spec, "snapback"));
  }
  // A picture from words is never snapped back.
  auto t2i = job_for("qwen-image-2.1", kOpGenerateImage);
  auto w = vp::build_text_to_image(t2i);
  REQUIRE_OK(w);
  CHECK(!find_stage(w->spec, "snapback"));
}

// A size asked for wins over the base's shape (the app always asks): the
// base fills that frame, centre-cropped, and the size is put on the grid.
TEST(graph_builder, qwen_edit_follows_the_size_asked_for)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  job.params["width"] = 1024;
  job.params["height"] = 1000;  // -> 992 on the 32-pixel grid
  auto g = vp::build_image_edit(job, {{"/in/photo.png", {1600, 1200},
                                       false, /*base=*/true}});
  REQUIRE_OK(g);
  CHECK(g->width == 1024);
  CHECK(g->height == 992);
  const Json fc = config_of(find_stage(g->spec, "ref-0-fit"));
  CHECK(jget(fc, "width", 0) == 1024);
  CHECK(jget(fc, "height", 0) == 992);
  CHECK(jget<std::string>(fc, "fit", "") == "crop");
}

// The base's EXIF reaches the result: a source the engine fills, into
// save-image's metadata port; and Software names Valtz. Without a base
// there is nothing to carry, and the port stays unwired.
TEST(graph_builder, base_exif_is_linked_to_the_result)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  auto g = vp::build_image_edit(job, {{"/in/photo.jpg", {1600, 1200},
                                       false, /*base=*/true}});
  REQUIRE_OK(g);
  CHECK(g->exif_from == "/in/photo.jpg");
  const Json* src = find_stage(g->spec, vp::kExifSource);
  REQUIRE(src);
  CHECK(jget<std::string>(*src, "type", "") == exchange::kSourceType);
  const Json* save = find_stage(g->spec, "save-image");
  REQUIRE(save);
  CHECK(src_of(save, 0) == "snapback");
  CHECK(src_of(save, 1) == vp::kExifSource);
  CHECK(jget<std::string>(config_of(save), "software_host", "")
            .starts_with("Valtz "));

  auto compose = vp::build_image_edit(job, {{"/in/fox.png", {512, 512},
                                             false, /*base=*/false}});
  REQUIRE_OK(compose);
  CHECK(compose->exif_from.empty());
  CHECK(!find_stage(compose->spec, vp::kExifSource));
  const Json* save2 = find_stage(compose->spec, "save-image");
  REQUIRE(save2);
  CHECK(jget(*save2, "iports", Json::array()).size() == 1);
}

// A result keeps the decoder's precision: F16 out of vae-decode, a
// 16-bit PNG out of save-image.
TEST(graph_builder, results_are_sixteen_bit)
{
  auto g = vp::build_text_to_image(job_for("qwen-image-2.1",
                                           kOpGenerateImage));
  REQUIRE_OK(g);
  const Json* dec = find_stage(g->spec, "vae-decode");
  REQUIRE(dec);
  CHECK(jget<std::string>(config_of(dec), "dtype", "") == "f16");
  const Json* save = find_stage(g->spec, "save-image");
  REQUIRE(save);
  CHECK(jget(config_of(save), "bit_depth", 0) == 16);
}

// A picture's models kept BUILT between jobs (DESIGN §4n): the engine's
// "keep_models" reaches the stages that build them -- the conditioner,
// generate-image, vae-decode -- as vpipe's `keep_loaded`; without it they
// are let go with the graph, as before.
TEST(graph_builder, a_pictures_models_are_kept_warm_as_asked)
{
  auto job = job_for("qwen-image-2.1", kOpGenerateImage);
  job.params["keep_models"] = 600.0;
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  for (const char* id : {"diffusion-conditioner", "generate-image",
                         "vae-decode"}) {
    const Json* st = find_stage(g->spec, id);
    REQUIRE(st);
    CHECK(jget(config_of(st), "keep_loaded", 0.0) == 600.0);
  }
  auto cold = vp::build_text_to_image(job_for("qwen-image-2.1",
                                              kOpGenerateImage));
  REQUIRE_OK(cold);
  const Json* gen = find_stage(cold->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "keep_loaded", -1.0) == 0.0);
}

// export-media: files in, files out. A still is read by load-image
// (F16, ImageIO; a camera RAW developed in the camera's look, or linear
// for OpenEXR) and written by save-image, its EXIF wired across -- a
// JPEG at the quality asked, vpipe's own when none is; a movie by
// avf-load-video and avf-save-video; a format for the other kind is
// refused.
// A gated repo's token reaches the fetch stage's config -- the one place
// it goes -- and a download without one has none.
TEST(graph_builder, a_fetch_carries_its_token)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpFetchModel);
  job.params = {{"hf_path", "krea/Krea-2-Turbo"}, {"base_path", "/m"},
                {"hf_token", "hf_abc"}};
  auto g = vp::build_fetch_model(job);
  REQUIRE_OK(g);
  const Json* f = find_stage(g->spec, "model-fetch");
  REQUIRE(f);
  CHECK(jget<std::string>((*f)["config"], "hf_token", "") == "hf_abc");
  job.params.erase("hf_token");
  auto plain = vp::build_fetch_model(job);
  REQUIRE_OK(plain);
  CHECK(!find_stage(plain->spec, "model-fetch")->at("config")
             .contains("hf_token"));
  CHECK(!find_stage(plain->spec, "model-fetch")->at("config")
             .contains("source"));
  // From a source named (Controller::download_model): vpipe's to read.
  job.params["source"] = "modelscope";
  auto mirror = vp::build_fetch_model(job);
  REQUIRE_OK(mirror);
  CHECK(jget<std::string>(find_stage(mirror->spec, "model-fetch")
                              ->at("config"), "source", "") == "modelscope");
}

// A transcription (DESIGN §4h): the sound as one channel at 16 kHz, the
// voice detector's spans and the PCM into the speech model, the tagger
// beside them only when it is installed; refused without the detector.
TEST(graph_builder, a_transcription_hears_one_channel)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpTranscribeAudio);
  job.model.dir = "/m/Qwen/Qwen3-ASR-0.6B";
  job.params = {{"vad_path", "/m/silero.mlpackage"},
                {"tagger_path", "/m/beats.mlpackage"},
                {"language", "English"}};
  auto g = vp::build_transcribe(job, "/tmp/x-mono.wav");
  REQUIRE_OK(g);
  const Json* load = find_stage(g->spec, "load");
  const Json* pcm = find_stage(g->spec, "pcm");
  const Json* asr = find_stage(g->spec, "asr");
  const Json* tags = find_stage(g->spec, "tags");
  REQUIRE(load && pcm && asr && tags);
  CHECK(jget<std::string>(config_of(load), "input_url", "") ==
        "/tmp/x-mono.wav");
  CHECK(jget(config_of(pcm), "channels", 0) == 1);
  CHECK(jget(config_of(pcm), "output_sample_rate", 0) == 16000);
  // Its 32 ms chunks wait for the detector: a long sound is heard whole.
  CHECK(jget(config_of(pcm), "oport_capacity", 0) > 0);
  CHECK(src_of(asr, 0) == "pcm");
  CHECK(src_of(asr, 1) == "voice");
  CHECK(jget<std::string>(config_of(asr), "hf_dir", "") ==
        "/m/Qwen/Qwen3-ASR-0.6B");
  CHECK(jget<std::string>(config_of(asr), "language_hint", "") ==
        "English");
  CHECK(jget<std::string>(config_of(tags), "model_kind", "") == "beats");
  CHECK(g->transcript_sink == "transcript-sink");
  CHECK(g->events_sink == "events-sink");
  CHECK(src_of(tags, 0) == "pcm");
  CHECK(!find_stage(g->spec, "load-voice"));

  // The VOICE apart (a separator's vocals, DESIGN §4ab): what the voice
  // detector and the speech model hear; the tagger the whole.
  auto apart = vp::build_transcribe(job, "/tmp/x-mono.wav",
                                    "/tmp/x-voice.wav");
  REQUIRE_OK(apart);
  const Json* lv = find_stage(apart->spec, "load-voice");
  REQUIRE(lv && find_stage(apart->spec, "pcm-voice"));
  CHECK(jget<std::string>(config_of(lv), "input_url", "") ==
        "/tmp/x-voice.wav");
  CHECK(src_of(find_stage(apart->spec, "asr"), 0) == "pcm-voice");
  CHECK(src_of(find_stage(apart->spec, "voice"), 0) == "pcm-voice");
  CHECK(src_of(find_stage(apart->spec, "tags"), 0) == "pcm");

  job.params.erase("tagger_path");
  job.params.erase("language");
  auto plain = vp::build_transcribe(job, "/tmp/x-mono.wav");
  REQUIRE_OK(plain);
  CHECK(!find_stage(plain->spec, "tags"));
  CHECK(plain->events_sink.empty());
  CHECK(!config_of(find_stage(plain->spec, "asr")).contains("language_hint"));

  job.params.erase("vad_path");
  CHECK(!vp::build_transcribe(job, "/tmp/x-mono.wav").ok());
}

// A song SEPARATED (DESIGN §4j): the engine's two-channel WAV read at the
// model's rate, through vpipe's audio-separate -- the checkpoint by its
// folder and its file, its YAML by the catalog's name when it gives one
// -- each output to a sink of its own, every beat kept (a source is
// written as it streams out).
TEST(graph_builder, a_song_is_separated_into_two_sinks)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpSeparateAudio);
  job.model.dir = "/m/pcunwa/BS-Roformer-Resurrection";
  job.model.engine = {{"vpipe", {{"separate", {{"rate", 44100},
                                               {"stem", "vocals"},
                                               {"residual",
                                                "accompaniment"}}}}}};
  job.params = {{"checkpoint", "BS-Roformer-Resurrection.ckpt"}};
  auto g = vp::build_separate(job, "/tmp/x-heard.wav");
  REQUIRE_OK(g);
  const Json* load = find_stage(g->spec, "load");
  const Json* pcm = find_stage(g->spec, "pcm");
  const Json* sep = find_stage(g->spec, "separate");
  const Json* stem = find_stage(g->spec, g->stem_sink);
  const Json* rest = find_stage(g->spec, g->residual_sink);
  REQUIRE(load && pcm && sep && stem && rest);
  CHECK(jget<std::string>(config_of(load), "input_url", "") ==
        "/tmp/x-heard.wav");
  CHECK(jget(config_of(pcm), "channels", 0) == 2);
  CHECK(jget(config_of(pcm), "output_sample_rate", 0) == 44100);
  CHECK(jget(config_of(pcm), "flush_on_eos", false));
  CHECK(src_of(sep, 0) == "pcm");
  CHECK(jget<std::string>(config_of(sep), "hf_dir", "") ==
        "/m/pcunwa/BS-Roformer-Resurrection");
  CHECK(jget<std::string>(config_of(sep), "checkpoint", "") ==
        "BS-Roformer-Resurrection.ckpt");
  CHECK(src_of(stem, 0) == "separate");
  CHECK(src_of(rest, 0) == "separate");
  CHECK((*stem)["iports"][0]["oport"] == 0);
  CHECK((*rest)["iports"][0]["oport"] == 1);
  CHECK(jget<std::string>(config_of(stem), "policy", "") == "queue");
  // No YAML named: vpipe finds the one named for the checkpoint.
  CHECK(!config_of(sep).contains("config"));
  CHECK(!vp::build_separate(job, "").ok());

  // becruily's karaoke model: two identical YAMLs beside its checkpoint,
  // neither named for it -- the catalog's named for vpipe.
  job.model.dir = "/m/becruily/bs-roformer-karaoke";
  job.model.engine["vpipe"]["separate"]["config"] =
      "config_karaoke_frazer_becruily.yaml";
  job.params = {{"checkpoint", "bs_roformer_karaoke_frazer_becruily.ckpt"}};
  auto lead = vp::build_separate(job, "/tmp/x-heard.wav");
  REQUIRE_OK(lead);
  const Json* ksep = find_stage(lead->spec, "separate");
  REQUIRE(ksep);
  CHECK(jget<std::string>(config_of(ksep), "config", "") ==
        "config_karaoke_frazer_becruily.yaml");
  CHECK(jget<std::string>(config_of(ksep), "checkpoint", "") ==
        "bs_roformer_karaoke_frazer_becruily.ckpt");
}

// A sound's beats (DESIGN §4v): the engine's one channel at 22050 Hz
// decoded as it is, vpipe's beat-track over the WHOLE of it (librosa's
// answer, not a stream's), in seconds, every object to a queued sink --
// no model anywhere.
TEST(graph_builder, a_sounds_beats_are_tracked_whole)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpTrackBeats);
  auto g = vp::build_track_beats(job, "/tmp/x-heard.wav");
  REQUIRE_OK(g);
  const Json* load = find_stage(g->spec, "load");
  const Json* pcm = find_stage(g->spec, "pcm");
  const Json* beats = find_stage(g->spec, "beats");
  const Json* out = find_stage(g->spec, g->beats_sink);
  REQUIRE(load && pcm && beats && out);
  CHECK(jget<std::string>(*beats, "type", "") == "beat-track");
  CHECK(jget<std::string>(config_of(load), "input_url", "") ==
        "/tmp/x-heard.wav");
  CHECK(jget(config_of(pcm), "channels", 0) == 1);
  CHECK(jget(config_of(pcm), "output_sample_rate", 0) == 22050);
  CHECK(jget(config_of(pcm), "flush_on_eos", false));
  CHECK(src_of(beats, 0) == "pcm");
  CHECK(jget<std::string>(config_of(beats), "mode", "") == "whole");
  CHECK(jget<std::string>(config_of(beats), "units", "") == "time");
  // The rate it hears is the one it is given: nothing converted inside.
  CHECK(jget(config_of(beats), "sample_rate", 0) == 22050);
  CHECK(src_of(out, 0) == "beats");
  CHECK(jget<std::string>(config_of(out), "policy", "") == "queue");
  CHECK(job.model.dir.empty());
  CHECK(!vp::build_track_beats(job, "").ok());
}

// A video summary (DESIGN §4i): the clip read sparse into a valtz-source
// at the size given, the helper's model loaded as its chat loads it (its
// drafters, its warm hold), its sampler on the stage's port, Valtz's own
// words for the scenes and the whole.
// FlashVSR, as vpipe restores a long source now: ONE STREAM across the
// groups (or overlapping clips it cuts itself), so the groups are
// consecutive -- 24, no overlap, none sent twice, the last short -- the
// denoiser is planned for the biggest beat (a clip of 41, or a stream's
// opening chunks), and the feed allows for what the encoder holds back
// before anything comes out.
TEST(graph_builder, an_upscale_streams_its_groups)
{
  JobSpec job = job_for("flashvsr", kOpUpscaleVideo);
  job.params = {{"width", 1920}, {"height", 1088}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mp4";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 960;
  in.info.frame.height = 544;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 100;
  job.inputs.push_back(in);
  auto g = vp::build_upscale_video(job);
  REQUIRE_OK(g);
  const Json* stack = find_stage(g->spec, "stack");
  const Json* enc = find_stage(g->spec, "encode");
  const Json* gen = find_stage(g->spec, "generate");
  const Json* tap = find_stage(g->spec, "tap");
  REQUIRE(stack && enc && gen && tap);
  CHECK(jget(config_of(stack), "group_size", 0) == 24);
  CHECK(jget(config_of(stack), "overlap", -1) == 0);
  CHECK(jget(config_of(enc), "clip_frames", 0) == 41);
  CHECK(jget(config_of(enc), "blend_frames", 0) == 8);
  CHECK(!config_of(enc).contains("continuity"));  // vpipe decides
  CHECK(jget(config_of(gen), "frames", 0) == 41);
  CHECK(jget(config_of(gen), "width", 0) == 1920);
  CHECK(jget(config_of(gen), "height", 0) == 1152);
  CHECK(jget(config_of(tap), ex::kTapMaxFrames, 0) == 100);
  REQUIRE(g->movie);
  CHECK(g->movie->gate.group == 24);
  CHECK(g->movie->gate.lag == 40);
  CHECK(g->movie->count == 100);
  // A bigger group: a stream's beat is its six chunks, more than a clip.
  job.params["group"] = 48;
  auto big = vp::build_upscale_video(job);
  REQUIRE_OK(big);
  CHECK(jget(config_of(find_stage(big->spec, "generate")), "frames", 0) ==
        48);
  // Nothing asked, nothing laid on: vpipe's own defaults.
  CHECK(!config_of(gen).contains("i8_gemm"));
  // Settings › Upscaling's arithmetic (the recipe's tuning) on the
  // denoiser, where FlashVSR's load reads it.
  job.params["tuning"] = {{"i8_gemm", true}, {"sage_attn", true},
                          {"sol_attn", false}};
  auto fast = vp::build_upscale_video(job);
  REQUIRE_OK(fast);
  const Json fg = config_of(find_stage(fast->spec, "generate"));
  CHECK(jget(fg, "i8_gemm", false) && jget(fg, "sage_attn", false));
  CHECK(!jget(fg, "sol_attn", true));
}

// The clips Valtz makes are kept in the project's INTERMEDIATE format
// (OutputSettings, the job's "intermediate"): each ProRes in a .mov, its
// sound joined as PCM; HEVC Main10 in an .mp4 at the clip's quality, its
// sound AAC; one not known -- a newer Valtz's -- ProRes 422 HQ. A
// generated clip and an upscaled one alike.
TEST(graph_builder, clips_are_kept_in_the_projects_intermediate_format)
{
  JobSpec clip = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  clip.params = {{"prompt", "a fox"}, {"width", 832}, {"height", 480},
                 {"frames", 39}, {"fps", 24.0}};
  JobSpec up = job_for("flashvsr", kOpUpscaleVideo);
  up.params = {{"width", 1920}, {"height", 1088}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 960;
  in.info.frame.height = 544;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 48;
  in.info.has_audio = true;
  up.inputs.push_back(in);
  struct Case {
    const char* asked;
    const char* codec;
    const char* ext;
    media::SoundCodec sound;
  };
  for (const Case& c : {
           Case{"prores4444xq", "prores4444xq", ".mov",
                media::SoundCodec::Pcm},
           Case{"prores4444", "prores4444", ".mov", media::SoundCodec::Pcm},
           Case{"prores422", "prores422", ".mov", media::SoundCodec::Pcm},
           Case{"hevc", "hevc", ".mp4", media::SoundCodec::Aac},
           Case{"dnxhr", "prores422hq", ".mov", media::SoundCodec::Pcm}}) {
    clip.params["intermediate"] = c.asked;
    auto g = vp::build_video(clip, std::nullopt);
    REQUIRE_OK(g);
    CHECK(g->output.extension() == c.ext);
    CHECK(g->video_part.extension() == c.ext);
    CHECK(g->sound == c.sound);
    const Json save = config_of(find_stage(g->spec, "save-video"));
    CHECK(jget<std::string>(save, "codec", "") == c.codec);
    CHECK(save.contains("quality") == (c.sound == media::SoundCodec::Aac));

    up.params["intermediate"] = c.asked;
    auto u = vp::build_upscale_video(up);
    REQUIRE_OK(u);
    CHECK(u->output.extension() == c.ext);
    CHECK(u->video_part.extension() == c.ext);
    CHECK(u->sound == c.sound);
    CHECK(u->audio_is_source);
    const Json write = config_of(find_stage(u->spec, "write"));
    CHECK(jget<std::string>(write, "codec", "") == c.codec);
    // Opaque: no alpha asked of the writer, so no plane in a 4444.
    CHECK(jget<std::string>(write, "alpha", "") == "drop");
    CHECK(jget<std::string>(save, "alpha", "") == "drop");
  }
}

// FlashVSR+ (Turbo, Base) restores in its own cadence -- a stream's
// opening chunk of 17 source frames, then 16 a chunk; clips of 49 -- so
// the denoiser is planned for a clip of 49 and the feed allows for 48
// held back; and its tiny decoder reads the source pictures beside each
// latent, on the encoder's second output wired to the decode's third
// input. v1.1's decode stays as vpipe's v1.1 graph has it: two inputs.
TEST(graph_builder, flashvsr_plus_restores_in_its_own_cadence)
{
  for (const char* id : {"flashvsr-plus-turbo", "flashvsr-plus-base"}) {
    JobSpec job = job_for(id, kOpUpscaleVideo);
    job.model.dir = std::string("/m/ruchangyao/FlashVSR_plus/") +
                    (std::string_view(id).ends_with("turbo") ? "turbo"
                                                             : "base");
    job.params = {{"width", 1280}, {"height", 704}};
    JobInput in;
    in.role = "source";
    in.path = "/tmp/clip.mp4";
    in.info.type = media::MediaType::Video;
    in.info.frame.width = 640;
    in.info.frame.height = 352;
    in.info.frame_rate = {24, 1};
    in.info.frame_count = 56;
    job.inputs.push_back(in);
    auto g = vp::build_upscale_video(job);
    REQUIRE_OK(g);
    const Json* sel = find_stage(g->spec, "model-select");
    const Json* enc = find_stage(g->spec, "encode");
    const Json* gen = find_stage(g->spec, "generate");
    const Json* dec = find_stage(g->spec, "decode");
    REQUIRE(sel && enc && gen && dec);
    CHECK(jget<std::string>(config_of(sel), "hf_dir", "") ==
          job.model.dir.string());
    CHECK(jget(config_of(enc), "clip_frames", 0) == 49);
    CHECK(jget(config_of(enc), "blend_frames", 0) == 8);
    CHECK(jget(config_of(gen), "frames", 0) == 49);
    CHECK(jget(config_of(gen), "width", 0) == 1280);
    CHECK(jget(config_of(gen), "height", 0) == 768);   // the 128 grid
    REQUIRE(g->movie);
    CHECK(g->movie->gate.group == 24);
    CHECK(g->movie->gate.lag == 48);
    REQUIRE((*dec)["iports"].size() == 3);
    CHECK(src_of(dec, 0) == "generate");
    CHECK(src_of(dec, 2) == "encode");
    CHECK(oport_of(dec, 2) == 1);
    // Nothing settled, nothing laid on: the release's own colour fix.
    CHECK(!config_of(enc).contains("color_fix"));
    // Settled (Settings › Upscaling, the recipe's tuning): on the encoder,
    // the stage the catalog's option names -- not on the denoiser.
    job.params["tuning"] = {{"color_fix", true}, {"i8_gemm", true}};
    auto fixed = vp::build_upscale_video(job);
    REQUIRE_OK(fixed);
    CHECK(jget(config_of(find_stage(fixed->spec, "encode")), "color_fix",
               false));
    CHECK(!config_of(find_stage(fixed->spec, "generate"))
               .contains("color_fix"));
    job.params.erase("tuning");
    // A group of 40: a stream's later beat is its 48 frames (three
    // chunks of 16), still under a clip.
    job.params["group"] = 40;
    auto big = vp::build_upscale_video(job);
    REQUIRE_OK(big);
    CHECK(jget(config_of(find_stage(big->spec, "generate")), "frames",
               0) == 49);
    job.params["group"] = 64;
    auto bigger = vp::build_upscale_video(job);
    REQUIRE_OK(bigger);
    CHECK(jget(config_of(find_stage(bigger->spec, "generate")), "frames",
               0) == 64);
  }
  JobSpec v11 = job_for("flashvsr", kOpUpscaleVideo);
  v11.params = {{"width", 1280}, {"height", 704}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mp4";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 640;
  in.info.frame.height = 352;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 56;
  v11.inputs.push_back(in);
  auto g = vp::build_upscale_video(v11);
  REQUIRE_OK(g);
  CHECK((*find_stage(g->spec, "decode"))["iports"].size() == 2);
}

// RelayVSR makes exactly four times what it reads: read at the clip's
// own size by default, the 4x frames fitted down by lanczos (or at a
// quarter of the size asked), one stage, no model-select, gated a
// keyframe's span at a time.
TEST(graph_builder, relayvsr_reads_its_own_size_and_makes_four_times)
{
  JobSpec job = job_for("relayvsr", kOpUpscaleVideo);
  job.model.dir = "/m/kopper/RelayVSR";
  job.params = {{"width", 1280}, {"height", 704}, {"count", 40},
                {"first", 8}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mp4";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 640;
  in.info.frame.height = 352;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 56;
  job.inputs.push_back(in);

  // The default: 4x of 640 x 352 made, fitted down to the size asked.
  auto g = vp::build_upscale_video(job);
  REQUIRE_OK(g);
  CHECK(find_stage(g->spec, "model-select") == nullptr);
  CHECK(find_stage(g->spec, "generate") == nullptr);
  CHECK(find_stage(g->spec, "fit-in") == nullptr);
  const Json* up = find_stage(g->spec, "upscale");
  REQUIRE(up);
  CHECK(jget<std::string>(*up, "type", "") == "relayvsr-upscale");
  CHECK(src_of(up, 0) == "read");
  CHECK(jget<std::string>(config_of(up), "hf_dir", "") ==
        "/m/kopper/RelayVSR");
  CHECK(jget(config_of(up), "window", 0) == 16);
  CHECK(jget(config_of(up), "seed", 0) == 42);   // the release's
  // The 4x frames it makes, for vpipe's plan; no arithmetic, none sent.
  CHECK(jget(config_of(up), "output_width", 0) == 2560);
  CHECK(jget(config_of(up), "output_height", 0) == 1408);
  CHECK(!config_of(up).contains("i8_gemm"));
  CHECK(!config_of(up).contains("autotune"));
  const Json* fit = find_stage(g->spec, "fit");
  REQUIRE(fit);
  CHECK(jget<std::string>(config_of(fit), "algorithm", "") == "lanczos");
  CHECK(jget(config_of(fit), "width", 0) == 1280);
  CHECK(jget(config_of(fit), "height", 0) == 704);
  CHECK(src_of(find_stage(g->spec, "tap"), 0) == "fit");
  CHECK(jget(config_of(find_stage(g->spec, "tap")), "max_frames", 0) ==
        40);
  REQUIRE(g->movie);
  CHECK(g->movie->first == 8);
  CHECK(g->movie->count == 40);
  CHECK(g->movie->size.width == 640);
  CHECK(g->movie->gate.tap == "tap");
  CHECK(g->movie->gate.group == 15);
  CHECK(g->movie->gate.lag == 16);
  CHECK(g->width == 1280 && g->height == 704);

  // A quarter of the size asked (Settings › Upscaling): read at 320 x
  // 176, four times it the size asked, nothing fitted after; a window of
  // 8 and a seed asked.
  // Settings › Upscaling's arithmetic too, Reproducibility's untuned.
  job.params["tuning"] = {{"read_at", "quarter"}, {"window", 8},
                          {"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"sage_attn", true}, {"sage_pv8", true},
                          {"ane_ffn", true}, {"ane_rows", 0.5},
                          {"autotune", false}};
  job.params["seed"] = 7;
  auto q = vp::build_upscale_video(job);
  REQUIRE_OK(q);
  vp::untune_stages(job, q->spec);
  const Json* fit_in = find_stage(q->spec, "fit-in");
  const Json* qup = find_stage(q->spec, "upscale");
  REQUIRE(fit_in && qup);
  CHECK(jget(config_of(fit_in), "width", 0) == 320);
  CHECK(jget(config_of(fit_in), "height", 0) == 176);
  CHECK(src_of(qup, 0) == "fit-in");
  CHECK(jget(config_of(qup), "window", 0) == 8);
  CHECK(jget(config_of(qup), "seed", 0) == 7);
  CHECK(jget(config_of(qup), "output_width", 0) == 1280);
  CHECK(jget(config_of(qup), "output_height", 0) == 704);
  CHECK(jget(config_of(qup), "i8_gemm", false));
  CHECK(jget<std::string>(config_of(qup), "i8_gemm_tier", "") == "token");
  CHECK(jget(config_of(qup), "sage_attn", false));
  CHECK(jget(config_of(qup), "sage_pv8", false));
  CHECK(jget(config_of(qup), "ane_ffn", false));
  CHECK(jget(config_of(qup), "ane_rows", 0.0) == 0.5);
  CHECK(!jget(config_of(qup), "autotune", true));
  CHECK(!config_of(qup).contains("read_at"));
  CHECK(find_stage(q->spec, "fit") == nullptr);
  CHECK(q->movie->gate.group == 7);
  CHECK(q->movie->gate.lag == 8);

  // Past four times: read larger than the clip, at a quarter of the size
  // asked, whatever Read At says.
  job.params.erase("tuning");
  job.params["width"] = 3200;
  job.params["height"] = 1760;
  auto big = vp::build_upscale_video(job);
  REQUIRE_OK(big);
  CHECK(jget(config_of(find_stage(big->spec, "fit-in")), "width", 0) ==
        800);
  CHECK(find_stage(big->spec, "fit") == nullptr);
}

// SeedVR2 (vpipe d6072790): the clip read at its own size, the stage
// resizing it to the size asked (even sides) and restoring it a chunk at
// a time -- no gate, no fit-in -- its transformer named by the catalog's
// block (variant, file), the template's seed, Settings › Upscaling's
// colour fix, chunk overlap and arithmetic; an odd size fitted after.
TEST(graph_builder, seedvr2_restores_a_clip_and_a_picture_at_any_scale)
{
  JobSpec job = job_for("seedvr2-3b", kOpUpscaleVideo);
  job.model.dir = "/m/Comfy-Org/SeedVR2";
  job.params = {{"width", 1280}, {"height", 704}, {"count", 40},
                {"first", 8}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mp4";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 640;
  in.info.frame.height = 352;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 56;
  job.inputs.push_back(in);
  auto g = vp::build_upscale_video(job);
  REQUIRE_OK(g);
  const Json* up = find_stage(g->spec, "upscale");
  REQUIRE(up);
  CHECK(jget<std::string>(*up, "type", "") == "seedvr2-upscale");
  CHECK(src_of(up, 0) == "read");
  CHECK(find_stage(g->spec, "fit-in") == nullptr);
  CHECK(find_stage(g->spec, "fit") == nullptr);
  const Json c = config_of(up);
  CHECK(jget<std::string>(c, "hf_dir", "") == "/m/Comfy-Org/SeedVR2");
  CHECK(jget<std::string>(c, "variant", "") == "3b");
  CHECK(jget<std::string>(c, "dit_format", "") == "fp16");
  CHECK(jget<std::string>(c, "mode", "") == "video");
  CHECK(jget(c, "output_width", 0) == 1280);
  CHECK(jget(c, "output_height", 0) == 704);
  CHECK(jget<std::int64_t>(c, "seed", 0) == 959948902156062);
  CHECK(jget<std::string>(c, "color_correction", "") == "wavelet");
  CHECK(!c.contains("temporal_overlap"));
  CHECK(!c.contains("i8_gemm"));
  CHECK(src_of(find_stage(g->spec, "tap"), 0) == "upscale");
  CHECK(jget(config_of(find_stage(g->spec, "tap")), "max_frames", 0) ==
        40);
  REQUIRE(g->movie);
  CHECK(g->movie->first == 8);
  CHECK(g->movie->count == 40);
  CHECK(g->movie->size.width == 640);
  CHECK(g->movie->gate.group == 0);   // not gated
  CHECK(g->movie->sample == media::Sample::U8);

  // An odd size: made at even sides, fitted after; its settings, a seed
  // asked, the int8 file's block, untuned.
  JobSpec i8 = job_for("seedvr2-7b-sharp-int8", kOpUpscaleVideo);
  i8.model.dir = job.model.dir;
  i8.inputs = job.inputs;
  i8.params = {{"width", 1281}, {"height", 705}, {"seed", 7},
               {"tuning", {{"color_fix", "none"}, {"temporal_overlap", 2},
                           {"weights", "int8"},
                           {"i8_gemm", true}, {"i8_gemm_tier", "token"},
                           {"sage_attn", true}, {"ane_ffn", true},
                           {"ane_qkv", true}, {"autotune", false}}}};
  auto h = vp::build_upscale_video(i8);
  REQUIRE_OK(h);
  vp::untune_stages(i8, h->spec);
  const Json hc = config_of(find_stage(h->spec, "upscale"));
  CHECK(jget<std::string>(hc, "variant", "") == "7b_sharp");
  CHECK(jget<std::string>(hc, "dit_format", "") == "int8_convrot");
  CHECK(jget(hc, "output_width", 0) == 1280);
  CHECK(jget(hc, "output_height", 0) == 704);
  CHECK(jget<std::int64_t>(hc, "seed", 0) == 7);
  CHECK(jget<std::string>(hc, "color_correction", "") == "none");
  CHECK(jget(hc, "temporal_overlap", 0) == 2);
  CHECK(jget(hc, "i8_gemm", false));
  CHECK(jget<std::string>(hc, "i8_gemm_tier", "") == "token");
  CHECK(jget(hc, "sage_attn", false));
  CHECK(jget(hc, "ane_ffn", false) && jget(hc, "ane_qkv", false));
  CHECK(!jget(hc, "autotune", true));
  CHECK(!hc.contains("weights") && !hc.contains("color_fix"));
  const Json* fit = find_stage(h->spec, "fit");
  REQUIRE(fit);
  CHECK(jget(config_of(fit), "width", 0) == 1281);
  CHECK(jget(config_of(fit), "height", 0) == 705);
  CHECK(src_of(find_stage(h->spec, "tap"), 0) == "fit");

  // A picture: one frame of its own (mode pictures), read as it is, an
  // 8-bit PNG; no chunk overlap for a picture.
  const auto png = test::temp_dir("gb-seedvr2-pic") / "pic.png";
  {
    std::vector<std::uint8_t> px(320 * 176 * 4, 120);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        px.data(), 320, 176, 8, 320 * 4, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(png.c_str()),
        static_cast<CFIndex>(std::strlen(png.c_str())), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(dst, img, nullptr);
    REQUIRE(CGImageDestinationFinalize(dst));
    CFRelease(dst);
    CFRelease(url);
    CGImageRelease(img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
  }
  JobSpec pic = job_for("seedvr2-7b", kOpUpscaleImage);
  pic.model.dir = job.model.dir;
  pic.params = {{"width", 1280}, {"height", 704},
                {"tuning", {{"temporal_overlap", 2}}}};
  JobInput pin;
  pin.role = "source";
  pin.path = png;
  pin.info.type = media::MediaType::Image;
  pin.info.frame.width = 320;
  pin.info.frame.height = 176;
  pic.inputs.push_back(pin);
  auto p = vp::build_upscale_image(pic);
  REQUIRE_OK(p);
  const Json* pup = find_stage(p->spec, "upscale");
  REQUIRE(pup);
  CHECK(jget<std::string>(*pup, "type", "") == "seedvr2-upscale");
  CHECK(jget<std::string>(config_of(pup), "mode", "") == "pictures");
  CHECK(jget<std::string>(config_of(pup), "variant", "") == "7b");
  CHECK(jget(config_of(pup), "output_width", 0) == 1280);
  CHECK(!config_of(pup).contains("temporal_overlap"));
  CHECK(find_stage(p->spec, "fit") == nullptr);
  CHECK(src_of(find_stage(p->spec, "write"), 0) == "upscale");
  REQUIRE(p->references.size() == 1);
  CHECK(p->references[0].size.width == 320);
}

// RelayVSR restores a PICTURE too: a clip of one frame through its
// stage, read as Read At says, fitted to the size by lanczos -- and its
// 2x checkpoint (Model Scale x2: a folder of ComfyUI's holding both)
// told its scale.
TEST(graph_builder, relayvsr_restores_a_picture_at_4x_or_2x)
{
  const auto png = test::temp_dir("gb-relay-pic") / "pic.png";
  {
    std::vector<std::uint8_t> px(320 * 176 * 4, 120);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        px.data(), 320, 176, 8, 320 * 4, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(png.c_str()),
        static_cast<CFIndex>(std::strlen(png.c_str())), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(dst, img, nullptr);
    REQUIRE(CGImageDestinationFinalize(dst));
    CFRelease(dst);
    CFRelease(url);
    CGImageRelease(img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
  }
  JobSpec job = job_for("relayvsr", kOpUpscaleImage);
  job.model.dir = "/m/kopper/RelayVSR";
  job.params = {{"width", 960}, {"height", 528},
                {"tuning", {{"i8_gemm", true}}}};
  JobInput in;
  in.role = "source";
  in.path = png;
  in.info.type = media::MediaType::Image;
  in.info.frame.width = 320;
  in.info.frame.height = 176;
  job.inputs.push_back(in);

  // 3x asked of the 4x model: read as it is, 1280 x 704 made, fitted.
  auto g = vp::build_upscale_image(job);
  REQUIRE_OK(g);
  CHECK(find_stage(g->spec, "generate") == nullptr);
  CHECK(find_stage(g->spec, "fit-in") == nullptr);
  const Json* up = find_stage(g->spec, "upscale");
  REQUIRE(up);
  CHECK(jget<std::string>(*up, "type", "") == "relayvsr-upscale");
  CHECK(src_of(up, 0) == "read");
  CHECK(jget(config_of(up), "output_width", 0) == 1280);
  CHECK(jget(config_of(up), "output_height", 0) == 704);
  CHECK(jget(config_of(up), "i8_gemm", false));
  CHECK(!config_of(up).contains("scale"));    // the release's: 4x alone
  CHECK(!config_of(up).contains("window"));
  const Json* fit = find_stage(g->spec, "fit");
  REQUIRE(fit);
  CHECK(jget(config_of(fit), "width", 0) == 960);
  CHECK(src_of(find_stage(g->spec, "write"), 0) == "fit");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "write")),
                          "format", "") == "png");
  REQUIRE(g->references.size() == 1);
  CHECK(g->references[0].size.width == 320);

  // The 2x checkpoint, 2x asked: 640 x 352 made, nothing fitted after.
  JobSpec x2 = job_for("relayvsr-x2", kOpUpscaleImage);
  x2.model.dir = "/m/Comfy-Org/RelayVSR";
  x2.params = {{"width", 640}, {"height", 352}};
  x2.inputs = job.inputs;
  auto h = vp::build_upscale_image(x2);
  REQUIRE_OK(h);
  const Json* up2 = find_stage(h->spec, "upscale");
  REQUIRE(up2);
  CHECK(jget(config_of(up2), "scale", 0) == 2);
  CHECK(jget<std::string>(config_of(up2), "hf_dir", "") ==
        "/m/Comfy-Org/RelayVSR");
  CHECK(jget(config_of(up2), "output_width", 0) == 640);
  CHECK(find_stage(h->spec, "fit") == nullptr);
  // ...and a quarter of the size: read at half of 1.5x's 480 x 264.
  x2.params = {{"width", 480}, {"height", 264},
               {"tuning", {{"read_at", "quarter"}}}};
  auto q = vp::build_upscale_image(x2);
  REQUIRE_OK(q);
  const Json* fin = find_stage(q->spec, "fit-in");
  REQUIRE(fin);
  CHECK(jget(config_of(fin), "width", 0) == 240);
  CHECK(jget(config_of(fin), "height", 0) == 132);
  CHECK(find_stage(q->spec, "fit") == nullptr);
}

// Kandinsky ImageSR 2.0 (vpipe's kandinsky-image-sr): the picture read at
// its own size, made at the least of its factors reaching the size asked,
// fitted to it; Creativity and the arithmetic on its stage, no seed.
TEST(graph_builder, kandinsky_restores_a_picture_at_2x_or_4x)
{
  const auto png = test::temp_dir("gb-kandinsky") / "pic.png";
  {
    std::vector<std::uint8_t> px(320 * 176 * 4, 120);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        px.data(), 320, 176, 8, 320 * 4, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(png.c_str()),
        static_cast<CFIndex>(std::strlen(png.c_str())), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(dst, img, nullptr);
    REQUIRE(CGImageDestinationFinalize(dst));
    CFRelease(dst);
    CFRelease(url);
    CGImageRelease(img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
  }
  // 4x-UltraSharp: the same graph at its one factor, no arithmetic.
  {
    JobSpec u = job_for("ultrasharp-4x", kOpUpscaleImage);
    u.model.dir = "/m/Kim2091/UltraSharp";
    JobInput in;
    in.role = "source";
    in.path = png;
    in.info.type = media::MediaType::Image;
    u.inputs.push_back(in);
    u.params = {{"width", 480}, {"height", 264}, {"seed", 7}};
    auto g = vp::build_upscale_image(u);
    REQUIRE_OK(g);
    const Json* up = find_stage(g->spec, "upscale");
    REQUIRE(up);
    CHECK(jget<std::string>(*up, "type", "") == "esrgan-upscale");
    const Json c = config_of(up);
    CHECK(jget<std::string>(c, "hf_dir", "") == "/m/Kim2091/UltraSharp");
    CHECK(jget(c, "tile", 0) == 256 && !c.contains("upscale_factor") &&
          !c.contains("i8_gemm"));
    CHECK(jget(config_of(find_stage(g->spec, "fit")), "width", 0) == 480);
    u.params = {{"width", 1280}, {"height", 704}};
    g = vp::build_upscale_image(u);
    REQUIRE_OK(g);
    CHECK(find_stage(g->spec, "fit") == nullptr);
  }
  JobSpec job = job_for("kandinsky-image-sr", kOpUpscaleImage);
  job.model.dir = "/m/kandinskylab/Kandinsky-ImageSR-2.0";
  JobInput in;
  in.role = "source";
  in.path = png;
  in.info.type = media::MediaType::Image;
  in.info.frame.width = 320;
  in.info.frame.height = 176;
  job.inputs.push_back(in);
  auto factor_for = [&](int W, int H, Json tuning) -> Json {
    job.params = {{"width", W}, {"height", H}, {"seed", 7},
                  {"tuning", std::move(tuning)}};
    auto g = vp::build_upscale_image(job);
    CHECK(g.ok());
    if (!g.ok()) {
      return Json::object();
    }
    CHECK(find_stage(g->spec, "generate") == nullptr);
    CHECK(find_stage(g->spec, "fit-in") == nullptr);
    const Json* up = find_stage(g->spec, "upscale");
    CHECK(up != nullptr);
    if (up == nullptr) {
      return Json::object();
    }
    CHECK(jget<std::string>(*up, "type", "") == "kandinsky-image-sr");
    CHECK(src_of(up, 0) == "read");
    CHECK(jget<std::string>(config_of(up), "hf_dir", "") ==
          "/m/kandinskylab/Kandinsky-ImageSR-2.0");
    CHECK(jget<std::string>(config_of(up), "output_dtype", "") == "u8");
    CHECK(!config_of(up).contains("seed"));
    CHECK(jget<std::string>(config_of(find_stage(g->spec, "write")),
                            "format", "") == "png");
    CHECK(g->references.size() == 1);
    CHECK(!g->references.empty() && g->references[0].size.width == 320);
    const Json* fit = find_stage(g->spec, "fit");
    Json out = config_of(up);
    out["fitted"] = fit ? jget(config_of(fit), "width", 0) : 0;
    out["written_from"] = src_of(find_stage(g->spec, "write"), 0);
    return out;
  };
  // 1.5x: its 2x, 640 x 352 made, fitted to 480 x 264.
  Json c = factor_for(480, 264, Json::object());
  CHECK(jget(c, "upscale_factor", 0) == 2);
  CHECK(jget(c, "fitted", 0) == 480);
  CHECK(!c.contains("creativity"));
  // Exactly 2x: nothing fitted after.
  c = factor_for(640, 352, Json::object());
  CHECK(jget(c, "upscale_factor", 0) == 2);
  CHECK(jget(c, "fitted", -1) == 0);
  CHECK(jget<std::string>(c, "written_from", "") == "upscale");
  // 3x: its 4x, 1280 x 704 fitted to 960 x 528; Creativity and the
  // arithmetic on the stage.
  c = factor_for(960, 528, {{"creativity", 6}, {"i8_gemm", true},
                            {"i8_gemm_tier", "token"}, {"ane_ffn", true},
                            {"ane_qkv", true}});
  CHECK(jget(c, "upscale_factor", 0) == 4);
  CHECK(jget(c, "fitted", 0) == 960);
  CHECK(jget(c, "creativity", 0) == 6);
  CHECK(jget(c, "i8_gemm", false));
  CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "token");
  CHECK(jget(c, "ane_qkv", false));
  // 6x: past its largest, its 4x fitted up.
  c = factor_for(1920, 1056, Json::object());
  CHECK(jget(c, "upscale_factor", 0) == 4);
  CHECK(jget(c, "fitted", 0) == 1920);
}

// RelayVSR's 2x checkpoint on a clip: its scale told the stage, the
// clip read at its own size where twice it reaches the size asked.
TEST(graph_builder, relayvsr_x2_restores_a_clip_at_twice)
{
  JobSpec job = job_for("relayvsr-x2", kOpUpscaleVideo);
  job.model.dir = "/m/Comfy-Org/RelayVSR";
  job.params = {{"width", 1280}, {"height", 704}, {"count", 40}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mp4";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 640;
  in.info.frame.height = 352;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 56;
  job.inputs.push_back(in);
  auto g = vp::build_upscale_video(job);
  REQUIRE_OK(g);
  const Json* up = find_stage(g->spec, "upscale");
  REQUIRE(up);
  CHECK(jget(config_of(up), "scale", 0) == 2);
  CHECK(jget(config_of(up), "output_width", 0) == 1280);
  CHECK(find_stage(g->spec, "fit") == nullptr);
  CHECK(find_stage(g->spec, "fit-in") == nullptr);
}

// VOSR's restorer takes the same arithmetic, Sol among it, on its
// generate stage -- the one step it was distilled for left to vpipe.
TEST(graph_builder, a_picture_upscale_runs_as_tuned)
{
  JobSpec job = job_for("vosr", kOpUpscaleImage);
  job.params = {{"width", 1280}, {"height", 704}, {"seed", 3},
                {"tuning", {{"i8_gemm", true}, {"sage_attn", false},
                            {"sol_attn", true}, {"sol_tau", 1.5}}}};
  // It reads the picture's own size from its file: a 1 x 1 PNG.
  const fs::path png = test::temp_dir("gb-upscale") / "small.png";
  {
    static const unsigned char k1x1[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00,
        0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89,
        0x00, 0x00, 0x00, 0x0a, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63,
        0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01, 0x0d, 0x0a, 0x2d, 0xb4,
        0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60,
        0x82};
    std::ofstream(png, std::ios::binary)
        .write(reinterpret_cast<const char*>(k1x1), sizeof(k1x1));
  }
  JobInput in;
  in.role = "source";
  in.path = png;
  in.info.type = media::MediaType::Image;
  in.info.frame.width = 1;
  in.info.frame.height = 1;
  job.inputs.push_back(in);
  auto g = vp::build_upscale_image(job);
  REQUIRE_OK(g);
  const Json gen = config_of(find_stage(g->spec, "generate"));
  CHECK(jget(gen, "seed", 0) == 3);
  CHECK(jget(gen, "i8_gemm", false) && jget(gen, "sol_attn", false));
  CHECK(!jget(gen, "sage_attn", true));
  CHECK(jget(gen, "sol_tau", 0.0) == 1.5);
  CHECK(!gen.contains("steps"));

  // Its own config (vosr-model-config) on generate's model_config, and
  // the colour fix's picture -- the resample's, which the restorer saw --
  // on the decode's color_reference: the release's fix (vpipe 3f640a2c;
  // unwired, the decode went out uncorrected).
  const Json* cfg = find_stage(g->spec, "config");
  REQUIRE(cfg != nullptr);
  CHECK(jget<std::string>(*cfg, "type", "") == "vosr-model-config");
  CHECK(src_of(find_stage(g->spec, "generate"), 7) == "config");
  REQUIRE((*find_stage(g->spec, "decode"))["iports"].size() == 3);
  CHECK(src_of(find_stage(g->spec, "decode"), 2) == "upsample");
  // Settings › Upscaling's values: the colour fix, the tiles.
  job.params["tuning"] = {{"color_fix", "adain"}, {"tiles", "trained"},
                          {"tile_overlap", 64}};
  g = vp::build_upscale_image(job);
  REQUIRE_OK(g);
  Json c = config_of(find_stage(g->spec, "config"));
  CHECK(jget<std::string>(c, "color_fix", "") == "adain");
  CHECK(jget(c, "tile_overlap", 0) == 64);
  CHECK(!c.contains("tile_size"));  // the trained grid: vpipe's default
  CHECK(!c.contains("tiles"));
  job.params["tuning"] = {{"color_fix", "none"}, {"tiles", "one_pass"},
                          {"tile_overlap", 64}};
  g = vp::build_upscale_image(job);
  REQUIRE_OK(g);
  c = config_of(find_stage(g->spec, "config"));
  CHECK(jget<std::string>(c, "color_fix", "") == "none");
  CHECK(jget(c, "tile_size", -1) == 0);
  CHECK(!c.contains("tile_overlap"));
}

TEST(graph_builder, a_video_summary_reads_sparse)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpSummarizeVideo);
  job.model.dir = "/m/mlx-community/Qwen3.8-27B-4bit";
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mov";
  in.info.type = media::MediaType::Video;
  job.inputs.push_back(in);
  job.params = {{"every", 2.0},
                {"language", "Simplified Chinese"},
                {"keep_loaded", 600.0},
                {"mtp_model", "/m/mtp"},
                {"draft_model", "/m/dflash"},
                {"draft_bits", 4},
                {"context_tokens", 262144},
                {"sampling", {{"temperature", 0.7}, {"top_k", 20}}}};
  auto g = vp::build_summarize_video(job, {544, 320});
  REQUIRE_OK(g);
  REQUIRE(g->samples);
  CHECK(g->samples->stage == "frames");
  CHECK(g->samples->path == fs::path("/tmp/clip.mov"));
  CHECK(g->samples->every == 2.0);
  CHECK(g->samples->size.width == 544);
  CHECK(g->samples->size.height == 320);
  const Json* frames = find_stage(g->spec, "frames");
  const Json* sum = find_stage(g->spec, "summary");
  const Json* smp = find_stage(g->spec, "sampler");
  REQUIRE(frames && sum && smp);
  CHECK(jget<std::string>(*frames, "type", "") == ex::kSourceType);
  CHECK(jget<std::string>(*sum, "type", "") == ex::kSummaryType);
  CHECK(src_of(sum, 0) == "frames");
  CHECK(src_of(sum, 1) == "sampler");
  const Json cfg = config_of(sum);
  CHECK(jget<std::string>(cfg, ex::kSummaryModel, "") ==
        "/m/mlx-community/Qwen3.8-27B-4bit");
  CHECK(jget(cfg, ex::kSummaryEvery, 0.0) == 2.0);
  CHECK(jget<std::string>(cfg, ex::kSummaryLanguage, "") ==
        "Simplified Chinese");
  CHECK(jget<std::string>(cfg, ex::kSummaryMtpModel, "") == "/m/mtp");
  CHECK(jget<std::string>(cfg, ex::kSummaryDraftModel, "") == "/m/dflash");
  CHECK(jget(cfg, ex::kSummaryDraftBits, 0) == 4);
  CHECK(jget(cfg, ex::kSummaryKeepLoaded, 0.0) == 600.0);
  CHECK(jget<std::string>(cfg, ex::kSummaryScenePrompt, "")
            .find("{start}") != std::string::npos);
  CHECK(jget<std::string>(cfg, ex::kSummaryOverallPrompt, "")
            .find("{scenes}") != std::string::npos);
  CHECK(jget(config_of(smp), "top_k", 0) == 20);
  // bf16 unless the helper computes in another (Ternary-Bonsai's f16),
  // as its chat does: one model warm for both.
  CHECK(!cfg.contains(ex::kSummaryComputeDtype));
  {
    JobSpec f16 = job;
    f16.params["compute_dtype"] = "f16";
    auto fg = vp::build_summarize_video(f16, {544, 320});
    REQUIRE_OK(fg);
    CHECK(jget<std::string>(config_of(find_stage(fg->spec, "summary")),
                            ex::kSummaryComputeDtype, "") == "f16");
    JobSpec chat = f16;
    chat.op = std::string(kOpChat);
    chat.params["text"] = "a fox";
    auto cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    CHECK(jget<std::string>(config_of(find_stage(cg->spec, "text-chat")),
                            "compute_dtype", "") == "f16");
    chat.params.erase("compute_dtype");
    cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    CHECK(!config_of(find_stage(cg->spec, "text-chat"))
               .contains("compute_dtype"));
  }
  // Its pages as the helper's chat has them: one model warm for both --
  // the model's whole context (its config's, the job's), 16 tokens a
  // page; 65,536 tokens where it says none.
  {
    JobSpec chat = job;
    chat.op = std::string(kOpChat);
    chat.params = {{"text", "a fox"}, {"context_tokens", 262144}};
    auto cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    const Json cc = config_of(find_stage(cg->spec, "text-chat"));
    CHECK(jget(cfg, ex::kSummaryPageTokens, 0) == jget(cc, "page_tokens", -1));
    CHECK(jget(cfg, ex::kSummaryMaxPages, 0) == jget(cc, "max_pages", -1));
    CHECK(jget(cc, "page_tokens", 0) * jget(cc, "max_pages", 0) == 262144);
    chat.params["context_tokens"] = 40001;
    cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    CHECK(jget(config_of(find_stage(cg->spec, "text-chat")), "max_pages",
               0) == 2501);
    chat.params.erase("context_tokens");
    cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    CHECK(jget(config_of(find_stage(cg->spec, "text-chat")), "max_pages",
               0) == 4096);
    // An agent's turn the same: its long session runs to the model's
    // limit.
    JobSpec turn = job;
    turn.op = std::string(kOpAgentTurn);
    turn.params = {{"context_tokens", 262144},
                   {"conversation",
                    {{"messages", Json::array({{{"role", "user"},
                                                {"content", "a deck"}}})}}}};
    auto tg = vp::build_agent_turn(turn);
    REQUIRE_OK(tg);
    const Json tc = config_of(find_stage(tg->spec, "text-chat"));
    CHECK(jget(tc, "page_tokens", 0) == jget(cc, "page_tokens", -1));
    CHECK(jget(tc, "max_pages", 0) == 16384);
    // Its live speed asked for (the chat's meter: stream_speed); an
    // Enhance's chat does not.
    CHECK(jget(tc, "stream_speed", false));
    CHECK(!jget(cc, "stream_speed", false));
    // No limit on what it holds unless the agent's Memory sets one; then
    // vpipe's memory_limit_mb, a summary's stage alike (DESIGN §15 0zzd).
    CHECK(!tc.contains("memory_limit_mb"));
    CHECK(!cfg.contains(ex::kSummaryMemoryLimitMb));
    turn.params["memory_limit_mb"] = 65536;
    tg = vp::build_agent_turn(turn);
    REQUIRE_OK(tg);
    CHECK(jget(config_of(find_stage(tg->spec, "text-chat")),
               "memory_limit_mb", 0) == 65536);
    chat.params["memory_limit_mb"] = 131072;
    cg = vp::build_chat(chat);
    REQUIRE_OK(cg);
    CHECK(jget(config_of(find_stage(cg->spec, "text-chat")),
               "memory_limit_mb", 0) == 131072);
    // Each picture held to a bound where the job names one (vpipe's
    // max_picture_tokens, DESIGN §15 0zzzzy): a chat's and a turn's alike.
    CHECK(!config_of(find_stage(cg->spec, "text-chat"))
               .contains("max_picture_tokens"));
    chat.params["max_picture_tokens"] = 4096;
    turn.params["max_picture_tokens"] = 4096;
    cg = vp::build_chat(chat);
    tg = vp::build_agent_turn(turn);
    REQUIRE_OK(cg);
    REQUIRE_OK(tg);
    CHECK(jget(config_of(find_stage(cg->spec, "text-chat")),
               "max_picture_tokens", 0) == 4096);
    CHECK(jget(config_of(find_stage(tg->spec, "text-chat")),
               "max_picture_tokens", 0) == 4096);
    JobSpec held = job;
    held.params["memory_limit_mb"] = 196608;
    auto hg = vp::build_summarize_video(held, {544, 320});
    REQUIRE_OK(hg);
    CHECK(jget(config_of(find_stage(hg->spec, "summary")),
               ex::kSummaryMemoryLimitMb, 0) == 196608);
  }
  CHECK(g->summary_sink == "summary-sink");
  REQUIRE(find_stage(g->spec, g->summary_sink));
  CHECK(src_of(find_stage(g->spec, g->summary_sink), 0) == "summary");

  // A scene: as many frames as two fifths of the helper's context holds,
  // two frames a block, up to 512 (262,144 tokens: 512); two at least --
  // at eight a second, a second's eight; a shorter context, fewer (two
  // fifths of 65,536 at 90 a frame: 291; of 32,768 at 360: 36). And
  // within Qwen3-VL's video_max_pixels, 25,165,824 summed: cut where the
  // picture changes, a scene of 544 x 320 closes at 144 frames, 576 x
  // 320 at 136, 1152 x 640 at 34.
  CHECK(jget(cfg, ex::kSummarySceneFrames, 0) == 144);
  CHECK(!cfg.contains(ex::kSummaryScenePixels));
  CHECK(jget(cfg, ex::kSummaryMinFrames, 0) == 2);
  {
    JobSpec dense = job;
    dense.params["every"] = 0.125;
    auto dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(dg->samples->every == 0.125);
    const Json dc = config_of(find_stage(dg->spec, "summary"));
    CHECK(jget(dc, ex::kSummaryMinFrames, 0) == 8);
    CHECK(jget(dc, ex::kSummarySceneFrames, 0) == 136);
    dense.params["every"] = 0.25;
    dense.params["context_tokens"] = 32768;
    dg = vp::build_summarize_video(dense, {1152, 640});
    REQUIRE_OK(dg);
    const Json hc = config_of(find_stage(dg->spec, "summary"));
    CHECK(jget(hc, ex::kSummaryMinFrames, 0) == 4);
    CHECK(jget(hc, ex::kSummarySceneFrames, 0) == 34);
    dense.params["context_tokens"] = 65536;
    dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 136);
    // No budget: the context's alone.
    dense.params["scene_pixels"] = 0;
    dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 291);
    dense.params["context_tokens"] = 32768;
    dg = vp::build_summarize_video(dense, {1152, 640});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 36);
    // A tower reading each frame alone (Muse Glimmer's): a token a
    // 28-pixel cell, 256 at most -- 576 x 320 is 21 x 12 = 252 a frame,
    // 104 in two fifths of 65,536; 1152 x 640 held at 256, 102.
    dense.params["context_tokens"] = 65536;
    dense.params["video_frames"] = {{"cell", 28}, {"pairs", false},
                                    {"most", 256}};
    dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 104);
    dg = vp::build_summarize_video(dense, {1152, 640});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 102);
    // Paired unless it says not (Qwen3-VL's way): 90 a frame again.
    dense.params["video_frames"] = {{"cell", 32}};
    dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(jget(config_of(find_stage(dg->spec, "summary")),
               ex::kSummarySceneFrames, 0) == 291);
    dense.params.erase("video_frames");
    dense.params.erase("scene_pixels");
    dense.params.erase("context_tokens");
    // Cut at given shots: every frame kept, each shrunk to the budget by
    // the stage -- the scene's frames the context's.
    // A clip's own frames faster than ten a second: kept so.
    dense.params["every"] = 1.0 / 12;
    dg = vp::build_summarize_video(dense, {576, 320});
    REQUIRE_OK(dg);
    CHECK(dg->samples->every == 1.0 / 12);
    dense.params["every"] = 0.25;
    dense.params["cuts"] = Json::array({4.0, 9.5});
    dense.params["context_tokens"] = 262144;
    dg = vp::build_summarize_video(dense, {864, 480});
    REQUIRE_OK(dg);
    const Json cc = config_of(find_stage(dg->spec, "summary"));
    CHECK(jget<std::int64_t>(cc, ex::kSummaryScenePixels, 0) == 25165824);
    CHECK(jget(cc, ex::kSummarySceneFrames, 0) == 512);
    dense.params.erase("cuts");
    dense.params.erase("context_tokens");
    // Portrait: the size as sampled.
    dg = vp::build_summarize_video(dense, {320, 576});
    REQUIRE_OK(dg);
    CHECK(dg->samples->size.width == 320);
    CHECK(dg->samples->size.height == 576);
  }

  // Greedy with no sampler; no clip, no frame size: refused.
  job.params.erase("sampling");
  auto greedy = vp::build_summarize_video(job, {544, 320});
  REQUIRE_OK(greedy);
  CHECK(!find_stage(greedy->spec, "sampler"));
  CHECK(!vp::build_summarize_video(job, {0, 0}).ok());
  job.inputs.clear();
  CHECK(!vp::build_summarize_video(job, {544, 320}).ok());
}

// A clip's SHOTS (DESIGN §4ab): every frame, small, into the plugin's
// shot stage, its beats to a sink -- and a summary told SHOT BY SHOT, cut
// where they begin, each described to be made again.
TEST(graph_builder, shots_are_read_from_every_frame)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpDetectShots);
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mov";
  in.info.type = media::MediaType::Video;
  job.inputs.push_back(in);
  job.params = {{"cut_threshold", 0.06}, {"min_shot_frames", 8}};
  auto g = vp::build_detect_shots(job, {256, 144}, 1.0 / 24);
  REQUIRE_OK(g);
  REQUIRE(g->samples);
  CHECK(g->samples->stage == "frames");
  CHECK(std::abs(g->samples->every - 1.0 / 24) < 1e-12);
  CHECK(g->samples->size.width == 256 && g->samples->size.height == 144);
  CHECK(g->shots_sink == "shots-sink");
  const Json* shots = find_stage(g->spec, "shots");
  const Json* sink = find_stage(g->spec, "shots-sink");
  REQUIRE(shots && sink);
  CHECK(jget<std::string>(*shots, "type", "") == ex::kShotType);
  CHECK(src_of(shots, 0) == "frames");
  CHECK(src_of(sink, 0) == "shots");
  const Json cfg = config_of(shots);
  CHECK(jget(cfg, ex::kShotCutAt, 0.0) == 0.06);
  CHECK(jget(cfg, ex::kShotMinFrames, 0) == 8);
  // Its own defaults where none is asked.
  job.params = Json::object();
  g = vp::build_detect_shots(job, {256, 144}, 1.0 / 30);
  REQUIRE_OK(g);
  CHECK(!config_of(find_stage(g->spec, "shots")).contains(ex::kShotCutAt));
  CHECK(!find_stage(g->spec, "detect"));  // no people: no second input
  // With the people models: detected (on the GPU), tracked, told apart,
  // into the shots' second port.
  job.params = {{"detector_path", "/m/yolox.mlpackage"},
                {"reid_dir", "/m/personvit"}};
  g = vp::build_detect_shots(job, {640, 360}, 1.0 / 24);
  REQUIRE_OK(g);
  const Json* det = find_stage(g->spec, "detect");
  const Json* trk = find_stage(g->spec, "track");
  const Json* reid = find_stage(g->spec, "reid");
  REQUIRE(det && trk && reid);
  CHECK(jget<std::string>(*det, "type", "") == "yolo-detection");
  CHECK(src_of(det, 0) == "frames");
  CHECK(jget<std::string>(config_of(det), "model_path", "") ==
        "/m/yolox.mlpackage");
  CHECK(jget(config_of(det), "compute_units", 0) == 1);
  CHECK(src_of(trk, 0) == "detect");
  CHECK(jget<std::string>(*reid, "type", "") == "person-reid");
  CHECK(jget<std::string>(config_of(reid), "hf_dir", "") == "/m/personvit");
  CHECK(src_of(find_stage(g->spec, "shots"), 0) == "frames");
  CHECK(src_of(find_stage(g->spec, "shots"), 1) == "reid");
  // A letterbox's picture: the stage reads it alone.
  job.params["area"] = Json::array({0.0, 0.122, 1.0, 0.878});
  g = vp::build_detect_shots(job, {640, 360}, 1.0 / 24);
  REQUIRE_OK(g);
  const Json ac = config_of(find_stage(g->spec, "shots"));
  CHECK(jget(ac, ex::kShotAreaY0, 0.0) == 0.122);
  CHECK(jget(ac, ex::kShotAreaY1, 0.0) == 0.878);
  CHECK(jget(ac, ex::kShotAreaX1, 0.0) == 1.0);
  // Not a clip: refused.
  job.inputs.front().info.type = media::MediaType::Image;
  CHECK(!vp::build_detect_shots(job, {256, 144}, 1.0 / 24).ok());

  JobSpec sum;
  sum.id = JobId::make();
  sum.op = std::string(kOpSummarizeVideo);
  sum.model.dir = "/m/mlx-community/Qwen3.5-9B";
  in.info.type = media::MediaType::Video;
  sum.inputs.push_back(in);
  sum.params = {{"every", 0.5}, {"cuts", Json::array({4.0, 6.75})},
                {"prompt", "shots"}};
  auto s = vp::build_summarize_video(sum, {544, 320});
  REQUIRE_OK(s);
  const Json sc = config_of(find_stage(s->spec, "summary"));
  CHECK(jget(sc, ex::kSummaryCuts, Json()) == Json::array({4.0, 6.75}));
  CHECK(jget<std::string>(sc, ex::kSummaryScenePrompt, "") ==
        assist::kSummaryShotPrompt);
  // Told in moments too: room for them.
  CHECK(jget(sc, ex::kSummaryMaxTokens, 0) == 1024);
  // A summary of its own: its cutter, the scene prompt.
  sum.params = {{"every", 0.5}};
  s = vp::build_summarize_video(sum, {544, 320});
  REQUIRE_OK(s);
  const Json own = config_of(find_stage(s->spec, "summary"));
  CHECK(!own.contains(ex::kSummaryCuts));
  CHECK(jget<std::string>(own, ex::kSummaryScenePrompt, "") ==
        assist::kSummaryScenePrompt);
  CHECK(!own.contains(ex::kSummaryMaxTokens));
}

TEST(graph_builder, export_graphs)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpExportMedia);
  job.output_dir = "/tmp/out";
  job.params = {{"format", "png16"}};
  JobInput still;
  still.role = "source";
  still.path = "/in/photo.jpg";
  still.info.type = media::MediaType::Image;
  job.inputs = {still};
  auto g = vp::build_export(job);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".png");
  const Json* read = find_stage(g->spec, vp::kExportRead);
  const Json* write = find_stage(g->spec, vp::kExportWrite);
  REQUIRE(read && write);
  CHECK(jget<std::string>(*read, "type", "") == "load-image");
  CHECK(jget<std::string>(config_of(read), "dtype", "") == "f16");
  CHECK(jget<std::string>(config_of(read), "alpha", "") == "drop");
  CHECK(jget<std::string>(config_of(read), "raw", "") == "rendered");
  CHECK(jget(config_of(write), "bit_depth", 0) == 16);
  CHECK(src_of(write, 1) == vp::kExportRead);   // the EXIF
  CHECK(!config_of(write).contains("quality"));

  job.params = {{"format", "jpeg"}, {"quality", 60}};
  auto j = vp::build_export(job);
  REQUIRE_OK(j);
  CHECK(j->output.extension() == ".jpg");
  const Json& jw = config_of(find_stage(j->spec, vp::kExportWrite));
  CHECK(jget<std::string>(jw, "format", "") == "jpeg");
  CHECK(jget(jw, "quality", 0) == 60);

  job.params = {{"format", "exr"}};
  auto e = vp::build_export(job);
  REQUIRE_OK(e);
  CHECK(e->output.extension() == ".exr");
  CHECK(jget<std::string>(config_of(find_stage(e->spec, vp::kExportRead)),
                          "raw", "") == "linear");
  CHECK(jget(*find_stage(e->spec, vp::kExportWrite), "iports",
             Json::array()).size() == 1);

  job.params = {{"format", "hevc10"}};
  CHECK(!vp::build_export(job).ok());  // a picture is not a video

  JobInput movie = still;
  movie.path = "/in/clip.mov";
  movie.info.type = media::MediaType::Video;
  movie.info.frame.alpha = media::AlphaMode::Straight;
  job.inputs = {movie};
  auto v = vp::build_export(job);
  REQUIRE_OK(v);
  CHECK(v->output.extension() == ".mov");
  const Json* vr = find_stage(v->spec, vp::kExportRead);
  const Json* vw = find_stage(v->spec, vp::kExportWrite);
  REQUIRE(vr && vw);
  CHECK(jget<std::string>(*vr, "type", "") == "avf-load-video");
  CHECK(jget<std::string>(config_of(vr), "alpha", "") == "keep");
  CHECK(jget<std::string>(config_of(vw), "codec", "") == "hevc");
  CHECK(!config_of(vw).contains("bitrate"));
  // Its writer's report named apart: an export runs beside a generation
  // and follows only its own (job-progress.h).
  CHECK(jget<std::string>(config_of(vw), "progress", "") ==
        vp::kExportReport);

  // Encoded as asked (engine::VideoEncoding): H.264's rate, keyframes in
  // frames at the clip's rate, no B-frames, profile, level, entropy.
  movie.info.frame_rate = {24, 1};
  job.inputs = {movie};
  VideoEncoding enc;
  enc.bitrate = 8'000'000;
  enc.max_bitrate = 12'000'000;
  enc.keyframe_seconds = 2;
  enc.b_frames = 0;
  enc.profile = "main";
  enc.level = "4.1";
  enc.entropy = "cavlc";
  CHECK(video_encoding_problem(enc, "h264").empty());
  job.params = {{"format", "h264"}, {"video", to_json(enc)}};
  auto h = vp::build_export(job);
  REQUIRE_OK(h);
  const Json& hw = config_of(find_stage(h->spec, vp::kExportWrite));
  CHECK(jget<std::string>(hw, "codec", "") == "h264");
  CHECK(jget<std::int64_t>(hw, "bitrate", 0) == 8'000'000);
  CHECK(jget<std::int64_t>(hw, "max_bitrate", 0) == 12'000'000);
  CHECK(jget(hw, "keyframe_interval", 0) == 48);
  CHECK(jget<std::string>(hw, "frame_reordering", "") == "off");
  CHECK(jget<std::string>(hw, "profile", "") == "main");
  CHECK(jget<std::string>(hw, "level", "") == "4.1");
  CHECK(jget<std::string>(hw, "entropy", "") == "cavlc");
  // A ProRes flavour, HEVC at 8 bits: the codec written.
  VideoEncoding lt;
  lt.prores = "422lt";
  CHECK(video_codec("prores422hq", lt) == "prores422lt");
  CHECK(!video_encoding_problem(lt, "prores4444").empty());
  VideoEncoding main8;
  main8.profile = "main";
  CHECK(video_codec("hevc10", main8) == "hevc8");
  // What the codec has not: refused, said why.
  VideoEncoding bad = enc;
  bad.profile = "baseline";
  bad.entropy = "cabac";
  CHECK(!video_encoding_problem(bad, "h264").empty());
  VideoEncoding rate;
  rate.bitrate = 5'000'000;
  CHECK(!video_encoding_problem(rate, "prores4444").empty());
  // Through JSON and back.
  const VideoEncoding back = video_encoding_from_json(to_json(enc));
  CHECK(back.bitrate == enc.bitrate && back.b_frames == 0 &&
        back.level == "4.1" && back.keyframe_seconds == 2);

  // A level holds frames of so many macroblocks (Table A-1's MaxFS):
  // past it VideoToolbox refuses every frame -- said, the smallest level
  // that holds it named; Automatic holds any.
  CHECK(h264_level_problem("4.1", 1920, 1080).empty());
  CHECK(h264_level_problem("4.1", 2048, 1024).empty());
  const std::string big = h264_level_problem("4.1", 2560, 1440);
  CHECK(big.find("8192 macroblocks") != std::string::npos);
  CHECK(big.find("2560 x 1440 is 14400") != std::string::npos);
  CHECK(big.find("choose level 5.0") != std::string::npos);
  CHECK(!h264_level_problem("3.1", 1920, 1080).empty());
  CHECK(h264_level_problem("3.0", 720, 576).empty());
  CHECK(h264_level_problem("", 8192, 8192).empty());
  CHECK(h264_level_problem("auto", 8192, 8192).empty());
  CHECK(h264_level_problem("5.1", 3840, 2160).empty());
  // Past every level: another codec.
  CHECK(h264_level_problem("5.2", 8192, 4320).find("HEVC") !=
        std::string::npos);
  // A side past sqrt(8 x MaxFS) macroblocks, few as they are: refused.
  CHECK(!h264_level_problem("3.0", 2048, 16).empty());
}

// A plain reference keeps its pixels: no resample to the output size,
// only padding right and bottom to the 32-pixel grid (manual, scale 1).
// A small one lowers the tower's minimum so it is not enlarged either.
TEST(graph_builder, qwen_reference_is_padded_not_resized)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  auto g = vp::build_image_edit(
      job, {{"/in/base.png", {1024, 1024}, false, true},
            {"/in/logo.png", {200, 150}, true, false}});
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 2);
  const auto& r = g->references[1];
  CHECK(!r.base);
  CHECK(r.fitted.width == 224);
  CHECK(r.fitted.height == 160);
  CHECK(r.channels == 3);
  const Json fc = config_of(find_stage(g->spec, r.stage + "-fit"));
  CHECK(jget<std::string>(fc, "fit", "") == "manual");
  CHECK(jget(fc, "scale", 0.0) == 1.0);
  CHECK(jget(fc, "width", 0) == 224);
  CHECK(jget(fc, "height", 0) == 160);
  // Base first, then the reference, in one list.
  CHECK(list_items(g->spec) ==
        (std::vector<std::string>{"ref-0-fit", r.stage + "-fit"}));
  check_lists(g->spec, /*to_cond=*/true);
  const Json cc = config_of(config_stage(g->spec));
  CHECK(jget(cc, "vl_min_pixels", 1 << 30) <= 224 * 160);
  CHECK(jget(cc, "vl_max_pixels", 0) >= 1024 * 1024);
}

// A reference larger than the model's reference area is shrunk (same
// aspect) before padding; the vision budget follows the padded size.
TEST(graph_builder, qwen_oversized_reference_is_shrunk_then_padded)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  auto g = vp::build_image_edit(job, {{"/in/big.jpg", {4000, 3000},
                                       false, false}});
  REQUIRE_OK(g);
  const auto& r = g->references[0];
  CHECK(r.fitted.width % 32 == 0);
  CHECK(r.fitted.height % 32 == 0);
  CHECK(r.fitted.width < 4000);
  CHECK(r.fitted.width >= 1152);   // ~1 MP at 4:3, before padding
  const Json fc = config_of(find_stage(g->spec, r.stage + "-fit"));
  CHECK(jget<std::string>(fc, "fit", "") == "manual");
  CHECK(jget(fc, "scale", 1.0) < 1.0);
  const Json cc = config_of(config_stage(g->spec));
  CHECK(jget(cc, "vl_pixel_budget", 0) >=
        static_cast<std::int64_t>(r.fitted.width) * r.fitted.height);
}

// No base: a new picture composed from the references, at the model's
// own size (or the one asked for) -- not at a reference's shape.
TEST(graph_builder, qwen_compose_without_a_base)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  job.params["width"] = 1280;
  job.params["height"] = 720;
  auto g = vp::build_image_edit(job, {{"/in/a.png", {800, 800}, false, false},
                                      {"/in/b.png", {640, 480}, false, false}});
  REQUIRE_OK(g);
  CHECK(g->width == 1280);
  CHECK(g->height == 736);   // 720 on the 32-pixel grid
  REQUIRE(g->references.size() == 2);
  CHECK(!g->references[0].base);
  CHECK(g->references[0].fitted.width == 800);
  CHECK(g->references[0].fitted.height == 800);
  CHECK(g->references[1].fitted.width == 640);
}

// More than two: a base and three references, all in one list each
// side, in order, each fitted on its own.
TEST(graph_builder, qwen_takes_a_list_of_four)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  auto g = vp::build_image_edit(job, {{"/base.png", {1024, 768}, false, true},
                                      {"/a.png", {512, 512}, false, false},
                                      {"/b.png", {300, 200}, false, false},
                                      {"/c.png", {2000, 2000}, false, false}});
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 4);
  CHECK(list_items(g->spec) ==
        (std::vector<std::string>{"ref-0-fit", "ref-1-fit", "ref-2-fit",
                                  "ref-3-fit"}));
  check_lists(g->spec, /*to_cond=*/true);
  CHECK(g->references[2].fitted.width == 320);   // padded
  CHECK(g->references[3].fitted.width <= 1024);  // shrunk
  // The tower's bounds span all four.
  const Json cc = config_of(config_stage(g->spec));
  CHECK(jget(cc, "vl_min_pixels", 1 << 30) <= 320 * 224);
}

// Qwen-Image 2.1 takes ten -- tensor-list's whole width; an eleventh is
// dropped, not wired past the list's ports.
TEST(graph_builder, qwen_takes_ten_and_drops_the_eleventh)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  std::vector<vp::RefImage> pics = {{"/base.png", {1024, 1024}, false, true}};
  for (int i = 1; i < 11; ++i) {
    pics.push_back({"/r" + std::to_string(i) + ".png", {512, 512}, false,
                    false});
  }
  auto g = vp::build_image_edit(job, pics);
  REQUIRE_OK(g);
  CHECK(g->references.size() == 10);
  CHECK(list_items(g->spec).size() == 10);
  CHECK(list_items(g->spec).back() == "ref-9-fit");
  check_lists(g->spec, /*to_cond=*/true);
}

// FLUX.2-klein's text encoder does not see pictures: the list goes to
// the DiT only, fitted the same way; the catalog's four is the most it
// takes here.
TEST(graph_builder, klein_edit_skips_the_conditioner)
{
  auto job = job_for("flux2-klein-9b", kOpEditImage);
  auto g = vp::build_image_edit(job, {{"/a.png", {1024, 1024}, true, true},
                                      {"/b.png", {800, 600}, false, false},
                                      {"/c.png", {640, 480}, false, false},
                                      {"/d.png", {640, 480}, false, false},
                                      {"/e.png", {640, 480}, false, false}});
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 4);
  CHECK(g->references[0].channels == 3);
  CHECK(g->references[1].fitted.width == 800);   // 16-pixel grid: as is
  CHECK(g->references[1].fitted.height == 608);
  check_lists(g->spec, /*to_cond=*/false);
  CHECK(!find_stage(g->spec, "qwen-image-21-model-config"));
}

// FLUX.3 Image Klein (vpipe b56bc04a): its own config stage, no
// scheduler (the checkpoint states its sampler), 16 steps, up to 4096 a
// side. An edit's references are fitted as BFL's pipeline fits them --
// under a megapixel, each side cut to the grid about the centre -- and
// its base at 4 MP at most, the output's shape kept: a 4096-pixel square
// does not carry a reference as long as itself.
TEST(graph_builder, flux3_klein_makes_4k_and_fits_as_bfl)
{
  auto job = job_for("flux3-klein", kOpGenerateImage);
  REQUIRE(job.model.id == "flux3-klein");
  job.params.erase("steps");
  job.params["width"] = 4096;
  job.params["height"] = 4096;
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  CHECK(g->width == 4096 && g->height == 4096);
  CHECK(!find_stage(g->spec, "scheduler-select"));
  const Json* cfg = find_stage(g->spec, "flux3-model-config");
  REQUIRE(cfg);
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "steps", 0) == 16);
  CHECK(jget(config_of(gen), "width", 0) == 4096);
  CHECK(src_of(gen, 7) == "flux3-model-config");

  auto edit = job_for("flux3-klein", kOpEditImage);
  edit.params["width"] = 4096;
  edit.params["height"] = 2752;
  auto e = vp::build_image_edit(edit, {{"/a.jpg", {6000, 4000}, false, true},
                                       {"/b.png", {1500, 1000}, false, false},
                                       {"/c.png", {700, 500}, false, false}});
  REQUIRE_OK(e);
  REQUIRE(e->references.size() == 3);
  // The base: the output's shape at 4 MP, on the 16-pixel grid.
  const auto& base = e->references[0].fitted;
  CHECK(base.width % 16 == 0 && base.height % 16 == 0);
  CHECK(static_cast<double>(base.width) * base.height <= 4194304.0);
  CHECK(std::abs(static_cast<double>(base.width) / base.height -
                 4096.0 / 2752.0) < 0.02);
  const Json bf = config_of(find_stage(e->spec, "ref-0-fit"));
  CHECK(jget<std::string>(bf, "fit", "") == "crop");
  CHECK(jget(bf, "width", 0) == base.width);
  // A reference past a megapixel: shrunk, cut to the grid; one under:
  // only cut.
  const Json rf = config_of(find_stage(e->spec, "ref-1-fit"));
  CHECK(jget<std::string>(rf, "fit", "") == "crop_to_grid");
  CHECK(jget<std::int64_t>(rf, "max_pixels", 0) == 1048576);
  CHECK(jget(rf, "grid", 0) == 16);
  CHECK(e->references[1].fitted.width == 1248);   // 1254 cut to the grid
  CHECK(e->references[1].fitted.height == 832);   // 836
  CHECK(e->references[2].fitted.width == 688);
  CHECK(e->references[2].fitted.height == 496);
  check_lists(e->spec, /*to_cond=*/false);
  // At its own default size the base is the output's frame, as before.
  auto small = job_for("flux3-klein", kOpEditImage);
  auto s1 = vp::build_image_edit(small, {{"/a.jpg", {1200, 800}, false,
                                          true}});
  REQUIRE_OK(s1);
  CHECK(s1->references[0].fitted.width == s1->width);
  CHECK(s1->references[0].fitted.height == s1->height);
}

// FIBO 2.0 EDIT TURBO (vpipe 17c53d63): an edit only, through its config
// stage, in its own 4 steps; the pictures to the conditioner as well as
// the VAE (Qwen3-VL reads them), and each cropped to the size the model
// was trained at for its shape -- the result at the first's, as Bria's
// pipeline makes it (16:9 -> 1424 x 800, 4:3 -> 1152 x 864).
TEST(graph_builder, fibo2_edits_at_its_trained_sizes)
{
  auto job = job_for("fibo2-edit-turbo", kOpEditImage);
  REQUIRE(job.model.id == "fibo2-edit-turbo");
  job.params.erase("steps");
  job.params["width"] = 1920;
  job.params["height"] = 1080;
  auto e = vp::build_image_edit(job, {{"/a.jpg", {1920, 1080}, false, true},
                                      {"/b.png", {1600, 1200}, false, false},
                                      {"/c.png", {900, 900}, false, false}});
  REQUIRE_OK(e);
  // About the area asked (1920 x 1080: two megapixels), not the one it
  // was trained at: every picture, each at its own shape's size.
  CHECK(e->width == 1936 && e->height == 1088);
  REQUIRE(e->references.size() == 3);
  CHECK(e->references[0].fitted.width == 1936);
  CHECK(e->references[0].fitted.height == 1088);
  CHECK(e->references[1].fitted.width == 1664);
  CHECK(e->references[1].fitted.height == 1248);
  CHECK(e->references[2].fitted.width == 1440);
  CHECK(e->references[2].fitted.height == 1440);
  for (int i = 0; i < 3; ++i) {
    const Json f = config_of(find_stage(e->spec, std::format("ref-{}-fit",
                                                             i)));
    CHECK(jget<std::string>(f, "fit", "") == "crop");
    CHECK(jget(f, "width", 0) == e->references[i].fitted.width);
    CHECK(jget(f, "height", 0) == e->references[i].fitted.height);
  }
  check_lists(e->spec, /*to_cond=*/true);
  const Json* cfg = find_stage(e->spec, "fibo2-model-config");
  REQUIRE(cfg);
  CHECK(!find_stage(e->spec, "scheduler-select"));
  const Json* gen = find_stage(e->spec, "generate-image");
  REQUIRE(gen);
  CHECK(src_of(gen, 7) == "fibo2-model-config");
  CHECK(src_of(find_stage(e->spec, "diffusion-conditioner"), 5) ==
        "fibo2-model-config");
  const Json gc = config_of(gen);
  CHECK(jget(gc, "steps", 0) == 4);
  CHECK(jget(gc, "width", 0) == 1936 && jget(gc, "height", 0) == 1088);
  // The plan books the edit at that area before the pictures arrive.
  CHECK(std::abs(jget(config_of(cfg), "megapixels", 0.0) -
                 1920.0 * 1080 / (1024 * 1024)) < 1e-9);
  // Smaller than it was trained at: its 1024^2, a megapixel.
  auto sq = job_for("fibo2-edit-turbo", kOpEditImage);
  sq.params["width"] = 768;
  sq.params["height"] = 768;
  auto s1 = vp::build_image_edit(sq, {{"/a.jpg", {768, 768}, false, true}});
  REQUIRE_OK(s1);
  CHECK(s1->width == 1024 && s1->height == 1024);
  CHECK(jget(config_of(find_stage(s1->spec, "fibo2-model-config")),
             "megapixels", 0.0) == 1.0);
  // Bria's 4 megapixels: 2048^2, a 16:9 reference at 2816 x 1584.
  auto big = job_for("fibo2-edit-turbo", kOpEditImage);
  big.params["width"] = 2048;
  big.params["height"] = 2048;
  auto b4 = vp::build_image_edit(big, {{"/a.jpg", {3000, 3000}, false, true},
                                       {"/b.png", {1920, 1080}, false,
                                        false}});
  REQUIRE_OK(b4);
  CHECK(b4->width == 2048 && b4->height == 2048);
  CHECK(b4->references[1].fitted.width == 2816);
  CHECK(b4->references[1].fitted.height == 1584);
  CHECK(jget(config_of(find_stage(b4->spec, "fibo2-model-config")),
             "megapixels", 0.0) == 4.0);
}

// IDEOGRAM 4.6 (DESIGN §4z; vpipe a3ad10eb): from words, its config
// stage, sized as asked, 12 steps. An edit of a base AT ITS OWN SIZE: the
// picture shrunk (never enlarged) under 16 MP, its sides floored to 32,
// by Pillow's bicubic; generate-image unsized (made at the fitted base's
// size, vae-decode resizing it back); the words' encoder told there are
// pictures (the list on its port 6); then diff-snapback against the
// picture itself. References without a base: the card's size, no
// snapback.
TEST(graph_builder, ideogram46_edits_at_the_pictures_own_size)
{
  auto t2i = job_for("ideogram46-dev", kOpGenerateImage);
  REQUIRE(t2i.model.id == "ideogram46-dev");
  t2i.params.erase("steps");
  t2i.params["width"] = 1536;
  t2i.params["height"] = 1024;
  auto w = vp::build_text_to_image(t2i);
  REQUIRE_OK(w);
  const Json* wg = find_stage(w->spec, "generate-image");
  REQUIRE(wg);
  CHECK(src_of(wg, 7) == "ideogram46-model-config");
  CHECK(jget(config_of(wg), "steps", 0) == 12);
  CHECK(jget(config_of(wg), "width", 0) == 1536);
  CHECK(!find_stage(w->spec, "snapback"));

  // The picture's own size asked (the card's default, its sides
  // rounded to the grid): made at it, snapped back.
  auto job = job_for("ideogram46-dev", kOpEditImage);
  job.params["width"] = 3008;
  job.params["height"] = 2000;
  auto e = vp::build_image_edit(job, {{"/a.jpg", {3000, 2000}, false, true},
                                      {"/b.png", {6000, 4000}, false,
                                       false}});
  REQUIRE_OK(e);
  CHECK(e->width == 3000 && e->height == 2000);
  REQUIRE(e->references.size() == 2);
  CHECK(e->references[0].fitted.width == 2976);
  CHECK(e->references[0].fitted.height == 1984);
  // 24 MP: under 16 MP, each side floored to the grid.
  CHECK(e->references[1].fitted.width % 32 == 0);
  CHECK(static_cast<double>(e->references[1].fitted.width) *
            e->references[1].fitted.height <= 16777216.0);
  for (int i = 0; i < 2; ++i) {
    const Json f = config_of(find_stage(e->spec, std::format("ref-{}-fit",
                                                             i)));
    CHECK(jget<std::string>(f, "fit", "") == "shrink_to_grid");
    CHECK(jget(f, "grid", 0) == 32);
    CHECK(jget<std::int64_t>(f, "max_pixels", 0) == 16777216);
    CHECK(jget<std::string>(f, "algorithm", "") == "bicubic");
  }
  check_lists(e->spec, /*to_cond=*/true);
  const Json* gen = find_stage(e->spec, "generate-image");
  REQUIRE(gen);
  CHECK(!config_of(gen).contains("width"));
  CHECK(!config_of(gen).contains("height"));
  const Json* sb = find_stage(e->spec, "snapback");
  REQUIRE(sb);
  CHECK(jget<std::string>(*sb, "type", "") == "diff-snapback");
  CHECK(src_of(sb, 0) == "vae-decode");
  CHECK(src_of(sb, 1) == "ref-0");
  CHECK(src_of(find_stage(e->spec, "save-image"), 0) == "snapback");

  // Another size asked: the base RESIZED to it first (filled, centred,
  // cut), then edited at its own size and snapped back against that
  // resize; the pictures after it read as ever.
  auto sized = job_for("ideogram46-dev", kOpEditImage);
  sized.params["width"] = 1024;
  sized.params["height"] = 1024;
  auto z = vp::build_image_edit(sized, {{"/a.jpg", {3000, 2000}, false,
                                         true},
                                        {"/b.png", {800, 600}, false,
                                         false}});
  REQUIRE_OK(z);
  CHECK(z->width == 1024 && z->height == 1024);
  CHECK(z->references[0].presized.width == 1024);
  CHECK(z->references[0].fitted.width == 1024);
  CHECK(z->references[0].fitted.height == 1024);
  CHECK(z->references[1].presized.width == 0);
  const Json* size = find_stage(z->spec, "ref-0-size");
  REQUIRE(size);
  CHECK(src_of(size, 0) == "ref-0");
  CHECK(jget<std::string>(config_of(size), "fit", "") == "crop");
  CHECK(jget(config_of(size), "width", 0) == 1024);
  CHECK(src_of(find_stage(z->spec, "ref-0-fit"), 0) == "ref-0-size");
  CHECK(src_of(find_stage(z->spec, "ref-1-fit"), 0) == "ref-1");
  const Json zc = config_of(find_stage(z->spec, "generate-image"));
  CHECK(!zc.contains("width") && !zc.contains("height"));
  const Json* zs = find_stage(z->spec, "snapback");
  REQUIRE(zs);
  CHECK(src_of(zs, 1) == "ref-0-size");
  // Custom's Keep Unchanged Pixels off: made the same, not snapped back.
  sized.params["tuning"] = {{"snapback", false}};
  auto nz = vp::build_image_edit(sized, {{"/a.jpg", {3000, 2000}, false,
                                          true}});
  REQUIRE_OK(nz);
  CHECK(nz->width == 1024 && nz->height == 1024);
  CHECK(find_stage(nz->spec, "ref-0-size"));
  CHECK(!find_stage(nz->spec, "snapback"));
  CHECK(src_of(find_stage(nz->spec, "save-image"), 0) == "vae-decode");

  auto refs = job_for("ideogram46-dev", kOpEditImage);
  refs.params["width"] = 1024;
  refs.params["height"] = 1024;
  auto r = vp::build_image_edit(refs, {{"/a.jpg", {3000, 2000}, false,
                                        false}});
  REQUIRE_OK(r);
  CHECK(r->width == 1024 && r->height == 1024);
  CHECK(jget(config_of(find_stage(r->spec, "generate-image")), "width", 0) ==
        1024);
  CHECK(!find_stage(r->spec, "snapback"));
}

// P-H3-Image (DESIGN §4r; vpipe's p-h3-image graphs): ONE latent frame
// of generate-video on FL2VA's DiT (`dit_dir`) under the adapter (the
// config beat's first slot), decoded by its own one-frame decoder into a
// 16-bit PNG -- no soundtrack, no shift, its own 8 steps. A picture from
// words through diffusion-conditioner; an edit's pictures, eight at
// most, BY FILE through video-ref-encoder's list in their order, its
// three outputs on generate-video's 0, 7, 8 and the base's EXIF kept.
// Kept, the encoder goes and its outputs are fed.
TEST(graph_builder, p_h3_image_makes_a_picture_on_fl2va)
{
  auto job = job_for("p-h3-image", kOpGenerateImage);
  REQUIRE(job.model.id == "p-h3-image");
  job.model.dit = "/models/MiniMaxAI/MiniMax-H3/FL2VA";
  job.model.lora = "/models/PrunaAI/P-H3-Image-Comfy/loras/a.safetensors";
  job.model.more_loras = {"/loras/style.safetensors"};
  job.params["width"] = 1000;
  job.params["height"] = 750;
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  CHECK(g->width == 992 && g->height == 736);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(!find_stage(g->spec, "generate-image"));
  const Json gc = config_of(gen);
  CHECK(jget<std::string>(gc, "dit_dir", "") ==
        "/models/MiniMaxAI/MiniMax-H3/FL2VA");
  CHECK(jget(gc, "steps", 0) == 8);   // its own, whatever was asked
  CHECK(jget(gc, "seed", 0) == 7);
  CHECK(jget(gc, "width", 0) == 992 && jget(gc, "height", 0) == 736);
  CHECK(!gc.contains("frames"));
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 2) == "model-select");
  CHECK(src_of(gen, 7).empty() && src_of(gen, 8).empty());
  CHECK(src_of(gen, 9) == "minimax-h3-model-config");
  const Json cfg = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(cfg, "lora", "").ends_with("a.safetensors"));
  CHECK(jget<std::string>(cfg, "lora2", "") == "/loras/style.safetensors");
  CHECK(!cfg.contains("video_shift") && !cfg.contains("audio_shift"));
  const Json* cond = find_stage(g->spec, "diffusion-conditioner");
  REQUIRE(cond);
  CHECK(src_of(cond, 0) == "text-prompt" && src_of(cond, 2) == "model-select");
  CHECK(src_of(find_stage(g->spec, "vae-decode"), 0) == "generate-video");
  const Json* save = find_stage(g->spec, "save-image");
  REQUIRE(save);
  CHECK(src_of(save, 0) == "vae-decode");
  CHECK(jget(config_of(save), "bit_depth", 0) == 16);
  for (const char* gone : {"audio-vae-decode", "avf-save-video",
                           "video-ref-encoder", "save-audio"}) {
    CHECK(!find_stage(g->spec, gone));
  }
  // Without the DiT it runs on: refused, not a graph vpipe would refuse.
  auto bare = job;
  bare.model.dit.clear();
  CHECK(!vp::build_text_to_image(bare).ok());

  // An edit: nine pictures given, the first eight by file, in order.
  auto ej = job_for("p-h3-image", kOpEditImage);
  ej.model.dit = job.model.dit;
  ej.model.lora = job.model.lora;
  std::vector<vp::RefImage> refs;
  refs.push_back({"/base.png", {1024, 768}, false, true});
  for (int i = 2; i <= 9; ++i) {
    refs.push_back({std::format("/p{}.jpg", i), {800, 800}, false, false});
  }
  auto e = vp::build_image_edit(ej, refs);
  REQUIRE_OK(e);
  const Json* enc = find_stage(e->spec, "video-ref-encoder");
  REQUIRE(enc);
  CHECK(src_of(enc, 0) == "text-prompt" && src_of(enc, 1) == "model-select");
  const Json files = config_of(enc)["references"];
  REQUIRE(files.size() == 8);
  CHECK(files[0] == "/base.png" && files[7] == "/p8.jpg");
  CHECK(e->references.empty());   // nothing fed: vpipe reads the files
  const Json* eg = find_stage(e->spec, "generate-video");
  REQUIRE(eg);
  CHECK(src_of(eg, 0) == "video-ref-encoder");
  CHECK(src_of(eg, 7) == "video-ref-encoder" &&
        src_of(eg, 8) == "video-ref-encoder");
  CHECK((*eg)["iports"][8]["oport"] == 2);
  CHECK(!find_stage(e->spec, "diffusion-conditioner"));
  // No size asked: the edit renders at its picture's, as vpipe sizes it.
  CHECK(!config_of(eg).contains("width"));
  CHECK(e->exif_from == "/base.png");
  CHECK(src_of(find_stage(e->spec, "save-image"), 1) == vp::kExifSource);

  // KEPT: the encoder goes, its outputs fed -- the words' for a picture,
  // the three for an edit.
  vp::EncodingCache cache;
  cache.engine = "vpipe test";
  cache.model = "stamp";
  cache.kept = [](const std::string&) { return true; };
  auto k = vp::build_text_to_image(job, &cache);
  REQUIRE_OK(k);
  CHECK(!find_stage(k->spec, "diffusion-conditioner"));
  CHECK(!find_stage(k->spec, "text-prompt"));
  CHECK(src_of(find_stage(k->spec, "generate-video"), 0) ==
        vp::kKeptConditioning);
  REQUIRE(k->encodings.size() == 1);
  CHECK(k->encodings[0].fed && k->encodings[0].what == "conditioning");
  for (auto& r : refs) {
    r.hash = ContentHash::of(r.path.string());
  }
  auto ke = vp::build_image_edit(ej, refs, &cache);
  REQUIRE_OK(ke);
  CHECK(!find_stage(ke->spec, "video-ref-encoder"));
  CHECK(src_of(find_stage(ke->spec, "generate-video"), 7) ==
        "references-kept-ref_video");
  REQUIRE(ke->encodings.size() == 1);
  CHECK(ke->encodings[0].ports.size() == 3);
  // Not kept: tapped, under a key the base's look is part of.
  cache.kept = [](const std::string&) { return false; };
  auto t1 = vp::build_image_edit(ej, refs, &cache);
  ej.params["base_adjust"] = {{"exposure", 0.5}};
  auto t2 = vp::build_image_edit(ej, refs, &cache);
  REQUIRE_OK(t1);
  REQUIRE_OK(t2);
  REQUIRE(t1->encodings.size() == 1 && t2->encodings.size() == 1);
  CHECK(!t1->encodings[0].fed);
  CHECK(t1->encodings[0].key != t2->encodings[0].key);
}

// MiniMax-H3-Image (DESIGN §4x; vpipe's minimax-h3-image graphs): the
// same one-frame shape on its OWN DiT -- no dit_dir, no adapter -- its 6
// steps, conditioned by MiniMax-H3's text encoder from another model's
// folder (`encoder_dir` on the conditioner and on an edit's encoder),
// an edit's pictures -- sixteen at most -- drawn from the request's seed
// (the encoder's `seed`); Custom's Generate At the Size Asked turns the
// release's 4 MP canvas off.
TEST(graph_builder, minimax_h3_image_makes_a_picture_on_its_own_dit)
{
  auto job = job_for("minimax-h3-image", kOpGenerateImage);
  REQUIRE(job.model.id == "minimax-h3-image");
  job.model.encoder = "/models/MiniMaxAI/MiniMax-H3/FL2VA";
  job.params["width"] = 1000;
  job.params["height"] = 750;
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  CHECK(g->width == 992 && g->height == 736);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  const Json gc = config_of(gen);
  CHECK(!gc.contains("dit_dir"));
  CHECK(jget(gc, "steps", 0) == 6);
  CHECK(jget(gc, "seed", 0) == 7);
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 9) == "minimax-h3-model-config");
  const Json* cond = find_stage(g->spec, "diffusion-conditioner");
  REQUIRE(cond);
  CHECK(jget<std::string>(config_of(cond), "encoder_dir", "") ==
        "/models/MiniMaxAI/MiniMax-H3/FL2VA");
  const Json cfg = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(!cfg.contains("lora"));
  CHECK(!cfg.contains("min_generation_area"));   // the release's 4 MP
  CHECK(src_of(find_stage(g->spec, "vae-decode"), 1) == "model-select");
  CHECK(!cfg.contains("preview_vae") && g->preview_sink.empty());

  // Its latent is H3's -- H3's encoder, the same 24 channels, mean and
  // std -- so its live preview is H3's TAE, which keeps one frame of one
  // latent frame: on the config beat, the sink on generate-video's 2.
  {
    auto cat = models::Catalog::builtin();
    REQUIRE_OK(cat);
    const auto* e = cat->find("minimax-h3-image");
    REQUIRE(e);
    CHECK(e->preview_with == "taeh3");
  }
  auto pj = job;
  pj.model.preview = "/models/taehv/taeh3.safetensors";
  auto p = vp::build_text_to_image(pj);
  REQUIRE_OK(p);
  CHECK(p->preview_sink == "preview-sink");
  CHECK(jget<std::string>(config_of(find_stage(p->spec,
                                               "minimax-h3-model-config")),
                          "preview_vae", "") == pj.model.preview.string());
  const Json* prev = find_stage(p->spec, "preview-sink");
  REQUIRE(prev);
  CHECK(src_of(prev, 0) == "generate-video" && oport_of(prev, 0) == 2);
  pj.params["preview"] = false;   // valtzctl's --no-preview
  auto quiet = vp::build_text_to_image(pj);
  REQUIRE_OK(quiet);
  CHECK(quiet->preview_sink.empty());

  // Generate At the Size Asked: the release's canvas rule off.
  auto asked = job;
  asked.params["tuning"] = {{"generate_at", "asked"}};
  auto a = vp::build_text_to_image(asked);
  REQUIRE_OK(a);
  CHECK(jget(config_of(find_stage(a->spec, "minimax-h3-model-config")),
             "min_generation_area", 0) == 1024);

  // An edit: seventeen pictures given, the first sixteen by file, the
  // encoder at the request's seed and the encoder's folder.
  auto ej = job_for("minimax-h3-image", kOpEditImage);
  ej.model.encoder = job.model.encoder;
  std::vector<vp::RefImage> refs;
  refs.push_back({"/base.png", {1024, 768}, false, true});
  for (int i = 2; i <= 17; ++i) {
    refs.push_back({std::format("/p{}.jpg", i), {800, 800}, false, false});
  }
  auto e = vp::build_image_edit(ej, refs);
  REQUIRE_OK(e);
  const Json* enc = find_stage(e->spec, "video-ref-encoder");
  REQUIRE(enc);
  const Json ec = config_of(enc);
  REQUIRE(ec["references"].size() == 16);
  CHECK(ec["references"][15] == "/p16.jpg");
  CHECK(jget(ec, "seed", 0) == 7);
  CHECK(jget<std::string>(ec, "encoder_dir", "") ==
        "/models/MiniMaxAI/MiniMax-H3/FL2VA");
  const Json* eg = find_stage(e->spec, "generate-video");
  REQUIRE(eg);
  CHECK(src_of(eg, 7) == "video-ref-encoder" &&
        src_of(eg, 8) == "video-ref-encoder");
  CHECK(!config_of(eg).contains("dit_dir"));

  // The pictures' encoding is the seed's: another seed, another key.
  vp::EncodingCache cache;
  cache.engine = "vpipe test";
  cache.model = "stamp";
  cache.kept = [](const std::string&) { return false; };
  for (auto& r : refs) {
    r.hash = ContentHash::of(r.path.string());
  }
  auto s1 = vp::build_image_edit(ej, refs, &cache);
  ej.params["seed"] = 8;
  auto s2 = vp::build_image_edit(ej, refs, &cache);
  REQUIRE_OK(s1);
  REQUIRE_OK(s2);
  REQUIRE(s1->encodings.size() == 1 && s2->encodings.size() == 1);
  CHECK(s1->encodings[0].key != s2->encodings[0].key);
}

// Qwen-Image 2.1 Turbo: the base model's graph -- its config stage, the
// conditioner reading the pictures -- with NO scheduler (its schedule is
// in its files) and its own 8 steps whatever was asked; vpipe would run
// them anyway, and warn.
TEST(graph_builder, qwen_image_turbo_runs_its_own_schedule)
{
  auto job = job_for("qwen-image-2.1-turbo", kOpGenerateImage);
  REQUIRE(job.model.id == "qwen-image-2.1-turbo");
  CHECK(jget(job.params, "steps", 0) == 20);   // asked for another count
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  CHECK(!find_stage(g->spec, "scheduler-select"));
  REQUIRE(find_stage(g->spec, "qwen-image-21-model-config"));
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "steps", 0) == 8);
  CHECK(src_of(gen, 4) == "");                  // the scheduler port
  CHECK(src_of(gen, 7) == "qwen-image-21-model-config");
  CHECK(g->width == 1024 && g->height == 1024);

  auto edit = job_for("qwen-image-2.1-turbo", kOpEditImage);
  auto e = vp::build_image_edit(edit, {{"/a.png", {1200, 800}, false, true},
                                       {"/b.png", {640, 480}, false, false}});
  REQUIRE_OK(e);
  CHECK(!find_stage(e->spec, "scheduler-select"));
  CHECK(jget(config_of(find_stage(e->spec, "generate-image")), "steps", 0) ==
        8);
  check_lists(e->spec, /*to_cond=*/true);

  // The base model still has its scheduler, at the count asked.
  auto base = vp::build_text_to_image(job_for("qwen-image-2.1",
                                              kOpGenerateImage));
  REQUIRE_OK(base);
  REQUIRE(find_stage(base->spec, "scheduler-select"));
  CHECK(jget(config_of(find_stage(base->spec, "generate-image")), "steps",
             0) == 20);
}

TEST(graph_builder, edit_needs_a_recipe_and_a_reference)
{
  CHECK(!vp::build_image_edit(job_for("qwen-image-2.1", kOpEditImage), {})
             .ok());
  // Krea-2 has no edit block in the catalog.
  CHECK(!vp::build_image_edit(job_for("krea2-turbo", kOpEditImage),
                              {{"/a.png", {512, 512}, false}}).ok());
  // Text-to-image is unchanged: no source, no encode.
  auto t2i = vp::build_text_to_image(job_for("qwen-image-2.1",
                                             kOpGenerateImage));
  REQUIRE_OK(t2i);
  CHECK(t2i->references.empty());
  CHECK(!find_stage(t2i->spec, "ref-0"));
}

// The base's pre-generation adjustments (recipe "base_adjust") ride on
// its feed, for the engine to lay on as it decodes; a reference has none.
TEST(graph_builder, base_adjustments_ride_on_the_base_feed)
{
  auto job = job_for("qwen-image-2.1", kOpEditImage);
  job.params["base_adjust"] = {{"exposure", 0.5}, {"vibrance", -0.25}};
  auto g = vp::build_image_edit(
      job, {{"/in/base.cr2", {4480, 6720}, false, true},
            {"/in/logo.png", {200, 150}, false, false}});
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 2);
  CHECK(g->references[0].base);
  CHECK(g->references[0].adjust.exposure == 0.5);
  CHECK(g->references[0].adjust.vibrance == -0.25);
  CHECK(g->references[1].adjust.identity());
}

// An image modifier goes into an export as the file is made: the picture
// is fed through a valtz-source (decoded with its adjustments, upright,
// at its own size) instead of read by load-image, its EXIF beside it;
// OpenEXR takes it linear and without EXIF.
TEST(graph_builder, an_adjusted_still_exports_through_a_source)
{
  // A real 3x2 PNG: the builder reads its upright size.
  const auto png = test::temp_dir("graph-export") / "pic.png";
  {
    std::vector<std::uint8_t> px(3 * 2 * 4, 200);
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        px.data(), 3, 2, 8, 12, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(png.c_str()),
        static_cast<CFIndex>(std::strlen(png.c_str())), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(dst, img, nullptr);
    REQUIRE(CGImageDestinationFinalize(dst));
    CFRelease(dst);
    CFRelease(url);
    CGImageRelease(img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
  }
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpExportMedia);
  job.output_dir = "/tmp/out";
  job.params = {{"format", "png16"}, {"adjust", {{"exposure", 0.5}}}};
  JobInput still;
  still.role = "source";
  still.path = png;
  still.info.type = media::MediaType::Image;
  job.inputs = {still};
  auto g = vp::build_export(job);
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 1);
  const auto& f = g->references[0];
  CHECK(f.stage == vp::kExportRead);
  CHECK(f.size.width == 3 && f.size.height == 2);
  CHECK(f.adjust.exposure == 0.5);

  // A crop alone goes the same way; a transparent padding keeps alpha.
  job.params = {{"format", "png16"},
                {"crop", {{"content_w", 3}, {"content_h", 2},
                          {"scale", 0.5}, {"pad_a", 0.0}}}};
  auto c = vp::build_export(job);
  REQUIRE_OK(c);
  REQUIRE(c->references.size() == 1);
  CHECK(c->references[0].crop.scale_x == 0.5);
  CHECK(c->references[0].crop.scale_y == 0.5);
  CHECK(c->references[0].channels == 4);
  CHECK(!f.linear);
  const Json* read = find_stage(g->spec, vp::kExportRead);
  const Json* write = find_stage(g->spec, vp::kExportWrite);
  REQUIRE(read && write);
  CHECK(jget<std::string>(*read, "type", "") ==
        std::string(valtz::exchange::kSourceType));
  CHECK(jget(config_of(write), "bit_depth", 0) == 16);
  CHECK(src_of(write, 1) == vp::kExifSource);   // the EXIF beside it
  CHECK(g->exif_from == png);

  job.params = {{"format", "exr"}, {"adjust", {{"exposure", 0.5}}}};
  auto e = vp::build_export(job);
  REQUIRE_OK(e);
  REQUIRE(e->references.size() == 1);
  CHECK(e->references[0].linear);
  CHECK(e->exif_from.empty());
  CHECK(jget(*find_stage(e->spec, vp::kExportWrite), "iports",
             Json::array()).size() == 1);
}

// The int8 GEMMs' tier goes on the generating stage -- generate-image,
// generate-video -- only with int8 GEMM on and only when it is not the
// accurate one vpipe runs anyway: an Accurate job's graph is as it was.
// Custom's SAMPLER reaches the generating stage's sampler port (3) by a
// diffusion-sampler-select of its method -- a picture's re-noise seed the
// job's, a clip's left to its own -- and Auto wires nothing.
TEST(graph_builder, a_sampler_is_wired_to_the_generating_stage)
{
  auto image = [](const Json& tuning) {
    JobSpec j = job_for("krea2-turbo", kOpGenerateImage);
    j.params["seed"] = 11;
    j.params["tuning"] = tuning;
    auto g = vp::build_text_to_image(j);
    CHECK(g.ok());
    return g.ok() ? g->spec : Json::object();
  };
  Json spec = image({{"sampler", "dpmpp_sde"}});
  const Json* sel = find_stage(spec, "sampler-select");
  REQUIRE(sel);
  CHECK((*sel)["type"] == "diffusion-sampler-select");
  CHECK(config_of(sel)["method"] == "dpmpp_sde");
  CHECK(jget(config_of(sel), "seed", 0) == 11);
  const Json* gen = find_stage(spec, "generate-image");
  REQUIRE(gen);
  CHECK(src_of(gen, 3) == "sampler-select");
  for (const Json& t : {Json({{"sampler", "auto"}}), Json::object()}) {
    spec = image(t);
    CHECK(find_stage(spec, "sampler-select") == nullptr);
  }

  JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  v.params = {{"prompt", "a fox in snow"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"fps", 24.0}, {"steps", 8}, {"seed", 7},
              {"tuning", {{"sampler", "res_multistep"}}}};
  auto g = vp::build_video(v, std::nullopt);
  REQUIRE_OK(g);
  sel = find_stage(g->spec, "sampler-select");
  REQUIRE(sel);
  CHECK(config_of(sel)["method"] == "res_multistep");
  CHECK(!config_of(sel).contains("seed"));
  gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 3) == "sampler-select");
}

// A schedule AS RUN reaches vpipe: a picture's on scheduler-select's
// `sigmas` -- one made for it where the family has none (FLUX.2 klein) --
// its count the steps; MiniMax H3's two on its model config, the draft's.
TEST(graph_builder, a_schedule_as_run_reaches_its_stage)
{
  auto image = [](const char* model, const Json& tuning) {
    JobSpec j = job_for(model, kOpGenerateImage);
    j.params["tuning"] = tuning;
    auto g = vp::build_text_to_image(j);
    CHECK(g.ok());
    return g.ok() ? g->spec : Json::object();
  };
  for (const char* m : {"krea2-turbo", "flux2-klein-9b"}) {
    const Json spec = image(m, {{"sigmas", "1,0.75,0.5,0.25,0"}});
    const Json* sch = find_stage(spec, "scheduler-select");
    REQUIRE(sch);
    CHECK(config_of(sch)["sigmas"] == "1,0.75,0.5,0.25,0");
    CHECK(config_of(sch)["steps"] == 4);
    const Json* gen = find_stage(spec, "generate-image");
    REQUIRE(gen);
    CHECK(src_of(gen, 4) == "scheduler-select");
    CHECK(config_of(gen)["steps"] == 4);
  }
  // None: FLUX.2 klein's graph as it was, no scheduler.
  CHECK(find_stage(image("flux2-klein-9b", Json::object()),
                   "scheduler-select") == nullptr);

  JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  v.params = {{"prompt", "a fox in snow"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"fps", 24.0}, {"steps", 3}, {"seed", 7},
              {"tuning", {{"video_sigmas", "1,0.8,0.4,0"},
                          {"audio_sigmas", "1,0.6,0.2,0"}}}};
  auto g = vp::build_video(v, std::nullopt);
  REQUIRE_OK(g);
  const Json* cfg = find_stage(g->spec, "minimax-h3-model-config");
  REQUIRE(cfg);
  CHECK(config_of(cfg)["sigmas"] == "1,0.8,0.4,0");
  CHECK(config_of(cfg)["audio_sigmas"] == "1,0.6,0.2,0");
}

TEST(graph_builder, the_int8_tier_goes_on_its_generating_stage)
{
  auto image = [](const Json& tuning) {
    JobSpec j = job_for("qwen-image-2.1", kOpGenerateImage);
    j.params["tuning"] = tuning;
    auto g = vp::build_text_to_image(j);
    CHECK(g.ok());
    const Json* gen = g.ok() ? find_stage(g->spec, "generate-image")
                             : nullptr;
    CHECK(gen != nullptr);
    return gen ? config_of(gen) : Json::object();
  };
  Json c = image({{"i8_gemm", true}, {"i8_gemm_tier", "token"}});
  CHECK(jget(c, "i8_gemm", false));
  CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "token");
  c = image({{"i8_gemm", true}, {"i8_gemm_tier", "accurate"}});
  CHECK(jget(c, "i8_gemm", false) && !c.contains("i8_gemm_tier"));
  c = image({{"i8_gemm", false}, {"i8_gemm_tier", "fast"}});
  CHECK(!c.contains("i8_gemm_tier"));
  c = image({{"i8_gemm", true}});
  CHECK(!c.contains("i8_gemm_tier"));

  JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  v.params = {{"prompt", "a fox in snow"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"fps", 24.0}, {"steps", 8}, {"seed", 7},
              {"tuning", {{"i8_gemm", true},
                          {"i8_gemm_tier", "token_plain"}}}};
  auto g = vp::build_video(v, std::nullopt);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(jget<std::string>(config_of(gen), "i8_gemm_tier", "") ==
        "token_plain");
}

// SageAttention's int8 P*V reaches its generating stage (generate-video,
// generate-image) only on and only with SageAttention: any other job's
// graph is as it always was.
TEST(graph_builder, sage_pv8_goes_on_generate_video_with_sage)
{
  auto gen_cfg = [](const Json& tuning) {
    JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
    v.params = {{"prompt", "a fox in snow"}, {"width", 832},
                {"height", 480}, {"frames", 39}, {"fps", 24.0},
                {"steps", 16}, {"seed", 7}, {"tuning", tuning}};
    auto g = vp::build_video(v, std::nullopt);
    CHECK(g.ok());
    const Json* gen = g.ok() ? find_stage(g->spec, "generate-video")
                             : nullptr;
    CHECK(gen != nullptr);
    return gen ? config_of(gen) : Json::object();
  };
  Json c = gen_cfg({{"sage_attn", true}, {"sage_pv8", true}});
  CHECK(jget(c, "sage_attn", false) && jget(c, "sage_pv8", false));
  c = gen_cfg({{"sage_attn", false}, {"sage_pv8", true}});
  CHECK(!c.contains("sage_pv8"));
  c = gen_cfg({{"sage_attn", true}, {"sage_pv8", false}});
  CHECK(!c.contains("sage_pv8"));
  c = gen_cfg({{"sage_attn", true}});
  CHECK(!c.contains("sage_pv8"));
  // ...the prompt's and soundtrack's rows too, only with it.
  c = gen_cfg({{"sage_attn", true}, {"sage_pv8", true},
               {"sage_pv8_all_rows", true}});
  CHECK(jget(c, "sage_pv8", false) && jget(c, "sage_pv8_all_rows", false));
  c = gen_cfg({{"sage_attn", true}, {"sage_pv8_all_rows", true}});
  CHECK(!c.contains("sage_pv8_all_rows"));

  // A picture's generate-image takes the switch the same way.
  JobSpec j = job_for("krea2-turbo", kOpGenerateImage);
  j.params["tuning"] = {{"sage_attn", true}, {"sage_pv8", true}};
  auto g = vp::build_text_to_image(j);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "sage_pv8", false));
}

// The Neural Engine's int8 reaches the generating stage (generate-video,
// generate-image) only on and only with ANE FFN; its tier only when not
// vpipe's own, token: any other job's graph is as it always was.
TEST(graph_builder, the_anes_int8_goes_on_its_generating_stage)
{
  auto gen_cfg = [](const Json& tuning) {
    JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
    v.params = {{"prompt", "a fox in snow"}, {"width", 832},
                {"height", 480}, {"frames", 39}, {"fps", 24.0},
                {"steps", 8}, {"seed", 7}, {"tuning", tuning}};
    auto g = vp::build_video(v, std::nullopt);
    CHECK(g.ok());
    const Json* gen = g.ok() ? find_stage(g->spec, "generate-video")
                             : nullptr;
    CHECK(gen != nullptr);
    return gen ? config_of(gen) : Json::object();
  };
  Json c = gen_cfg({{"ane_ffn", true}, {"ane_int8", true},
                    {"ane_int8_tier", "token"}});
  CHECK(jget(c, "ane_ffn", false) && jget(c, "ane_int8", false));
  CHECK(!c.contains("ane_int8_tier"));
  c = gen_cfg({{"ane_ffn", true}, {"ane_qkv", true}, {"ane_int8", true},
               {"ane_int8_tier", "token_plain"},
               {"i8_gemm", true}, {"i8_gemm_tier", "token_plain"}});
  CHECK(jget(c, "ane_int8", false) && jget(c, "ane_qkv", false));
  CHECK(jget<std::string>(c, "ane_int8_tier", "") == "token_plain");
  CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "token_plain");
  c = gen_cfg({{"ane_ffn", false}, {"ane_int8", true},
               {"ane_int8_tier", "token_plain"}});
  CHECK(!c.contains("ane_int8") && !c.contains("ane_int8_tier"));
  c = gen_cfg({{"ane_ffn", true}, {"ane_int8", false},
               {"ane_int8_tier", "token_plain"}});
  CHECK(!c.contains("ane_int8") && !c.contains("ane_int8_tier"));

  // A picture's generate-image takes them the same way.
  JobSpec j = job_for("qwen-image-2.1", kOpGenerateImage);
  j.params["tuning"] = {{"ane_ffn", true}, {"ane_int8", true},
                        {"ane_int8_tier", "token_plain"}};
  auto g = vp::build_text_to_image(j);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "ane_int8", false));
  CHECK(jget<std::string>(config_of(gen), "ane_int8_tier", "") ==
        "token_plain");
}

// MiniMax H3 text-to-video, shaped like vpipe's turbo + preview graphs:
// one config beat carries the shifts, the Turbo LoRA and the TAE (as
// FILES: both live in folders that hold others) into generate-video's
// port 9; video and sound decode apart -- the picture in F16 into the
// project's intermediate format (ProRes 422 HQ unless named), the sound
// into a WAV -- and the engine joins them. Edges go UP to the 32-pixel
// grid, as vpipe takes them.
TEST(graph_builder, minimax_h3_clip_with_turbo_and_preview)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a fox in snow"}, {"width", 832}, {"height", 470},
              {"frames", 73}, {"fps", 24.0}, {"steps", 6}, {"seed", 7}};
  j.model.lora = "/models/turbo/adapter.safetensors";
  j.model.preview = "/models/taehv/taeh3.safetensors";
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  CHECK(g->width == 832 && g->height == 480);
  CHECK(g->output.extension() == ".mov");
  CHECK(g->video_part.extension() == ".mov");
  CHECK(g->sound == media::SoundCodec::Pcm);
  CHECK(!g->video_part.empty() && !g->audio_part.empty());
  CHECK(g->preview_sink == "preview-sink");

  const Json* cfg = find_stage(g->spec, "minimax-h3-model-config");
  REQUIRE(cfg);
  const Json c = config_of(cfg);
  CHECK(!c.contains("taomate"));   // unsaid: vpipe's auto
  CHECK(jget<std::string>(c, "lora", "") == j.model.lora.string());
  CHECK(jget(c, "lora_scale", 0.0) == 1.0);
  CHECK(jget<std::string>(c, "preview_vae", "") == j.model.preview.string());
  CHECK(jget(c, "video_shift", 0.0) == 12.0);

  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 2) == "model-select");
  CHECK(src_of(gen, 5).empty());  // no first frame
  CHECK(src_of(gen, 9) == "minimax-h3-model-config");
  const Json gc = config_of(gen);
  CHECK(jget(gc, "width", 0) == 832 && jget(gc, "height", 0) == 480);
  CHECK(jget(gc, "frames", 0) == 73 && jget(gc, "steps", 0) == 6);
  CHECK(jget(gc, "i8_gemm", false));

  const Json* prev = find_stage(g->spec, "preview-sink");
  CHECK(src_of(prev, 0) == "generate-video" && oport_of(prev, 0) == 2);
  const Json* dec = find_stage(g->spec, "vae-decode");
  CHECK(src_of(dec, 0) == "generate-video" && oport_of(dec, 0) == 0);
  CHECK(jget<std::string>(config_of(dec), "dtype", "") == "f16");
  const Json* save = find_stage(g->spec, "save-video");
  REQUIRE(save);
  CHECK(jget<std::string>(*save, "type", "") == "avf-save-video");
  CHECK(jget<std::string>(config_of(save), "codec", "") == "prores422hq");
  CHECK(!config_of(save).contains("quality"));  // ProRes has none
  CHECK(jget<std::string>(config_of(save), "path", "") ==
        g->video_part.string());
  const Json* adec = find_stage(g->spec, "audio-vae-decode");
  CHECK(src_of(adec, 0) == "generate-video" && oport_of(adec, 0) == 1);
  const Json* snd = find_stage(g->spec, "save-audio");
  CHECK(src_of(snd, 0) == "audio-vae-decode");
  CHECK(jget<std::string>(config_of(snd), "output_path", "") ==
        g->audio_part.string());

  // Without the adapter or a TAE, the config beat names neither.
  j.model.lora.clear();
  j.model.preview.clear();
  auto plain = vp::build_video(j, std::nullopt);
  REQUIRE_OK(plain);
  const Json pc = config_of(find_stage(plain->spec,
                                       "minimax-h3-model-config"));
  CHECK(!pc.contains("lora") && !pc.contains("preview_vae"));
  CHECK(plain->preview_sink.empty());
  // TaoMate's method, said either way: on with its adapter in the first
  // slot, off otherwise.
  j.params["tuning"] = {{"taomate", true}};
  auto tg = vp::build_video(j, std::nullopt);
  REQUIRE_OK(tg);
  CHECK(jget<std::string>(config_of(find_stage(tg->spec,
                                               "minimax-h3-model-config")),
                          "taomate", "") == "on");
  j.params["tuning"] = {{"taomate", false}};
  tg = vp::build_video(j, std::nullopt);
  REQUIRE_OK(tg);
  CHECK(jget<std::string>(config_of(find_stage(tg->spec,
                                               "minimax-h3-model-config")),
                          "taomate", "") == "off");
  // Its adapter as a plain LoRA: the method off, the adapter's shifts on
  // the config stage as the tuning says.
  j.params["tuning"] = {{"taomate", true}, {"taomate_lora", true},
                        {"video_shift", 12}, {"audio_shift", 3}};
  tg = vp::build_video(j, std::nullopt);
  REQUIRE_OK(tg);
  const Json lc = config_of(find_stage(tg->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(lc, "taomate", "") == "off");
  CHECK(jget(lc, "video_shift", 0.0) == 12.0);
  CHECK(jget(lc, "audio_shift", 0.0) == 3.0);
}

// A song, in the shapes of vpipe's YuE2 graphs: the description alone
// (text to music) leaves generate-audio's prompt port unwired; lyrics go
// in through it, one beat (songs from lyrics). The decoder is the
// model's own checkpoint; the song is a WAV, its score read back.
TEST(graph_builder, yue2_text_to_music_and_song_from_lyrics)
{
  JobSpec j = job_for("yue2-3b", kOpGenerateAudio);
  j.params = {{"style", "Lo-fi hip hop, mellow piano"}, {"lyrics", ""},
              {"cot", "full"}, {"seed", 7}, {"steps", 32},
              {"tuning", {{"sol_attn", true}, {"sol_tau", 0.5},
                          {"sage_attn", true}, {"ane_qkv", false},
                          {"motion_cache", true}}}};
  j.model.vae = "/models/m-a-p/YuE2-Vae";
  auto g = vp::build_audio(j);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".wav");
  CHECK(g->score_sink == "score-sink");
  CHECK(g->preview_sink.empty());
  const Json* gen = find_stage(g->spec, "generate-audio");
  REQUIRE(gen);
  CHECK((*gen)["iports"].empty());  // the config's one song
  CHECK(!find_stage(g->spec, "lyrics"));
  const Json gc = config_of(gen);
  CHECK(jget<std::string>(gc, "hf_dir", "") == "/models/yue2-3b");
  CHECK(jget<std::string>(gc, "style", "") == "Lo-fi hip hop, mellow piano");
  CHECK(jget<std::string>(gc, "cot", "") == "full");
  CHECK(jget(gc, "ode_steps", 0) == 32 && jget(gc, "seed", 0) == 7);
  CHECK(!gc.contains("max_seconds") && !gc.contains("abc"));
  // Only the tiers the stage has.
  CHECK(jget(gc, "sol_attn", false) && jget(gc, "sage_attn", false));
  CHECK(jget(gc, "sol_tau", 0.0) == 0.5);
  CHECK(!gc.contains("ane_qkv") && !gc.contains("motion_cache"));
  const Json* dec = find_stage(g->spec, "audio-vae-decode");
  CHECK(src_of(dec, 0) == "generate-audio" && oport_of(dec, 0) == 0);
  CHECK(jget<std::string>(config_of(dec), "hf_dir", "") ==
        "/models/m-a-p/YuE2-Vae");
  const Json* save = find_stage(g->spec, "save-audio");
  CHECK(src_of(save, 0) == "audio-vae-decode");
  CHECK(jget<std::string>(config_of(save), "format", "") == "wav");
  CHECK(jget<std::string>(config_of(save), "output_path", "") ==
        g->output.string());
  const Json* score = find_stage(g->spec, "score-sink");
  CHECK(src_of(score, 0) == "generate-audio" && oport_of(score, 0) == 1);

  // Lyrics: one beat into the prompt port; a cap and a score to follow.
  j.params["lyrics"] = "[Verse]\nStreetlights hum a quiet tune";
  j.params["max_seconds"] = 90.0;
  j.params["cot"] = "melody";
  j.params["abc"] = "X:1\nK:C\n";
  auto l = vp::build_audio(j);
  REQUIRE_OK(l);
  const Json* lyr = find_stage(l->spec, "lyrics");
  REQUIRE(lyr);
  CHECK(jget<std::string>(*lyr, "type", "") == "text-prompt");
  CHECK(jget<std::string>(config_of(lyr), "text", "") ==
        "[Verse]\nStreetlights hum a quiet tune");
  const Json* lg = find_stage(l->spec, "generate-audio");
  CHECK(src_of(lg, 0) == "lyrics");
  CHECK(jget(config_of(lg), "max_seconds", 0.0) == 90.0);
  CHECK(jget<std::string>(config_of(lg), "abc", "") == "X:1\nK:C\n");

  // A score to follow needs a plan; a song needs words and a decoder.
  j.params["cot"] = "off";
  CHECK(!vp::build_audio(j).ok());
  j.params["cot"] = "full";
  j.params["style"] = "";
  j.params["lyrics"] = "";
  CHECK(!vp::build_audio(j).ok());
  j.params["style"] = "jazz";
  j.model.vae.clear();
  CHECK(!vp::build_audio(j).ok());
}

// MiniMax-Music3, in the shape of vpipe's minimax-music3-text-to-music:
// its description the style, its lyrics the beat (always: none, no graph),
// no score planned (no cot, no abc), its own folder's vocoder, the int8
// tier its flow matching takes (accurate left out, as elsewhere).
TEST(graph_builder, minimax_music3_sings_a_description_to_lyrics)
{
  JobSpec j = job_for("minimax-music3", kOpGenerateAudio);
  const std::string caption =
      "Global Metadata\nBasic Attributes: bpm is 96. Acoustic Pop.";
  j.params = {{"style", caption},
              {"lyrics", "[verse]\nMorning light"},
              {"seed", 7}, {"steps", 30},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"sage_attn", true}}}};
  j.model.vae = j.model.dir;
  auto g = vp::build_audio(j);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-audio");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "lyrics");
  const Json gc = config_of(gen);
  CHECK(jget<std::string>(gc, "style", "") == caption);
  CHECK(!gc.contains("cot") && !gc.contains("abc"));
  CHECK(jget(gc, "ode_steps", 0) == 30);
  CHECK(jget(gc, "i8_gemm", false));
  CHECK(jget<std::string>(gc, "i8_gemm_tier", "") == "token");
  CHECK(!gc.contains("sage_attn"));  // not its stage's
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "audio-vae-decode")),
                          "hf_dir", "") ==
        jget<std::string>(gc, "hf_dir", ""));
  j.params["tuning"]["i8_gemm_tier"] = "accurate";
  auto a = vp::build_audio(j);
  REQUIRE_OK(a);
  CHECK(!config_of(find_stage(a->spec, "generate-audio"))
             .contains("i8_gemm_tier"));
  // No lyrics, no song; no score to follow.
  j.params["lyrics"] = "";
  CHECK(!vp::build_audio(j).ok());
  j.params["lyrics"] = "[instrumental]";
  CHECK(vp::build_audio(j).ok());
  j.params["abc"] = "X:1\nK:C\n";
  CHECK(!vp::build_audio(j).ok());
}

// ACE MUSIC, in the shape of vpipe's ace-music-text-to-music: its
// description the style, its lyrics the beat or none (an instrumental),
// its score planned unless off, its own folder's decoder; its family's
// model-config stage on port 1 only when it has something to say --
// the language model's precision in vpipe's folder names (Auto: the
// release's pick, nothing sent), the lyrics' language, Custom's over
// the one guessed from their script.
TEST(graph_builder, ace_music_writes_a_song_with_its_model_config)
{
  JobSpec j = job_for("ace-music-v1-flash", kOpGenerateAudio);
  j.params = {{"style", "Warm indie pop, an intimate male vocal."},
              {"lyrics", "[Verse]\nThe station clock is running slow"},
              {"seed", 7}, {"steps", 15}, {"cot", "full"},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"lm_weights", "auto"}, {"language", "auto"}}}};
  j.model.vae = j.model.dir;
  auto g = vp::build_audio(j);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-audio");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "lyrics");
  CHECK(find_stage(g->spec, "model-config") == nullptr);
  const Json gc = config_of(gen);
  CHECK(jget<std::string>(gc, "cot", "") == "full");
  CHECK(jget(gc, "ode_steps", 0) == 15);
  CHECK(jget<std::string>(gc, "i8_gemm_tier", "") == "token");
  CHECK(!gc.contains("lm_weights") && !gc.contains("language"));

  // Fine's bf16 language model; Chinese lyrics told by their script.
  j.params["tuning"]["lm_weights"] = "bf16";
  j.params["lyrics_language"] = "zh";
  auto b = vp::build_audio(j);
  REQUIRE_OK(b);
  const Json* mc = find_stage(b->spec, "model-config");
  REQUIRE(mc);
  CHECK(jget<std::string>(*mc, "type", "") == "ace-music-model-config");
  CHECK(jget<std::string>(config_of(mc), "lm", "") == "lm");
  CHECK(jget<std::string>(config_of(mc), "language", "") == "zh");
  CHECK(src_of(find_stage(b->spec, "generate-audio"), 1) == "model-config");
  // Custom's language wins over the guess.
  j.params["tuning"]["language"] = "ja";
  j.params["tuning"]["lm_weights"] = "bits4";
  auto c = vp::build_audio(j);
  REQUIRE_OK(c);
  CHECK(jget<std::string>(config_of(find_stage(c->spec, "model-config")),
                          "language", "") == "ja");
  CHECK(jget<std::string>(config_of(find_stage(c->spec, "model-config")),
                          "lm", "") == "lm-mlx-4bit");
  // An instrumental: no lyrics beat, the config still on port 1.
  j.params["lyrics"] = "";
  auto i = vp::build_audio(j);
  REQUIRE_OK(i);
  CHECK(find_stage(i->spec, "lyrics") == nullptr);
  const Json* ig = find_stage(i->spec, "generate-audio");
  CHECK(src_of(ig, 0) == "");
  CHECK(src_of(ig, 1) == "model-config");
}

// MOSS-SOUNDEFFECT, in the shape of vpipe's moss-soundeffect-m5: the
// caption the style, no lyrics beat (a string beat would be read as the
// caption), the length as max_seconds, Custom's guidance as cfg_scale,
// its int8 tier; its own folder's DAC decoder.
TEST(graph_builder, moss_soundeffect_makes_a_sound_of_its_length)
{
  JobSpec j = job_for("moss-soundeffect-v2", kOpGenerateAudio);
  j.params = {{"style", "A heavy wooden door slams shut, then the latch "
                        "clicks."},
              {"lyrics", ""}, {"seed", 7}, {"steps", 100},
              {"max_seconds", 4.0},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "fast"},
                          {"cfg_scale", 5.0}}}};
  j.model.vae = j.model.dir;
  auto g = vp::build_audio(j);
  REQUIRE_OK(g);
  CHECK(find_stage(g->spec, "lyrics") == nullptr);
  CHECK(find_stage(g->spec, "model-config") == nullptr);
  const Json* gen = find_stage(g->spec, "generate-audio");
  REQUIRE(gen);
  CHECK(jget(*gen, "iports", Json::array()).empty());
  const Json gc = config_of(gen);
  CHECK(jget<std::string>(gc, "style", "").starts_with("A heavy"));
  CHECK(jget(gc, "max_seconds", 0.0) == 4.0);
  CHECK(jget(gc, "cfg_scale", 0.0) == 5.0);
  CHECK(jget(gc, "ode_steps", 0) == 100);
  CHECK(jget<std::string>(gc, "i8_gemm_tier", "") == "fast");
  CHECK(!gc.contains("cot"));
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "audio-vae-decode")),
                          "hf_dir", "") ==
        jget<std::string>(gc, "hf_dir", ""));
}

// SPEECH, in the shape of vpipe's moss-tts-v1.5-speak graph: the words a
// prompt beat, the fields the stage's config, one-shot into a WAV, MOSS's
// own sampling seeded; a voice read from its file by vpipe's stages, mono
// at the codec's rate, one beat, waited for. The codec is job.model.vae.
TEST(graph_builder, moss_tts_speaks_a_voice_from_its_file)
{
  JobSpec j = job_for("moss-tts-v1.5", kOpGenerateSpeech);
  j.params = {{"text", "Hello there. [pause 0.5s] Welcome."},
              {"instruction", "A warm narrator."}, {"quality", ""},
              {"sound_event", "Laughter"}, {"ambient_sound", ""},
              {"language", "English"}, {"duration_tokens", 50},
              {"seed", 9}};
  j.model.vae = "/models/OpenMOSS-Team/MOSS-Audio-Tokenizer";
  auto g = vp::build_speech(j);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".wav");
  const Json* text = find_stage(g->spec, "text");
  REQUIRE(text);
  CHECK(jget<std::string>(*text, "type", "") == "text-prompt");
  CHECK(jget<std::string>(config_of(text), "text", "") ==
        "Hello there. [pause 0.5s] Welcome.");
  const Json* tts = find_stage(g->spec, "speak");
  REQUIRE(tts);
  CHECK(jget<std::string>(*tts, "type", "") == "text-to-speech");
  CHECK(src_of(tts, 0) == "text");
  CHECK(src_of(tts, 1) == "");          // no voice: the slot empty
  CHECK(src_of(tts, 2) == "sampler");
  const Json tc = config_of(tts);
  CHECK(jget<std::string>(tc, "hf_dir", "") == "/models/moss-tts-v1.5");
  CHECK(jget<std::string>(tc, "codec_dir", "") ==
        "/models/OpenMOSS-Team/MOSS-Audio-Tokenizer");
  CHECK(jget<std::string>(tc, "instruction", "") == "A warm narrator.");
  CHECK(jget<std::string>(tc, "sound_event", "") == "Laughter");
  CHECK(jget<std::string>(tc, "language", "") == "English");
  CHECK(!tc.contains("quality") && !tc.contains("ambient_sound"));
  CHECK(jget(tc, "duration_tokens", 0) == 50);
  CHECK(jget(tc, "max_new_tokens", 0) >= 75);
  CHECK(jget(tc, "stream_chunk_frames", -1) == 0);
  CHECK(!jget(tc, "interrupt_on_new_text", true));
  CHECK(!jget(tc, "wait_for_reference", true));
  CHECK(jget<std::string>(tc, "lm_quant", "") == "w8");
  CHECK(!tc.contains("i8_gemm"));
  const Json sc = config_of(find_stage(g->spec, "sampler"));
  CHECK(jget(sc, "seed", 0) == 9 && jget(sc, "top_k", 0) == 25);
  const Json* save = find_stage(g->spec, "save-audio");
  CHECK(src_of(save, 0) == "speak");
  CHECK(jget(config_of(save), "sample_rate", 0) == 24000);
  CHECK(jget<std::string>(config_of(save), "output_path", "") ==
        g->output.string());

  // A voice: read, mono at 24 kHz, one beat, into port 1 -- waited for.
  j.inputs.push_back({"voice", "/media/voice.m4a", {}, {}});
  j.params["voice_seconds"] = 30.0;  // the stage keeps 12 s of it
  j.params["duration_tokens"] = 0;
  auto v = vp::build_speech(j);
  REQUIRE_OK(v);
  const Json* read = find_stage(v->spec, "voice-read");
  REQUIRE(read);
  CHECK(jget<std::string>(config_of(read), "input_url", "") ==
        "/media/voice.m4a");
  CHECK(jget(config_of(read), "duration_s", 0.0) == 12.0);
  const Json pc = config_of(find_stage(v->spec, "voice-pcm"));
  CHECK(jget(pc, "channels", 0) == 1 &&
        jget(pc, "output_sample_rate", 0) == 24000);
  const Json* stack = find_stage(v->spec, "voice");
  CHECK(jget(config_of(stack), "group_size", -1) == 0);
  const Json* vt = find_stage(v->spec, "speak");
  CHECK(src_of(vt, 1) == "voice");
  CHECK(jget(config_of(vt), "wait_for_reference", false));
  // No length asked: the catalog's longest (300 s at 12.5 a second).
  CHECK(jget(config_of(vt), "max_new_tokens", 0) == 3750);

  // Favor: Fine holds the bf16 as published, no int8 GEMMs; Fast and
  // Med 8-bit weights and int8 GEMMs.
  j.params["tuning"] = {{"w8_weights", false}, {"i8_gemm", false}};
  const Json fine = config_of(find_stage(vp::build_speech(j)->spec,
                                         "speak"));
  CHECK(jget<std::string>(fine, "lm_quant", "") == "bf16");
  CHECK(!jget(fine, "i8_gemm", true));
  j.params["tuning"] = {{"w8_weights", true}, {"i8_gemm", true}};
  const Json fast = config_of(find_stage(vp::build_speech(j)->spec,
                                         "speak"));
  CHECK(jget<std::string>(fast, "lm_quant", "") == "w8");
  CHECK(jget(fast, "i8_gemm", false));

  // Words and a codec are needed.
  j.params["text"] = "";
  CHECK(!vp::build_speech(j).ok());
  j.params["text"] = "Hi.";
  j.model.vae.clear();
  CHECK(!vp::build_speech(j).ok());
}

// DRAMA 3, in the shape of vpipe's drama3-scene graph: the script one
// beat, its voices the stage's `references` -- each its cut file and its
// words, a speaker's tag before all but the first's -- spoken in parts,
// one-shot, at 44.1 kHz; the makers' sampling seeded; no codec of its
// own (codec.pth is beside the model).
TEST(graph_builder, drama3_performs_a_script_in_its_voices)
{
  JobSpec j = job_for("drama-3-int4", kOpGenerateSpeech);
  j.params = {{"text", "<|speaker:0|>[calm] The ship was silent.\n"
                       "<|speaker:1|>[tired] Status report."},
              {"seed", 7}};
  auto g = vp::build_speech(j);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".wav");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "text")), "text",
                          "") == jget<std::string>(j.params, "text", ""));
  const Json* tts = find_stage(g->spec, "speak");
  REQUIRE(tts);
  CHECK(jget<std::string>(*tts, "type", "") == "text-to-speech");
  CHECK(src_of(tts, 0) == "text");
  CHECK(src_of(tts, 1) == "");
  CHECK(src_of(tts, 2) == "sampler");
  Json tc = config_of(tts);
  CHECK(jget<std::string>(tc, "hf_dir", "") == "/models/drama-3-int4");
  CHECK(!tc.contains("codec_dir") && !tc.contains("lm_quant") &&
        !tc.contains("instruction"));
  CHECK(jget(tc, "chunk_text", false));
  CHECK(jget<std::string>(tc, "context", "") == "text");
  CHECK(jget(tc, "max_frames", 0) == 600);
  CHECK(jget(tc, "stream_chunk_frames", -1) == 0);
  CHECK(!jget(tc, "interrupt_on_new_text", true));
  CHECK(!tc.contains("references"));
  const Json sc = config_of(find_stage(g->spec, "sampler"));
  CHECK(jget(sc, "seed", 0) == 7 && jget(sc, "top_k", 0) == 30);
  CHECK(jget(sc, "temperature", 0.0) == 1.0 && jget(sc, "top_p", 0.0) == 0.9);
  const Json* save = find_stage(g->spec, "save-audio");
  CHECK(src_of(save, 0) == "speak");
  CHECK(jget(config_of(save), "sample_rate", 0) == 44100);

  // Two voices: each file with its words, the second's tagged.
  j.params["voices"] = Json::array({{{"text", "We asked over twenty "
                                              "different people."},
                                     {"seconds", 3.9}},
                                    {{"text", "Nobody saw it."},
                                     {"seconds", 13.2}}});
  auto v = vp::build_speech(j, {"/tmp/v0.wav", "/tmp/v1.wav"});
  REQUIRE_OK(v);
  tc = config_of(find_stage(v->spec, "speak"));
  const Json refs = jget(tc, "references", Json::array());
  REQUIRE(refs.size() == 2);
  CHECK(jget<std::string>(refs[0], "audio", "") == "/tmp/v0.wav");
  CHECK(jget<std::string>(refs[0], "text", "") ==
        "We asked over twenty different people.");
  CHECK(jget<std::string>(refs[1], "audio", "") == "/tmp/v1.wav");
  CHECK(jget<std::string>(refs[1], "text", "") ==
        "<|speaker:1|> Nobody saw it.");
  // The stage keeps each voice as long as its cut.
  CHECK(jget(tc, "voice_ref_seconds", 0.0) >= 13.2);
  // A voice without its file or its words: refused.
  CHECK(!vp::build_speech(j, {"/tmp/v0.wav"}).ok());
  j.params["voices"][1]["text"] = "";
  CHECK(!vp::build_speech(j, {"/tmp/v0.wav", "/tmp/v1.wav"}).ok());
  j.params["text"] = "";
  j.params.erase("voices");
  CHECK(!vp::build_speech(j).ok());
}

// A quantized variant made: vpipe's model-quantize from the source folder
// into the path the job names, its scales in BF16 -- what it runs in.
TEST(graph_builder, quantize_model_names_its_output)
{
  JobSpec j = job_for("moss-tts-v1.5-w8g64", kOpQuantizeModel);
  j.model.dir = "/models/OpenMOSS-Team/MOSS-TTS-v1.5";
  j.params = {{"output", "/models/local/.MOSS-TTS-v1.5-8bit.quantizing"},
              {"bits", 8}, {"group_size", 64}};
  auto g = vp::build_quantize_model(j);
  REQUIRE_OK(g);
  const Json qc = config_of(find_stage(g->spec, "quantize"));
  CHECK(jget<std::string>(qc, "src_model", "") ==
        "/models/OpenMOSS-Team/MOSS-TTS-v1.5");
  CHECK(jget<std::string>(qc, "output_name", "") ==
        "/models/local/.MOSS-TTS-v1.5-8bit.quantizing");
  CHECK(jget(qc, "bits", 0) == 8 && jget(qc, "group_size", 0) == 64);
  // Its scales in the dtype it runs in (vpipe's run_dtype).
  CHECK(jget<std::string>(qc, "run_dtype", "") == "bf16");
  j.params.erase("output");
  CHECK(!vp::build_quantize_model(j).ok());
}

// A COMPRESSED copy (DESIGN §8b): a model-quantize pass a part, chained
// -- the DiT from the download, the text encoder from that pass -- the
// passes before the last beside the output, the last into it; a part's
// own options laid under the job's width.
TEST(graph_builder, a_compressed_copy_is_quantized_part_by_part)
{
  JobSpec j = job_for("flux2-klein-9b", kOpQuantizeModel);
  j.model.dir = "/models/black-forest-labs/FLUX.2-klein-9B";
  const std::string out = "/models/compressed/.flux2-klein-9b-4bit.x";
  j.params = {
      {"output", out}, {"bits", 4}, {"group_size", 64},
      {"parts", Json::array(
                    {{{"target", "dit"},
                      {"options", {{"awq", true}, {"bits", 8}}}},
                     {{"target", "text_encoder"},
                      {"options", Json::object()}}})}};
  auto g = vp::build_quantize_model(j);
  REQUIRE_OK(g);
  CHECK(g->spec["stages"].size() == 2);
  const Json* q1 = find_stage(g->spec, "quantize-1");
  const Json* q2 = find_stage(g->spec, "quantize-2");
  REQUIRE(q1 && q2);
  const Json c1 = config_of(q1);
  const Json c2 = config_of(q2);
  CHECK(jget<std::string>(c1, "src_model", "") == j.model.dir.string());
  CHECK(jget<std::string>(c1, "output_name", "") == out + ".pass1");
  CHECK(jget<std::string>(c1, "target", "") == "dit");
  CHECK(jget(c1, "awq", false));
  CHECK(jget(c1, "bits", 0) == 4);  // the job's, not the part's
  CHECK(src_of(q1, 0) == "<none>");
  CHECK(jget<std::string>(c2, "src_model", "") == out + ".pass1");
  CHECK(jget<std::string>(c2, "output_name", "") == out);
  CHECK(jget<std::string>(c2, "target", "") == "text_encoder");
  CHECK(!c2.contains("awq"));
  CHECK(src_of(q2, 0) == "quantize-1");
  CHECK(!jget(c2, "skip_existing", true));
  // Every pass's scales in BF16, whatever a part's options say.
  CHECK(jget<std::string>(c1, "run_dtype", "") == "bf16");
  CHECK(jget<std::string>(c2, "run_dtype", "") == "bf16");
  j.params["parts"] = Json::array({{{"options", Json::object()}}});
  CHECK(!vp::build_quantize_model(j).ok());
}

// The assistant's chat decodes with its MTP head (vpipe's text-chat
// `mtp`): on as the catalog's assistants declare it, off when asked.
// Greedy with no sampler; with one, its config on a sampler-select stage
// feeding text-chat's sampler port -- MTP drafting under it, penalties
// included (DESIGN §15 0k).
TEST(graph_builder, chat_decodes_with_the_mtp_head)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"qwen3.5-9b", "qwen3.8-27b"}) {
    const auto* m = cat->find(id);
    REQUIRE(m != nullptr);
    CHECK(jget(jget(m->engine, "vpipe", Json::object()), "mtp", false));
  }
  JobSpec j = job_for("qwen3.8-27b", kOpChat);
  j.model.dir = "/models/mlx-community/Qwen3.8-27B-OptiQ-4bit";
  j.params = {{"text", "a fox"}, {"mtp", true}};
  auto g = vp::build_chat(j);
  REQUIRE_OK(g);
  const Json* chat = find_stage(g->spec, "text-chat");
  REQUIRE(chat != nullptr);
  CHECK(jget(config_of(chat), "mtp", false) == true);
  CHECK(src_of(find_stage(g->spec, "text-chat"), 0) == "text-prompt");
  CHECK(!config_of(chat).contains("mtp_model"));
  CHECK(find_stage(g->spec, "sampler") == nullptr);
  // Every catalog assistant samples as its card recommends without
  // thinking -- a Qwen as Qwen's (Ternary-Bonsai 2, a Qwen3.8, as its
  // card's Instruct mode: Qwen's), DeepSeek V4.1 as DeepSeek's -- and the
  // job carries it to the graph.
  int qwen = 0, deepseek = 0;
  for (const auto* m : cat->serving(models::Capability::PromptEnhance)) {
    if (m->role != "assistant") {
      continue;
    }
    const Json smp = jget(jget(m->engine, "vpipe", Json::object()),
                          "sampling", Json::object());
    // Inkling 2 as its GGUF states: temperature 1, nothing cut.
    if (m->family == "inkling-2") {
      CHECK(jget(smp, "temperature", 0.0) == 1.0);
      CHECK(jget(smp, "top_p", 0.0) == 1.0);
      CHECK(jget(smp, "top_k", -1) == 0);
      continue;
    }
    // Muse Glimmer as its generation config: 1.0, top-k 64, top-p 0.95.
    if (m->family == "muse-glimmer") {
      CHECK(jget(smp, "temperature", 0.0) == 1.0);
      CHECK(jget(smp, "top_p", 0.0) == 0.95);
      CHECK(jget(smp, "top_k", -1) == 64);
      continue;
    }
    if (m->family == "deepseek-v4.1") {
      CHECK(jget(smp, "temperature", 0.0) == 1.0);
      CHECK(jget(smp, "top_p", 0.0) == 0.95);
      CHECK(jget(smp, "top_k", -1) == 0);
      CHECK(jget(smp, "presence_penalty", -1.0) == 0.0);
      ++deepseek;
      continue;
    }
    CHECK((m->family.rfind("qwen", 0) == 0 ||
           m->family == "ternary-bonsai"));
    CHECK(jget(smp, "temperature", 0.0) == 0.7);
    CHECK(jget(smp, "top_p", 0.0) == 0.8);
    CHECK(jget(smp, "top_k", 0) == 20);
    CHECK(jget(smp, "presence_penalty", 0.0) == 1.5);
    ++qwen;
  }
  CHECK(qwen >= 4);
  CHECK(deepseek == 8);
  j.params["sampling"] = jget(jget(cat->find("qwen3.8-27b")->engine,
                                   "vpipe", Json::object()),
                              "sampling", Json::object());
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  const Json* smp = find_stage(g->spec, "sampler");
  REQUIRE(smp != nullptr);
  CHECK(jget<std::string>(*smp, "type", "") == "sampler-select");
  CHECK(jget(config_of(smp), "temperature", 0.0) == 0.7);
  CHECK(jget(config_of(smp), "top_k", 0) == 20);
  CHECK(jget(config_of(smp), "presence_penalty", 0.0) == 1.5);
  CHECK(jget(config_of(smp), "seed", 1) == 0);
  CHECK(src_of(find_stage(g->spec, "text-chat"), 1) == "sampler");
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "mtp", false));
  j.params.erase("sampling");
  // Kept loaded after the graph for as long as the job says (vpipe's
  // warm hold); none, unloaded with it.
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "keep_loaded",
             -1.0) == 0.0);
  j.params["keep_loaded"] = 600.0;
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "keep_loaded",
             0.0) == 600.0);
  j.params.erase("keep_loaded");
  // Its buffers wired as they load, always; a DFlash 2 drafter only when
  // the job names one, at its bits.
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "wire_weights",
             false));
  CHECK(!config_of(find_stage(g->spec, "text-chat")).contains(
      "draft_model"));
  j.params["draft_model"] = "/models/incoai/Qwen3.8-27B-DFlash2";
  j.params["draft_bits"] = 4;
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "text-chat")),
                          "draft_model", "") ==
        "/models/incoai/Qwen3.8-27B-DFlash2");
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "draft_bits",
             0) == 4);
  j.params.erase("draft_model");
  j.params.erase("draft_bits");
  // A long prefill's GEMMs in int8 only where the model asks (the
  // catalog's engine.vpipe.i8_prefill: Flash-Next's alone).
  CHECK(!config_of(find_stage(g->spec, "text-chat")).contains("i8_prefill"));
  j.params["i8_prefill"] = true;
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "i8_prefill",
             false));
  j.params.erase("i8_prefill");
  {
    const auto* fn = cat->find("qwen3.8-flash-next");
    REQUIRE(fn != nullptr);
    CHECK(jget(jget(fn->engine, "vpipe", Json::object()), "i8_prefill",
               false));
    const auto* q27 = cat->find("qwen3.8-27b-4bit");
    REQUIRE(q27 != nullptr);
    CHECK(!jget(jget(q27->engine, "vpipe", Json::object()), "i8_prefill",
                false));
  }
  j.params["mtp"] = false;
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  CHECK(jget(config_of(find_stage(g->spec, "text-chat")), "mtp", true) ==
        false);
  // A drafter shipped apart: its directory, for text-chat to load beside
  // the model -- as the catalog's uniform 4-bit 27B names its own.
  const auto* q4 = cat->find("qwen3.8-27b-4bit");
  REQUIRE(q4 != nullptr);
  const std::string drafter = jget<std::string>(
      jget(q4->engine, "vpipe", Json::object()), "mtp_drafter", "");
  CHECK(drafter == "qwen3.8-27b-mtp-4bit");
  CHECK(cat->find(drafter) != nullptr &&
        cat->find(drafter)->role == "drafter");
  j.params = {{"text", "a fox"}, {"mtp", true},
              {"mtp_model", "/models/mlx-community/Qwen3.8-27B-MTP-4bit"}};
  g = vp::build_chat(j);
  REQUIRE_OK(g);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "text-chat")),
                          "mtp_model", "") ==
        "/models/mlx-community/Qwen3.8-27B-MTP-4bit");
}

// Ref2VA: the prompt and the references through vpipe's
// video-ref-encoder -- pictures and whole sounds by their files, a clip's
// span (the tail of one continued) cut by vpipe's own stages into a port,
// its sound attached to it -- and, keeping the song, no soundtrack
// decoded: the song is joined over the clip's length.
TEST(graph_builder, minimax_h3_ref2va_references)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Picture 1> sings <Audio 1>"}, {"width", 832},
              {"height", 480}, {"frames", 56}, {"fps", 24.0}, {"steps", 8},
              {"seed", 7}, {"reference_sound", true}};
  std::vector<vp::RefMedia> refs(3);
  refs[0].path = "/p/cat.png";
  refs[0].kind = "image";
  refs[1].path = "/p/song.wav";
  refs[1].kind = "audio";
  refs[1].start_s = 12.5;
  refs[2].path = "/p/clip.mp4";
  refs[2].kind = "video";
  refs[2].list = false;
  refs[2].audio = true;
  refs[2].width = 832;
  refs[2].height = 480;
  refs[2].first = 34;
  refs[2].count = 90;
  refs[2].start_s = 34 / 24.0;
  refs[2].duration_s = 90 / 24.0;
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  CHECK(!find_stage(g->spec, "diffusion-conditioner"));
  const Json* enc = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(enc);
  CHECK(src_of(enc, 0) == "text-prompt" && src_of(enc, 1) == "model-select");
  CHECK(src_of(enc, 2) == "ref1" && src_of(enc, 3) == "ref2");
  const Json ec = config_of(enc);
  CHECK(jget(ec, "frames", 0) == 56);
  CHECK((ec["references"] ==
         Json::array({"/p/cat.png", "/p/song.wav"})));
  CHECK((ec["attach_audio"] == Json::array({2})));
  CHECK(jget(ec, "reference_image_short_edge", 0) == 1024);
  // The clip's span, to the frame; its sound the same span.
  const Json* span = find_stage(g->spec, "ref1-span");
  REQUIRE(span);
  CHECK(jget<std::string>(*span, "type", "") == "temporal-slice");
  CHECK(jget(config_of(span), "start", 0) == 34 &&
        jget(config_of(span), "end", 0) == 124);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "ref1-read")),
                          "input_url", "") == "/p/clip.mp4");
  const Json ar = config_of(find_stage(g->spec, "ref2-read"));
  CHECK(std::abs(jget(ar, "start_s", 0.0) - 34 / 24.0) < 1e-9);
  CHECK(std::abs(jget(ar, "duration_s", 0.0) - 90 / 24.0) < 1e-9);
  CHECK(jget(config_of(find_stage(g->spec, "ref2-pcm")),
             "output_sample_rate", 0) == 32000);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "video-ref-encoder" && oport_of(gen, 0) == 0);
  CHECK(src_of(gen, 7) == "video-ref-encoder" && oport_of(gen, 7) == 1);
  CHECK(src_of(gen, 8) == "video-ref-encoder" && oport_of(gen, 8) == 2);
  CHECK(src_of(gen, 5).empty());
  // The song kept: none decoded, the song joined from 12.5 s for the
  // clip's 56 frames.
  CHECK(!find_stage(g->spec, "audio-vae-decode"));
  CHECK(g->audio_part == "/p/song.wav" && g->audio_is_source);
  CHECK(g->audio_start == 12.5);
  CHECK(std::abs(g->audio_duration - 56 / 24.0) < 1e-9);

  // Every clip and sound cut to the clip's length by the encoder unless
  // kept WHOLE: those by their number in the order it reads them (the
  // list, then the ports), the key kept apart.
  CHECK(!ec.contains("whole_references"));
  refs[1].whole = true;
  refs[2].whole = true;
  auto kept = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(kept);
  CHECK((config_of(find_stage(kept->spec, "video-ref-encoder"))
             ["whole_references"] == Json::array({2, 3})));
  refs[1].whole = false;
  refs[2].whole = false;

  // Its own soundtrack otherwise; references and a first frame never.
  j.params.erase("reference_sound");
  auto own = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(own);
  CHECK(find_stage(own->spec, "audio-vae-decode"));
  CHECK(!own->audio_is_source);
  CHECK(!vp::build_video(j, vp::RefImage{"/p/first.png", {832, 480}},
                         refs).ok());
}

// FL2VA READS PICTURES AS REFERENCES (Ref2VA-like, zero-shot: catalog
// `references` on it), at upstream's 768 short edge -- and, asked
// (param "keyframes_with_references", vpipe's generate-video key of the
// same name), keeps the picture it ends on and a guide beside them.
TEST(graph_builder, fl2va_reads_references_beside_its_keyframes)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Subject 1> is the dog in <Picture 1>."},
              {"width", 832}, {"height", 480}, {"frames", 73},
              {"fps", 24.0}, {"steps", 4}, {"seed", 7}};
  std::vector<vp::RefMedia> refs(2);
  refs[0].path = "/p/dog.png";
  refs[0].kind = "image";
  refs[1].path = "/p/cat.png";
  refs[1].kind = "image";
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  CHECK(!find_stage(g->spec, "diffusion-conditioner"));
  const Json ec = config_of(find_stage(g->spec, "video-ref-encoder"));
  CHECK((ec["references"] == Json::array({"/p/dog.png", "/p/cat.png"})));
  CHECK(jget(ec, "reference_image_short_edge", 0) == 768);
  const Json* gen = find_stage(g->spec, "generate-video");
  CHECK(src_of(gen, 7) == "video-ref-encoder");
  CHECK(!config_of(gen).contains("keyframes_with_references"));
  // A last frame beside them: refused unless asked to keep it so.
  const vp::RefImage last{"/p/end.png", {832, 480}, false, true};
  CHECK(!vp::build_video(j, std::nullopt, refs, last).ok());
  j.params["keyframes_with_references"] = true;
  auto l = vp::build_video(j, std::nullopt, refs, last);
  REQUIRE_OK(l);
  const Json* lg = find_stage(l->spec, "generate-video");
  CHECK(src_of(lg, 6) == "last-latent" && src_of(lg, 5).empty());
  CHECK(src_of(lg, 7) == "video-ref-encoder");
  CHECK(jget(config_of(lg), "keyframes_with_references", false));
  // A first frame too (warned of by the app: its scene may drift).
  const vp::RefImage first{"/p/open.png", {832, 480}, false, true};
  auto fl = vp::build_video(j, first, refs, last);
  REQUIRE_OK(fl);
  CHECK(src_of(find_stage(fl->spec, "generate-video"), 5) ==
        "first-latent");
  // A clip continued through its end from its kept latents, the
  // references read beside it, ending on a picture.
  j.params["continue_guide"] = {{"frames", 22}, {"latents", 7}};
  vp::GuideMedia kept;
  kept.latent = {"/tmp/out/j-continue_latent.vpt", 30, 7, {}};
  kept.audio_latent = {"/tmp/out/j-continue_audio_latent.vpt", 170, 37, {}};
  auto c = vp::build_video(j, std::nullopt, refs, last, nullptr, &kept);
  REQUIRE_OK(c);
  const Json* cg = find_stage(c->spec, "generate-video");
  CHECK(src_of(cg, 12) == "guide-latent" && src_of(cg, 13) == "guide-audio");
  CHECK(src_of(cg, 7) == "video-ref-encoder" && src_of(cg, 6) == "last-latent");
  CHECK(jget(config_of(cg), "keyframes_with_references", false));
  // ...never opening on a picture beside a guide.
  CHECK(!vp::build_video(j, first, refs, last, nullptr, &kept).ok());
  // Not asked: no guide beside references.
  j.params.erase("keyframes_with_references");
  CHECK(!vp::build_video(j, std::nullopt, refs, {}, nullptr, &kept).ok());
}

// PICTURES PINNED at frames of a clip (params "pins"): each encoded as a
// keyframe is, all one list onto port 18, with its frame and how many
// steps it is held -- beside references on Ref2VA, or words alone. A sound
// HELD ("audio_held") goes onto the soundtrack's own port, not the guide's.
TEST(graph_builder, a_clip_is_held_to_pictures_at_its_frames)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Picture 1> dances"}, {"width", 832},
              {"height", 480}, {"frames", 73}, {"fps", 24.0},
              {"steps", 8}, {"seed", 7}};
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/a.png";
  refs[0].kind = "image";
  std::vector<vp::PinMedia> pins(2);
  pins[0].picture = {"/p/a.png", {832, 480}, false, true};
  pins[0].frame = 12;
  pins[0].steps = 4;
  pins[1].picture = {"/p/b.png", {832, 480}, false, true};
  pins[1].frame = 60;
  auto g = vp::build_video(j, std::nullopt, refs, {}, nullptr, nullptr,
                           nullptr, pins);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 18) == "pin-list");
  CHECK(src_of(gen, 7) == "video-ref-encoder");
  CHECK(src_of(gen, 5).empty() && src_of(gen, 6).empty());
  CHECK(jget<std::string>(config_of(gen), "pin_frames", "") == "12,60");
  CHECK(jget<std::string>(config_of(gen), "pin_steps", "") == "4,0");
  // From words alone: the conditioner's, the pins as they were.
  auto w = vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr,
                           nullptr, pins);
  REQUIRE_OK(w);
  CHECK(src_of(find_stage(w->spec, "generate-video"), 18) == "pin-list");
  // None: neither key, nothing on the port.
  auto n = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(n);
  const Json* ng = find_stage(n->spec, "generate-video");
  CHECK(src_of(ng, 18) == "<none>");
  CHECK(!config_of(ng).contains("pin_frames"));
  // Its soundtrack held.
  j.params["audio_guide"] = true;
  vp::GuideMedia song;
  song.sound_only = true;
  song.audio = true;
  song.held = true;
  song.clip = "/p/song.wav";
  song.duration_s = 73 / 24.0;
  auto h = vp::build_video(j, std::nullopt, refs, {}, nullptr, &song,
                           nullptr, pins);
  REQUIRE_OK(h);
  const Json* hg = find_stage(h->spec, "generate-video");
  CHECK(!src_of(hg, 19).empty() && src_of(hg, 13).empty());
  CHECK(src_of(hg, 18) == "pin-list");
}

// A clip MADE TO A SOUND (param "audio_guide", FL2VA): the sound alone a
// guide -- through the audio VAE onto generate-video's guide soundtrack
// port, no picture guide -- beside the keyframe it opens on, and the
// sound itself the clip's soundtrack.
TEST(graph_builder, a_clip_is_made_to_a_sound)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "she speaks to the camera"}, {"width", 640},
              {"height", 352}, {"frames", 124}, {"fps", 24.0},
              {"steps", 4}, {"seed", 7}, {"audio_guide", true}};
  vp::GuideMedia voice;
  voice.sound_only = true;
  voice.audio = true;
  voice.clip = "/p/voice.wav";
  voice.duration_s = 124 / 24.0;
  const vp::RefImage first{"/p/face.png", {640, 352}, false, true};
  auto g = vp::build_video(j, first, {}, {}, nullptr, &voice);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 5) == "first-latent");
  CHECK(src_of(gen, 12).empty() && src_of(gen, 13) == "guide-audio");
  CHECK(!find_stage(g->spec, "guide-read") &&
        !find_stage(g->spec, "guide-latent"));
  CHECK(jget<std::string>(*find_stage(g->spec, "guide-audio"), "type",
                          "") == "audio-vae-encode");
  const Json rd = config_of(find_stage(g->spec, "guide-sound"));
  CHECK(jget<std::string>(rd, "input_url", "") == "/p/voice.wav");
  CHECK(std::abs(jget(rd, "duration_s", 0.0) - 124 / 24.0) < 1e-9);
  // The voice itself the soundtrack: none decoded.
  CHECK(!find_stage(g->spec, "audio-vae-decode"));
  CHECK(g->audio_part == "/p/voice.wav" && g->audio_is_source);
  CHECK(std::abs(g->audio_duration - 124 / 24.0) < 1e-9);
  // Beside references: only where vpipe lays a guide beside them.
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/face.png";
  refs[0].kind = "image";
  CHECK(!vp::build_video(j, std::nullopt, refs, {}, nullptr, &voice).ok());
  j.params["keyframes_with_references"] = true;
  auto r = vp::build_video(j, std::nullopt, refs, {}, nullptr, &voice);
  REQUIRE_OK(r);
  const Json* rg = find_stage(r->spec, "generate-video");
  CHECK(src_of(rg, 7) == "video-ref-encoder" && src_of(rg, 13) == "guide-audio");
  CHECK(jget(config_of(rg), "keyframes_with_references", false));
}

// A clip FOLLOWING A CONTROL CLIP (param "controlnet", FL2VA's
// ControlNet, vpipe 09df9cab): the control read, brought to the clip's
// rate, CUT to its frames, fitted to the frame the denoise makes and
// encoded by the model's VAE onto generate-video's port 15 -- the
// ControlNet and its strength on the config stage. From words alone; a
// 2K clip's draft follows it, its refine does not.
TEST(graph_builder, a_clip_follows_a_control_clip)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a woman dances on a beach"}, {"width", 640},
              {"height", 352}, {"frames", 73}, {"fps", 24.0},
              {"steps", 8}, {"seed", 7},
              {"controlnet", "minimax-h3-controlnet-union-2"},
              {"tuning", {{"controlnet_scale", 0.75}}}};
  j.model.controlnet = "/m/cn/MiniMax-H3-Fun-Controlnet-Union-2.0."
                       "safetensors";
  vp::ControlMedia pose;
  pose.clip = "/p/pose.mov";
  auto g = vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr,
                           &pose);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 15) == "control-latent");
  CHECK(src_of(gen, 14).empty() && src_of(gen, 12).empty() &&
        src_of(gen, 13).empty());
  const Json cfg = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(cfg, "controlnet", "") ==
        j.model.controlnet.string());
  CHECK(std::abs(jget(cfg, "controlnet_scale", 0.0) - 0.75) < 1e-9);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "control-read")),
                          "input_url", "") == "/p/pose.mov");
  CHECK(jget(config_of(find_stage(g->spec, "control-rate")), "output_fps",
             0.0) == 24.0);
  // Cut to the clip's length, fitted to its frame.
  const Json span = config_of(find_stage(g->spec, "control-span"));
  CHECK(jget(span, "start", -1) == 0 && jget(span, "end", 0) == 73);
  const Json fit = config_of(find_stage(g->spec, "control-fit"));
  CHECK(jget(fit, "width", 0) == 640 && jget(fit, "height", 0) == 352);
  const Json* enc = find_stage(g->spec, "control-latent");
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0) == "control-stack" && src_of(enc, 1) == "model-select");
  // Its strength the release's where Custom says none.
  j.params["tuning"] = Json::object();
  auto d = vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr, &pose);
  REQUIRE_OK(d);
  CHECK(jget(config_of(find_stage(d->spec, "minimax-h3-model-config")),
             "controlnet_scale", 0.0) == 1.0);
  // Words alone: no keyframe, reference or guide beside it.
  const vp::RefImage first{"/p/face.png", {640, 352}, false, true};
  CHECK(!vp::build_video(j, first, {}, {}, nullptr, nullptr, &pose).ok());
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/face.png";
  refs[0].kind = "image";
  CHECK(!vp::build_video(j, std::nullopt, refs, {}, nullptr, nullptr,
                         &pose).ok());
  // Beside them where the controller found vpipe laying it so (param
  // "control_beside"): the first frame on port 5, the control on 15.
  JobSpec beside = j;
  beside.params["control_beside"] = true;
  auto bf = vp::build_video(beside, first, {}, {}, nullptr, nullptr, &pose);
  REQUIRE_OK(bf);
  CHECK(src_of(find_stage(bf->spec, "generate-video"), 15) ==
        "control-latent");
  CHECK(!src_of(find_stage(bf->spec, "generate-video"), 5).empty());
  // SEVERAL CONTROLS (a depth beside a pose): the further ones each read
  // and encoded alike, one list on port 17 (16 unwired), a strength each
  // on the config, the first's its controlnet_scale. Ref2VA's references
  // beside them, where vpipe lays it so.
  {
    JobSpec two = beside;
    two.params["controlnet_scales"] = Json::array({0.7, 0.3});
    vp::ControlMedia pd = pose;
    pd.more_clips = {"/p/depth.mov"};
    auto t = vp::build_video(two, std::nullopt, refs, {}, nullptr, nullptr,
                             &pd);
    REQUIRE_OK(t);
    const Json* tg = find_stage(t->spec, "generate-video");
    REQUIRE(tg);
    CHECK(src_of(tg, 15) == "control-latent");
    CHECK(src_of(tg, 16).empty());
    CHECK(src_of(tg, 17) == "control-list");
    const Json* list = find_stage(t->spec, "control-list");
    REQUIRE(list);
    CHECK(jget<std::string>(*list, "type", "") == "tensor-list");
    CHECK(src_of(list, 0) == "control-2-latent");
    CHECK(jget<std::string>(
              config_of(find_stage(t->spec, "control-2-read")),
              "input_url", "") == "/p/depth.mov");
    CHECK(jget(config_of(find_stage(t->spec, "control-2-span")), "end",
               0) == 73);
    const Json tc =
        config_of(find_stage(t->spec, "minimax-h3-model-config"));
    CHECK(jget<std::string>(tc, "controlnet_scales", "") == "0.7, 0.3");
    CHECK(std::abs(jget(tc, "controlnet_scale", 0.0) - 0.7) < 1e-9);
    // One control: no list, no port 17.
    auto o = vp::build_video(beside, std::nullopt, refs, {}, nullptr,
                             nullptr, &pose);
    REQUIRE_OK(o);
    CHECK(!find_stage(o->spec, "control-list"));
    CHECK(src_of(find_stage(o->spec, "generate-video"), 17) == "<none>");
    // Further controls and no first: refused.
    vp::ControlMedia nofirst;
    nofirst.more_clips = {"/p/depth.mov"};
    CHECK(!vp::build_video(two, std::nullopt, refs, {}, nullptr, nullptr,
                           &nofirst).ok());
  }
  // INPAINTED: the clip and its mask read alike, encoded together
  // (vae-encode's mask port) onto generate-video's port 16; a picture
  // mask, one for every frame, read as a picture; either part alone.
  vp::ControlMedia paint;
  paint.inpaint = "/p/dog.mov";
  paint.mask = "/p/dog-mask.mov";
  auto ip = vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr,
                            &paint);
  REQUIRE_OK(ip);
  CHECK(src_of(find_stage(ip->spec, "generate-video"), 16) ==
        "inpaint-latent");
  CHECK(src_of(find_stage(ip->spec, "generate-video"), 15).empty());
  CHECK(src_of(find_stage(ip->spec, "inpaint-latent"), 0) ==
        "inpaint-stack");
  CHECK(src_of(find_stage(ip->spec, "inpaint-latent"), 3) == "mask-stack");
  CHECK(jget<std::string>(config_of(find_stage(ip->spec, "mask-read")),
                          "input_url", "") == "/p/dog-mask.mov");
  CHECK(jget(config_of(find_stage(ip->spec, "inpaint-span")), "end", 0) ==
        73);
  vp::ControlMedia both = paint;
  both.clip = "/p/pose.mov";
  both.mask = "/p/mask.png";
  both.mask_still = true;
  auto bp = vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr,
                            &both);
  REQUIRE_OK(bp);
  CHECK(src_of(find_stage(bp->spec, "generate-video"), 15) ==
        "control-latent");
  CHECK(src_of(find_stage(bp->spec, "inpaint-latent"), 3) == "mask-fit");
  CHECK(find_stage(bp->spec, "mask-read") != nullptr &&
        (*find_stage(bp->spec, "mask-read"))["type"] == "load-image");
  // A mask with no clip to keep: refused.
  vp::ControlMedia half;
  half.mask = "/p/mask.png";
  half.mask_still = true;
  CHECK(!vp::build_video(j, std::nullopt, {}, {}, nullptr, nullptr, &half)
             .ok());
  // No ControlNet's file: refused, not run without it.
  JobSpec bare = j;
  bare.model.controlnet.clear();
  CHECK(!vp::build_video(bare, std::nullopt, {}, {}, nullptr, nullptr,
                         &pose).ok());
  // Past 768P: the draft follows it, at the draft's frame; the refine's
  // config names no ControlNet.
  JobSpec big = j;
  big.params.update({{"width", 1920}, {"height", 1088},
                     {"draft", {{"width", 1376}, {"height", 768}}},
                     {"regenerate", "open-h3-regenerate-2k"},
                     {"regenerate_spec", {{"steps", 3}}}});
  big.model.regenerate_lora = "/m/regen/lora.safetensors";
  big.model.latent_upscaler = "/m/regen/up.safetensors";
  auto r = vp::build_video(big, std::nullopt, {}, {}, nullptr, nullptr,
                           &pose);
  REQUIRE_OK(r);
  const Json rfit = config_of(find_stage(r->spec, "control-fit"));
  CHECK(jget(rfit, "width", 0) == 1376 && jget(rfit, "height", 0) == 768);
  CHECK(src_of(find_stage(r->spec, "generate-video"), 15) ==
        "control-latent");
  CHECK(!config_of(find_stage(r->spec, "regenerate-config"))
             .contains("controlnet"));
  // Without a control, the graph as it always was: 14 ports at most.
  JobSpec plain = j;
  plain.params.erase("controlnet");
  auto p0 = vp::build_video(plain, std::nullopt);
  REQUIRE_OK(p0);
  CHECK(!find_stage(p0->spec, "control-latent"));
  CHECK(!config_of(find_stage(p0->spec, "minimax-h3-model-config"))
             .contains("controlnet"));
}

// Ref2VA from the prompt alone (catalog `references.prompt_only`):
// vpipe's prompt-only request -- the reference encoder with an EMPTY
// list, never the diffusion-conditioner, whose conditioning the Ref2VA
// weights refuse; no picture to open on. FL2VA from words as before.
TEST(graph_builder, minimax_h3_ref2va_from_the_prompt_alone)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "A fox trots through snow at dawn"},
              {"width", 832}, {"height", 480}, {"frames", 39},
              {"fps", 24.0}, {"steps", 8}, {"seed", 7}};
  auto g = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(g);
  CHECK(!find_stage(g->spec, "diffusion-conditioner"));
  const Json* enc = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(enc);
  CHECK(src_of(enc, 0) == "text-prompt" && src_of(enc, 1) == "model-select");
  CHECK(src_of(enc, 2) == "<none>");  // no reference port
  const Json ec = config_of(enc);
  CHECK(ec.contains("references") && ec["references"] == Json::array());
  CHECK(jget(ec, "frames", 0) == 39);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "video-ref-encoder" && oport_of(gen, 0) == 0);
  CHECK(src_of(gen, 7) == "video-ref-encoder" && oport_of(gen, 7) == 1);
  CHECK(src_of(gen, 5).empty());
  CHECK(find_stage(g->spec, "audio-vae-decode"));
  CHECK(!vp::build_video(j, vp::RefImage{"/p/first.png", {832, 480}}, {})
             .ok());

  JobSpec f = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  f.params = j.params;
  auto fg = vp::build_video(f, std::nullopt, {});
  REQUIRE_OK(fg);
  CHECK(find_stage(fg->spec, "diffusion-conditioner"));
  CHECK(!find_stage(fg->spec, "video-ref-encoder"));
}

// TWO PASSES on the model's own DiT: a draft at its share of the size
// under the first pass's LoRAs, its frames by the VAE and a pixel
// upscaler, then a second generate-video at the size under the second's,
// its schedule its own, the draft's sound carried -- keyframes encoded at
// each size, references read once.
TEST(graph_builder, a_clip_is_made_in_two_passes)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "A boy reads on a rooftop"}, {"frames", 39},
              {"fps", 24.0}};
  j.model.latent_upscaler = "/m/Kim2091/UltraSharp";
  j.model.lora = "/l/film.safetensors";
  j.model.more_loras = {"/l/turbo.safetensors", "/l/motion.safetensors"};
  j.params["width"] = 1376;
  j.params["height"] = 768;
  j.params["steps"] = 15;
  j.params["seed"] = 7;
  j.params["lora_scale"] = 1.0;
  j.params["lora_second_scale"] = 0.6;
  j.params["lora2_pass"] = 2;
  j.params["lora3_pass"] = 1;
  j.params["keep_latents"] = true;
  j.params["tuning"] = {{"two_pass", true}, {"two_pass_scale", 0.8},
                        {"two_pass_upscaler", "ultrasharp"},
                        {"two_pass_steps", 3}, {"two_pass_noise", 0.636},
                        {"two_pass_sigmas", "0.636,0.498,0.1579,0"},
                        {"motion_cache", true}, {"sage_attn", true}};
  vp::RefImage first;
  first.path = "/p/open.png";
  first.size = {1376, 768};
  auto g = vp::build_video(j, first, {});
  REQUIRE_OK(g);
  CHECK(g->width == 1376 && g->height == 768);
  const Json* draft = find_stage(g->spec, "generate-video");
  const Json* refine = find_stage(g->spec, "refine");
  REQUIRE(draft);
  REQUIRE(refine);
  const Json dc = config_of(draft), rc = config_of(refine);
  CHECK(jget(dc, "width", 0) == 1088 && jget(dc, "height", 0) == 608);
  CHECK(!dc.contains("keep_loaded") && !dc.contains("dwd_output"));
  CHECK(jget(rc, "width", 0) == 1376 && jget(rc, "height", 0) == 768);
  CHECK(jget(rc, "steps", 0) == 3 && jget<std::int64_t>(rc, "seed", 0) == 8);
  CHECK(jget(dc, "motion_cache", false) && !rc.contains("motion_cache") &&
        jget(rc, "sage_attn", false));
  // Each pass its LoRAs, in the slots they have.
  const Json a = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  const Json b = config_of(find_stage(g->spec, "refine-config"));
  CHECK(a.contains("lora") && !a.contains("lora2") && a.contains("lora3"));
  CHECK(b.contains("lora") && b.contains("lora2") && !b.contains("lora3"));
  CHECK(jget(a, "lora_scale", 0.0) == 1.0 &&
        jget(b, "lora_scale", 0.0) == 0.6);
  CHECK(jget<std::string>(b, "sigmas", "") == "0.636,0.498,0.1579,0" &&
        !b.contains("refine_start_sigma") && !a.contains("sigmas"));
  CHECK(src_of(refine, 9) == "refine-config");
  CHECK(src_of(refine, 11) == "draft-encode");
  CHECK(src_of(refine, 14) == "generate-video" && oport_of(refine, 14) == 1);
  CHECK(jget<std::string>(*find_stage(g->spec, "draft-upscale"), "type",
                          "") == "esrgan-upscale");
  // The picture it opens on, at each pass's size.
  CHECK(src_of(draft, 5) == "first-latent" &&
        src_of(refine, 5) == "first-full-latent");
  CHECK(jget(config_of(find_stage(g->spec, "first-fit")), "width", 0) ==
        1088);
  CHECK(jget(config_of(find_stage(g->spec, "first-full-fit")), "width",
             0) == 1376);
  for (const char* id : {"vae-decode", "audio-vae-decode", "latent-keep",
                         "audio-latent-keep"}) {
    REQUIRE(find_stage(g->spec, id));
    CHECK(src_of(find_stage(g->spec, id), 0) == "refine");
  }
  CHECK(g->frames_tap == "draft-tap");
  // In latent space, from a noise over its steps; pins at each size.
  j.params["tuning"]["two_pass_upscaler"] = "latent";
  j.params["tuning"]["two_pass_sigmas"] = "";
  std::vector<vp::PinMedia> pins(1);
  pins[0].picture = first;
  pins[0].frame = 12;
  g = vp::build_video(j, std::nullopt, {}, std::nullopt, nullptr, nullptr,
                      nullptr, pins);
  REQUIRE_OK(g);
  refine = find_stage(g->spec, "refine");
  REQUIRE(refine);
  CHECK(src_of(refine, 11) == "latent-upscale");
  CHECK(src_of(refine, 18) == "pin-list-full" &&
        src_of(find_stage(g->spec, "generate-video"), 18) == "pin-list");
  CHECK(jget<std::string>(config_of(refine), "pin_frames", "") == "12");
  CHECK(jget(config_of(find_stage(g->spec, "refine-config")),
             "refine_start_sigma", 0.0) == 0.636);
  // Under a method with a grid of its own, the grid starts it; the draft
  // by its short side.
  JobSpec m = j;
  m.params["tuning"]["pika_flex"] = true;
  m.params["tuning"]["two_pass_size_by"] = "edge";
  m.params["tuning"]["two_pass_edge"] = 480;
  g = vp::build_video(m, std::nullopt, {});
  REQUIRE_OK(g);
  CHECK(!config_of(find_stage(g->spec, "refine-config"))
             .contains("refine_start_sigma"));
  CHECK(jget(config_of(find_stage(g->spec, "refine")), "steps", 0) == 3);
  CHECK(jget(config_of(find_stage(g->spec, "generate-video")), "height",
             0) == 480);
  // References: one encoding, read by both.
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/r/hero.png";
  refs[0].kind = "image";
  JobSpec r = j;
  r.model = job_for("minimax-h3-ref2va", kOpGenerateVideo).model;
  r.model.latent_upscaler = j.model.latent_upscaler;
  g = vp::build_video(r, std::nullopt, refs);
  REQUIRE_OK(g);
  refine = find_stage(g->spec, "refine");
  REQUIRE(refine);
  CHECK(src_of(refine, 0) == "video-ref-encoder" &&
        src_of(refine, 7) == "video-ref-encoder");
  CHECK(!find_stage(g->spec, "refine-ref-encoder"));
}

// DWD ULTRAFRAME (DESIGN §4c; vpipe 483e1b2a): Ref2VA under its adapter
// in TWO STAGES -- the draft at 0.533 of the size (the release's 768 x
// 1344 for 1440 x 2560) on the pruned DiT, its latent enlarged by the
// LMS upscaler to the size, the refine (init_latent 11, the draft's
// soundtrack on 14) at the size with the next seed, decoded by the pixel
// head and its soundtrack decoded from the refine; the mode on the config
// beat, nothing kept warm. References are read twice: the draft's at its
// area, the refine's up to a 2048 short edge, never enlarged. No refiner
// after it, no keyframes.
TEST(graph_builder, ultraframe_drafts_then_refines_its_clip)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.model.dit = "/m/Comfy-Org/MiniMax-H3/diffusion_models/"
                "minimax_h3_ref2va_pruned_int8_convrot.safetensors";
  j.model.lora = "/m/Relic-Studios/DWD-UltraFrame/DWD_Ultraframe.safetensors";
  j.model.latent_upscaler = "/m/Alissonerdx/Minimax-H3-ComfyUI/"
                            "latent_upscaler/h3_upscaler_lms_v0.1.safetensors";
  j.params = {{"prompt", "A detective speaks in the rain"},
              {"width", 1440}, {"height", 2560}, {"frames", 124},
              {"fps", 24.0}, {"steps", 4}, {"seed", 7},
              {"tuning", {{"ultraframe", true},
                          {"ultraframe_mode", "cinema"},
                          {"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"video_shift", 12}, {"audio_shift", 6}}}};
  auto g = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(g);
  CHECK(g->width == 1440 && g->height == 2560);
  const Json* draft = find_stage(g->spec, "generate-video");
  const Json* refine = find_stage(g->spec, "refine");
  const Json* up = find_stage(g->spec, "latent-upscale");
  REQUIRE(draft);
  REQUIRE(refine);
  REQUIRE(up);
  const Json dc = config_of(draft);
  CHECK(jget(dc, "width", 0) == 768 && jget(dc, "height", 0) == 1376);
  CHECK(!dc.contains("keep_loaded"));
  CHECK(jget<std::string>(dc, "dit_dir", "") == j.model.dit.string());
  const Json uc = config_of(up);
  CHECK(jget<std::string>(uc, "hf_dir", "") ==
        j.model.latent_upscaler.string());
  CHECK(jget(uc, "width", 0) == 1440 && jget(uc, "height", 0) == 2560);
  CHECK(jget<std::string>(uc, "i8_gemm_tier", "") == "token");
  CHECK(src_of(up, 0) == "generate-video");
  const Json rc = config_of(refine);
  CHECK(jget(rc, "width", 0) == 1440 && jget(rc, "height", 0) == 2560);
  CHECK(jget<std::int64_t>(rc, "seed", 0) == 8);
  CHECK(jget<std::string>(rc, "dit_dir", "") == j.model.dit.string());
  CHECK(jget<std::string>(rc, "i8_gemm_tier", "") == "token");
  CHECK(src_of(refine, 11) == "latent-upscale");
  CHECK(src_of(refine, 14) == "generate-video" && oport_of(refine, 14) == 1);
  CHECK(src_of(refine, 9) == "minimax-h3-model-config");
  CHECK(src_of(refine, 0) == "video-ref-encoder");
  CHECK(src_of(refine, 7) == "video-ref-encoder");
  const Json cfg = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(cfg, "two_stage_mode", "") == "cinema");
  CHECK(jget<std::string>(cfg, "lora", "") == j.model.lora.string());
  CHECK(jget(cfg, "audio_shift", 0.0) == 6.0);
  CHECK(src_of(find_stage(g->spec, "vae-decode"), 0) == "refine");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "vae-decode")),
                          "i8_gemm_tier", "") == "token");
  CHECK(src_of(find_stage(g->spec, "audio-vae-decode"), 0) == "refine");
  CHECK(!find_stage(g->spec, "regenerate"));

  // References: read twice, at each stage's size.
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/r/hero.png";
  refs[0].kind = "image";
  auto rg = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(rg);
  const Json* de = find_stage(rg->spec, "video-ref-encoder");
  const Json* re = find_stage(rg->spec, "refine-ref-encoder");
  REQUIRE(de);
  REQUIRE(re);
  CHECK(jget(config_of(de), "reference_image_short_edge", -1) == 0);
  CHECK(jget<std::int64_t>(config_of(de), "reference_image_max_pixels", 0) ==
        768 * 1376);
  CHECK(jget(config_of(re), "reference_image_short_edge", 0) == 2048);
  CHECK(!jget(config_of(re), "reference_image_upscale", true));
  const Json* rr = find_stage(rg->spec, "refine");
  CHECK(src_of(rr, 0) == "refine-ref-encoder");
  CHECK(src_of(rr, 7) == "refine-ref-encoder" && oport_of(rr, 7) == 1);
  CHECK(src_of(rr, 8) == "refine-ref-encoder" && oport_of(rr, 8) == 2);
  CHECK(src_of(find_stage(rg->spec, "generate-video"), 0) ==
        "video-ref-encoder");

  // Enlarged in PIXEL space: the draft handed out as the pixel head's
  // frames, upscaled once they come (RelayVSR 4x, the arithmetic Settings
  // › Upscaling's but the clip's int8 tier past Accurate), fitted to the size, encoded back to the refine's
  // init latent; the refine from the noise asked, its output the head's.
  JobSpec px = j;
  px.model.latent_upscaler = "/m/kopper/RelayVSR";
  px.params["tuning"]["ultraframe_upscaler"] = "relayvsr";
  px.params["tuning"]["ultraframe_noise"] = 0.55;
  px.params["ultraframe_upscale_tuning"] = {{"i8_gemm", true},
                                            {"i8_gemm_tier", "fast"},
                                            {"sage_attn", true},
                                            {"window", 12}};
  auto pg = vp::build_video(px, std::nullopt, {});
  REQUIRE_OK(pg);
  CHECK(!find_stage(pg->spec, "latent-upscale"));
  CHECK(jget<std::string>(config_of(find_stage(pg->spec, "generate-video")),
                          "dwd_output", "") == "pixels");
  const Json* dd = find_stage(pg->spec, "draft-decode");
  const Json* du = find_stage(pg->spec, "draft-upscale");
  const Json* df = find_stage(pg->spec, "draft-fit");
  const Json* dk = find_stage(pg->spec, "draft-clip");
  const Json* dn = find_stage(pg->spec, "draft-encode");
  REQUIRE(dd && du && df && dk && dn);
  CHECK(src_of(dd, 0) == "generate-video" && src_of(du, 0) == "draft-decode");
  CHECK(src_of(df, 0) == "draft-upscale" && src_of(dk, 0) == "draft-tap" &&
        src_of(dn, 0) == "draft-clip");
  // Its frames counted once enlarged: the phase's progress.
  CHECK(src_of(find_stage(pg->spec, "draft-tap"), 0) == "draft-fit" &&
        pg->frames_tap == "draft-tap" && pg->frames_out == px.params["frames"]);
  CHECK(jget<std::string>(*du, "type", "") == "relayvsr-upscale");
  const Json ru = config_of(du);
  CHECK(jget(ru, "defer_load", false) && jget(ru, "window", 0) == 12);
  CHECK(jget(ru, "output_width", 0) == 4 * 768 &&
        jget(ru, "output_height", 0) == 4 * 1376);
  CHECK(jget<std::string>(ru, "i8_gemm_tier", "") == "token" &&
        jget(ru, "sage_attn", false));
  CHECK(jget(config_of(df), "width", 0) == 1440 &&
        jget(config_of(df), "height", 0) == 2560);
  const Json* pr = find_stage(pg->spec, "refine");
  REQUIRE(pr);
  CHECK(src_of(pr, 11) == "draft-encode" && src_of(pr, 14) == "generate-video");
  CHECK(!config_of(pr).contains("dwd_output"));
  CHECK(jget(config_of(find_stage(pg->spec, "minimax-h3-model-config")),
             "refine_start_sigma", 0.0) == 0.55);
  // The mode's own noise is left to the release's grid.
  CHECK(!cfg.contains("refine_start_sigma"));
  // Kandinsky: each frame at twice, 1.875x asked, its creativity -- and
  // the draft by the VAE, asked for: its latent handed out as ever.
  px.params["tuning"]["ultraframe_vae"] = true;
  px.params["tuning"]["ultraframe_upscaler"] = "kandinsky";
  px.params["ultraframe_upscale_tuning"] = {{"creativity", 2}};
  pg = vp::build_video(px, std::nullopt, {});
  REQUIRE_OK(pg);
  const Json* ku = find_stage(pg->spec, "draft-upscale");
  REQUIRE(ku);
  CHECK(jget<std::string>(*ku, "type", "") == "kandinsky-image-sr");
  CHECK(jget(config_of(ku), "upscale_factor", 0) == 2 &&
        jget(config_of(ku), "creativity", 0) == 2);
  CHECK(!config_of(find_stage(pg->spec, "generate-video"))
             .contains("dwd_output"));
  // 4x-UltraSharp: each frame's four times in 16 bits, whatever the
  // clip's int8 -- slower there -- fitted to the size.
  px.params["tuning"]["ultraframe_upscaler"] = "ultrasharp";
  px.params["tuning"]["i8_gemm"] = true;
  px.params["tuning"]["i8_gemm_tier"] = "token";
  pg = vp::build_video(px, std::nullopt, {});
  REQUIRE_OK(pg);
  const Json* eu = find_stage(pg->spec, "draft-upscale");
  REQUIRE(eu);
  CHECK(jget<std::string>(*eu, "type", "") == "esrgan-upscale");
  const Json ec = config_of(eu);
  CHECK(jget<std::string>(ec, "output_dtype", "") == "u8" &&
        !ec.contains("i8_gemm") && !ec.contains("defer_load") &&
        !jget<std::string>(ec, "hf_dir", "").empty());

  // Without its upscaler, or after a refiner: refused.
  JobSpec bare = j;
  bare.model.latent_upscaler.clear();
  CHECK(!vp::build_video(bare, std::nullopt, {}).ok());
}

// A continuation's seam: its decoded frames matched to the tail it was
// given -- content-aware-continuation between the decode and the writer,
// reading the same stacked tail the encoder does, its config the
// catalog's. A clip only referred to (not continued) is left alone.
TEST(graph_builder, a_continuation_is_matched_at_its_seam)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "[video continuation + audio reference] ..."},
              {"width", 832}, {"height", 480}, {"frames", 124},
              {"fps", 24.0}, {"steps", 8}, {"seed", 7}};
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/guide.mov";
  refs[0].kind = "video";
  refs[0].list = false;
  refs[0].audio = true;
  refs[0].continues = true;
  refs[0].width = 832;
  refs[0].height = 480;
  refs[0].count = 56;
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  const Json* seam = find_stage(g->spec, "seam");
  REQUIRE(seam);
  CHECK(jget<std::string>(*seam, "type", "") ==
        "content-aware-continuation");
  CHECK(src_of(seam, 0) == "vae-decode" && src_of(seam, 1) == "ref1");
  CHECK(jget(config_of(seam), "window", 0) == 4);
  // Its tone only: across a moving shot's seam the shift it measures is
  // the camera's.
  CHECK(jget(config_of(seam), "apply_geometry", true) == false);
  CHECK(src_of(find_stage(g->spec, "video-ref-encoder"), 2) == "ref1");
  CHECK(src_of(find_stage(g->spec, "save-video"), 0) == "seam");

  refs[0].continues = false;
  auto ref = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(ref);
  CHECK(!find_stage(ref->spec, "seam"));
  CHECK(src_of(find_stage(ref->spec, "save-video"), 0) == "vae-decode");
  JobSpec f = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  f.params = {{"prompt", "a fox"}, {"width", 832}, {"height", 480},
              {"frames", 39}};
  auto words = vp::build_video(f, std::nullopt);
  REQUIRE_OK(words);
  CHECK(!find_stage(words->spec, "seam"));
}

// A MiniMax H3 clip asked to KEEP its latents (DESIGN §4e):
// generate-video's video and audio latents written by save-tensor beside
// the clip -- a
// regenerated clip's its draft's, before the upscaler; a clip that keeps
// a song's sound, its video latent alone.
TEST(graph_builder, an_h3_clip_keeps_its_latents)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a fox"}, {"width", 832}, {"height", 480},
              {"frames", 39}};
  // Unasked: none written.
  auto plain = vp::build_video(j, std::nullopt);
  REQUIRE_OK(plain);
  CHECK(!find_stage(plain->spec, "latent-keep") && plain->latent.empty());
  j.params["keep_latents"] = true;
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json* lk = find_stage(g->spec, "latent-keep");
  const Json* ak = find_stage(g->spec, "audio-latent-keep");
  REQUIRE(lk && ak);
  CHECK(jget<std::string>(*lk, "type", "") == "save-tensor");
  CHECK(src_of(lk, 0) == "generate-video" && oport_of(lk, 0) == 0);
  CHECK(src_of(ak, 0) == "generate-video" && oport_of(ak, 0) == 1);
  CHECK(g->latent == fs::path(jget<std::string>(config_of(lk), "path", "")));
  CHECK(g->latent.parent_path() == "/tmp/out");
  CHECK(!g->audio_latent.empty());
  // Regenerated: the draft's.
  JobSpec r = j;
  r.params["width"] = 2560;
  r.params["height"] = 1440;
  r.params["draft"] = {{"width", 1376}, {"height", 768}};
  r.model.regenerate_lora = "/m/regen/lora.safetensors";
  r.model.latent_upscaler = "/m/regen/up.safetensors";
  auto rg = vp::build_video(r, std::nullopt);
  REQUIRE_OK(rg);
  CHECK(src_of(find_stage(rg->spec, "latent-keep"), 0) == "generate-video");
  CHECK(jget(config_of(find_stage(rg->spec, "generate-video")), "width",
             0) == 1376);
  // A family that keeps none writes none, asked or not.
  JobSpec other = j;
  other.model.engine["vpipe"].erase("keeps_latents");
  auto o = vp::build_video(other, std::nullopt);
  REQUIRE_OK(o);
  CHECK(!find_stage(o->spec, "latent-keep") && o->latent.empty());
}

// A Ref2VA continuation CARRIES the clip's kept latents (DESIGN §4e):
// its pixels still on their port for the vision tower, a load-tensor
// window of its video latent on the next -- folded onto it -- and of its
// soundtrack's in place of its sound's PCM. The encoder skips both VAEs.
TEST(graph_builder, a_ref2va_continuation_carries_the_clips_latents)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "[video continuation + audio reference] ..."},
              {"width", 832}, {"height", 480}, {"frames", 124},
              {"fps", 24.0}};
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/clip.mov";
  refs[0].kind = "video";
  refs[0].list = false;
  refs[0].audio = true;
  refs[0].continues = true;
  refs[0].width = 832;
  refs[0].height = 480;
  refs[0].first = 34;
  refs[0].count = 90;
  refs[0].latent = {"/tmp/out/j-continue_latent.vpt", 10, 27, {}};
  refs[0].audio_latent = {"/tmp/out/j-continue_audio_latent.vpt", 57, 150,
                          {}};
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  const Json* enc = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(enc);
  CHECK(src_of(enc, 2) == "ref1");   // its pixels
  CHECK(src_of(enc, 3) == "ref2");   // its video latent
  CHECK(src_of(enc, 4) == "ref3");   // its soundtrack's
  CHECK(src_of(enc, 5) == "<none>");
  const Json* v = find_stage(g->spec, "ref2");
  REQUIRE(v);
  CHECK(jget<std::string>(*v, "type", "") == "load-tensor");
  const Json vc = config_of(v);
  CHECK(jget(vc, "axis", 0) == 1 && jget(vc, "start", 0) == 10 &&
        jget(vc, "count", 0) == 27);
  CHECK(jget(vc["sideband"], "latent", false) &&
        jget(vc["sideband"], "attach", false));
  const Json ac = config_of(find_stage(g->spec, "ref3"));
  CHECK(jget(ac, "axis", 0) == 2 && jget(ac, "count", 0) == 150);
  // No PCM port: the sound comes as its latent.
  CHECK(!config_of(enc).contains("attach_audio"));
  CHECK(!find_stage(g->spec, "ref3-pcm"));
  // The seam is still matched to its pixels.
  CHECK(src_of(find_stage(g->spec, "seam"), 1) == "ref1");
  // No latents kept: as before, the sound on its port.
  refs[0].latent = {};
  refs[0].audio_latent = {};
  auto plain = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(plain);
  CHECK(jget<std::string>(*find_stage(plain->spec, "ref2"), "type", "") ==
        "temporal-stack");
  CHECK(config_of(find_stage(plain->spec, "video-ref-encoder"))
            .contains("attach_audio"));
}

// An FL2VA continuation is GUIDED through the clip's tail (DESIGN §4e):
// the windows of its kept latents on generate-video's guide ports (12
// video, 13 audio) -- or, none kept, its tail's frames fitted to the
// clip and through the video VAE, its sound through the audio VAE. No
// reference encoder, no seam: its first frames redo the tail.
TEST(graph_builder, an_fl2va_continuation_is_guided_through_the_tail)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "the fox runs on"}, {"width", 832},
              {"height", 480}, {"frames", 141}, {"fps", 24.0},
              {"continue_guide", {{"frames", 22}, {"latents", 7}}}};
  vp::GuideMedia kept;
  kept.latent = {"/tmp/out/j-continue_latent.vpt", 30, 7, {}};
  kept.audio_latent = {"/tmp/out/j-continue_audio_latent.vpt", 170, 37, {}};
  auto g = vp::build_video(j, std::nullopt, {}, {}, nullptr, &kept);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 12) == "guide-latent" && src_of(gen, 13) == "guide-audio");
  CHECK(src_of(gen, 5).empty() && src_of(gen, 11).empty());
  const Json lv = config_of(find_stage(g->spec, "guide-latent"));
  CHECK(jget(lv, "axis", 0) == 1 && jget(lv, "start", 0) == 30 &&
        jget(lv, "count", 0) == 7);
  const Json la = config_of(find_stage(g->spec, "guide-audio"));
  CHECK(jget(la, "axis", 0) == 2 && jget(la, "count", 0) == 37);
  CHECK(!find_stage(g->spec, "video-ref-encoder"));
  CHECK(!find_stage(g->spec, "seam"));
  // Its own latents kept only when asked for.
  CHECK(!find_stage(g->spec, "latent-keep"));
  // None kept: the tail encoded here, at the clip's size.
  vp::GuideMedia enc;
  enc.clip = "/p/clip.mov";
  enc.first = 102;
  enc.count = 22;
  enc.width = 1280;
  enc.height = 720;
  enc.audio = true;
  enc.start_s = 4.25;
  enc.duration_s = 22 / 24.0;
  auto e = vp::build_video(j, std::nullopt, {}, {}, nullptr, &enc);
  REQUIRE_OK(e);
  const Json* eg = find_stage(e->spec, "generate-video");
  CHECK(src_of(eg, 12) == "guide-latent" && src_of(eg, 13) == "guide-audio");
  CHECK(jget<std::string>(*find_stage(e->spec, "guide-latent"), "type",
                          "") == "vae-encode");
  CHECK(src_of(find_stage(e->spec, "guide-latent"), 0) == "guide-stack");
  const Json span = config_of(find_stage(e->spec, "guide-span"));
  CHECK(jget(span, "start", 0) == 102 && jget(span, "end", 0) == 124);
  const Json fit = config_of(find_stage(e->spec, "guide-fit"));
  CHECK(jget(fit, "width", 0) == 832 && jget(fit, "height", 0) == 480);
  CHECK(jget<std::string>(*find_stage(e->spec, "guide-audio"), "type",
                          "") == "audio-vae-encode");
  CHECK(jget(config_of(find_stage(e->spec, "guide-sound")), "start_s",
             0.0) == 4.25);
  // Silent: no audio guide.
  enc.audio = false;
  auto s2 = vp::build_video(j, std::nullopt, {}, {}, nullptr, &enc);
  REQUIRE_OK(s2);
  CHECK(src_of(find_stage(s2->spec, "generate-video"), 13).empty());
  // Opening on a picture beside it: refused.
  vp::RefImage pic{"/tmp/fox.png", {832, 480}, false, true};
  CHECK(!vp::build_video(j, pic, {}, {}, nullptr, &kept).ok());
}

// RENDER INTERPOLATED (DESIGN §4u): a clip's span fed 8-bit through a
// valtz-source, temporal-resample's `rife` at the rate asked -- the
// model's flownet.pkl its hf_dir, the flow scale's choice its
// rife_scale, the scene cut as kept -- written at that rate, as many
// frames as keep its length; its sound joined from the source.
TEST(graph_builder, a_clip_is_interpolated_by_rife)
{
  JobSpec j = job_for("rife-4.25", kOpInterpolateVideo);
  j.model.dir = "/m/hzwer/Practical-RIFE/4.25/flownet.pkl";
  j.params = {{"fps", 60.0}, {"first", 10}, {"count", 124},
              {"tuning", {{"flow_scale", "half"},
                          {"scene_threshold", 0.3}}}};
  JobInput in;
  in.role = "source";
  in.path = "/p/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 960;
  in.info.frame.height = 544;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 200;
  in.info.has_audio = true;
  j.inputs = {in};
  auto g = vp::build_interpolate_video(j);
  REQUIRE_OK(g);
  const Json rs = config_of(find_stage(g->spec, "resample"));
  CHECK(jget<std::string>(*find_stage(g->spec, "resample"), "type", "") ==
        "temporal-resample");
  CHECK(src_of(find_stage(g->spec, "resample"), 0) == "read");
  CHECK(jget<std::string>(rs, "method", "") == "rife");
  CHECK(jget(rs, "output_fps", 0.0) == 60.0);
  CHECK(jget(rs, "input_fps", 0.0) == 24.0);
  CHECK(jget<std::string>(rs, "hf_dir", "") ==
        "/m/hzwer/Practical-RIFE/4.25/flownet.pkl");
  CHECK(jget(rs, "rife_scale", 0.0) == 0.5);
  CHECK(jget(rs, "scene_threshold", 0.0) == 0.3);
  CHECK(!rs.contains("flow_scale"));
  const Json w = config_of(find_stage(g->spec, "write"));
  CHECK(jget(w, "fps", 0.0) == 60.0);
  CHECK(jget(w, "frames", 0) == 310);  // 124 at 24 -> 60, its length
  REQUIRE(g->movie);
  CHECK(g->movie->stage == "read");
  CHECK(g->movie->first == 10 && g->movie->count == 124);
  CHECK(g->movie->sample == media::Sample::U8);
  CHECK(jget(g->movie->tags, "fps_num", 0) == 24);
  CHECK(g->audio_part == fs::path("/p/clip.mov"));
  CHECK(std::abs(g->audio_start - 10 / 24.0) < 1e-9);
  CHECK(std::abs(g->audio_duration - 124 / 24.0) < 1e-9);
  // Auto's scale: the release's advice, vpipe's 0.
  j.params["tuning"] = Json::object();
  auto a = vp::build_interpolate_video(j);
  REQUIRE_OK(a);
  CHECK(jget(config_of(find_stage(a->spec, "resample")), "rife_scale",
             -1.0) == 0.0);
  j.params.erase("fps");
  CHECK(!vp::build_interpolate_video(j).ok());
}

// GUIDES (DESIGN §4e Guides): a clip's depth by Depth Pro 2, drawn grey
// by the plugin's valtz-depth-map -- or vpipe's colours -- read 8-bit at
// its short side asked; its people's poses found by YOLOX, tracked by
// ByteTrack, posed by RTMW and drawn by skeleton-to-video.
// TO 3D (DESIGN §6c): the cut-out picture read by load-image, alpha kept,
// into generate-mesh -> save-mesh (a .glb) with TRELLIS.2's companions,
// or TripoSplat's config + generate-gaussians -> save-gaussians (a .ply),
// no Sage on TripoSplat.
// A SCENE's Gaussians (Depth Anything 3, vpipe's views-to-gaussians): its
// views read whole and stacked as one beat, read at `process_res`, its
// int8 tiers without Sage, written as a PLY.
TEST(graph_builder, a_scene_is_made_gaussians_from_its_views)
{
  JobSpec j = job_for("da3-giant-1.1", kOpMakeGaussians);
  j.model.dir = "/m/depth-anything/DA3-GIANT-1.1";
  j.params = {{"seed", 3},
              {"scene", true},
              {"process_res", 756},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"sage_attn", true}, {"sage_pv8", true}}}};
  CHECK(!vp::build_to_3d(j).ok());  // no views laid out yet
  j.params["view_files"] = Json::array({"/out/v-000.jpg", "/out/v-001.jpg",
                                        "/out/v-002.jpg"});
  auto g = vp::build_to_3d(j);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".ply");
  const Json* rd = find_stage(g->spec, "read");
  REQUIRE(rd != nullptr);
  CHECK(jget<std::string>(*rd, "type", "") == "load-image");
  CHECK((*rd)["config"]["url"].size() == 3);
  CHECK((*rd)["config"]["url"][2] == "/out/v-002.jpg");
  CHECK(!(*rd)["config"].contains("alpha"));  // read whole, no alpha
  const Json* vw = find_stage(g->spec, "views");
  REQUIRE(vw != nullptr);
  CHECK(jget<std::string>(*vw, "type", "") == "temporal-stack");
  CHECK(src_of(vw, 0) == "read");
  CHECK((*vw)["config"]["mode"] == "video");
  CHECK((*vw)["config"]["group_size"] == 3);
  const Json* cf = find_stage(g->spec, "config");
  REQUIRE(cf != nullptr);
  CHECK(jget<std::string>(*cf, "type", "") ==
        "depth-anything-3-model-config");
  CHECK((*cf)["config"]["process_res"] == 756);
  const Json* ga = find_stage(g->spec, "gaussians");
  REQUIRE(ga != nullptr);
  CHECK(jget<std::string>(*ga, "type", "") == "generate-gaussians");
  CHECK(src_of(ga, 0) == "views");
  CHECK(src_of(ga, 3) == "config");
  const Json& gc = (*ga)["config"];
  CHECK(gc["hf_dir"] == "/m/depth-anything/DA3-GIANT-1.1");
  CHECK(gc["seed"] == 3);
  CHECK(gc["i8_gemm_tier"] == "token");
  CHECK(!gc.contains("sage_attn"));
  CHECK(!gc.contains("sage_pv8"));
  const Json* wr = find_stage(g->spec, "write");
  REQUIRE(wr != nullptr);
  CHECK(jget<std::string>(*wr, "type", "") == "save-gaussians");
  CHECK(src_of(wr, 0) == "gaussians");
  CHECK((*wr)["config"]["path"] == g->output.string());
  // Every depth kept by vpipe -- the engine cuts by where each landed,
  // the nearest 85% unasked -- and the cameras taken (port 1) for the
  // cloud's own.
  CHECK((*cf)["config"]["depth_percentile"] == 1.0);
  CHECK(std::abs(g->far_keep - 0.85) < 1e-9);
  REQUIRE(!g->cameras_sink.empty());
  const Json* cs = find_stage(g->spec, g->cameras_sink);
  REQUIRE(cs != nullptr);
  CHECK(src_of(cs, 0) == "gaussians");
  CHECK((*cs)["iports"][0]["oport"] == 1);
  CHECK(!g->photo);
  j.params["far_keep"] = 0.2;   // held to half at least
  auto held = vp::build_to_3d(j);
  REQUIRE_OK(held);
  CHECK(std::abs(held->far_keep - 0.5) < 1e-9);
  // The model guesses its camera (port 2 unwired).
  CHECK(src_of(ga, 2).empty());
  // A picture's OWN LENS is NEVER given to the model's Gaussians: the
  // Giant's Gaussians from one posed view have no scale (NaN in the
  // reference). Its cameras port stays unwired.
  j.params["view_files"] = Json::array({"/out/v-000.jpg"});
  j.params["lens_f_px"] = 1366.0;
  j.params["view_width"] = 2048;
  j.params["view_height"] = 1366;
  j.params["lens_to_model"] = true;
  auto lensed = vp::build_to_3d(j);
  REQUIRE_OK(lensed);
  const Json* lg = find_stage(lensed->spec, "gaussians");
  REQUIRE(lg != nullptr);
  CHECK(src_of(lg, 2).empty());
  CHECK(!lensed->photo);
}

// A PHOTO'S CLOUD (Depth Anything 3's depth, ComfyUI's way): the views
// read one a beat into depth-estimate on the model's own config -- a
// picture as a picture, a clip's frames as one video -- its depth,
// confidence and cameras (ports 0, 3, 4) and the views' pixels taken
// through sinks for the engine to place; nothing written by vpipe.
TEST(graph_builder, a_photo_is_made_a_cloud_from_its_depth)
{
  JobSpec j = job_for("da3-giant-1.1", kOpMakeGaussians);
  j.model.dir = "/m/depth-anything/DA3-GIANT-1.1";
  j.params = {{"seed", 3},
              {"scene", true},
              {"output", "photo"},
              {"far_keep", 0.7},
              {"process_res", 1008},
              {"view_files", Json::array({"/out/v-000.jpg"})},
              {"tuning", {{"i8_gemm", true}, {"sage_attn", true}}}};
  auto g = vp::build_to_3d(j);
  REQUIRE_OK(g);
  REQUIRE(g->photo.has_value());
  CHECK(std::abs(g->photo->far_keep - 0.7) < 1e-9);
  // DEPTH PRO 2: its own config -- its focal-length estimator's folder,
  // else none -- and its own arithmetic, SageAttention kept.
  {
    JobSpec dp = j;
    dp.params["depth_pro"] = true;
    dp.params["focal_dir"] = "/m/apple/DepthPro2-focal";
    auto pg = vp::build_to_3d(dp);
    REQUIRE_OK(pg);
    const Json* pc = find_stage(pg->spec, "config");
    REQUIRE(pc != nullptr);
    CHECK(jget<std::string>(*pc, "type", "") == "depth-pro2-model-config");
    CHECK((*pc)["config"]["focal_dir"] == "/m/apple/DepthPro2-focal");
    const Json* pd = find_stage(pg->spec, "depth");
    REQUIRE(pd != nullptr);
    CHECK(src_of(pd, 2) == "config");
    CHECK((*pd)["config"].contains("sage_attn"));
    dp.params.erase("focal_dir");
    auto none = vp::build_to_3d(dp);
    REQUIRE_OK(none);
    CHECK((*find_stage(none->spec, "config"))["config"]["focal_dir"] ==
          "none");
  }
  // No sky asked (the Giant has no sky head): no sink for it.
  CHECK(g->photo->sky_sink.empty());
  {
    // A single-picture model (DA3 Mono / Metric): its SKY taken too,
    // depth-estimate's port 5.
    JobSpec m = j;
    m.params["sky"] = true;
    auto mg = vp::build_to_3d(m);
    REQUIRE_OK(mg);
    REQUIRE(mg->photo.has_value());
    REQUIRE(!mg->photo->sky_sink.empty());
    const Json* ss = find_stage(mg->spec, mg->photo->sky_sink);
    REQUIRE(ss != nullptr);
    CHECK(src_of(ss, 0) == "depth");
    CHECK((*ss)["iports"][0]["oport"] == 5);
  }
  // The least sure 40% dropped unasked; no lens, the model's camera.
  CHECK(std::abs(g->photo->drop_confidence - 0.4) < 1e-9);
  CHECK(g->photo->f_px == 0);
  {
    JobSpec l = j;
    l.params["drop_confidence"] = 0.99;   // held to 0.95
    l.params["lens_f_px"] = 1366.0;
    l.params["view_width"] = 2048;
    l.params["view_height"] = 1366;
    auto lg = vp::build_to_3d(l);
    REQUIRE_OK(lg);
    REQUIRE(lg->photo.has_value());
    CHECK(std::abs(lg->photo->drop_confidence - 0.95) < 1e-9);
    CHECK(lg->photo->f_px == 1366.0);
    CHECK(lg->photo->view_width == 2048 && lg->photo->view_height == 1366);
    // An older vpipe: no f_px sent, the engine places the depths
    // through the lens.
    const Json* d0 = find_stage(lg->spec, "depth");
    REQUIRE(d0 != nullptr);
    CHECK(!(*d0)["config"].contains("f_px"));
    // One that takes it (depth-anything3-picture/1): given to the model.
    l.params["lens_to_model"] = true;
    auto lm = vp::build_to_3d(l);
    REQUIRE_OK(lm);
    const Json* d1 = find_stage(lm->spec, "depth");
    REQUIRE(d1 != nullptr);
    CHECK((*d1)["config"]["f_px"] == 1366.0);
    CHECK(lm->photo->f_px == 1366.0);
    // A clip's frames: their camera the model's own.
    l.params["view_files"] = Json::array({"/out/a.jpg", "/out/b.jpg"});
    auto lc = vp::build_to_3d(l);
    REQUIRE_OK(lc);
    CHECK(lc->photo->f_px == 0);
    const Json* d2 = find_stage(lc->spec, "depth");
    REQUIRE(d2 != nullptr);
    CHECK(!(*d2)["config"].contains("f_px"));
  }
  CHECK(find_stage(g->spec, "gaussians") == nullptr);
  CHECK(find_stage(g->spec, "write") == nullptr);
  CHECK(find_stage(g->spec, "views") == nullptr);   // not stacked
  const Json* cf = find_stage(g->spec, "config");
  REQUIRE(cf != nullptr);
  CHECK(jget<std::string>(*cf, "type", "") ==
        "depth-anything-3-model-config");
  CHECK((*cf)["config"]["process_res"] == 1008);
  const Json* de = find_stage(g->spec, "depth");
  REQUIRE(de != nullptr);
  CHECK(jget<std::string>(*de, "type", "") == "depth-estimate");
  CHECK(src_of(de, 0) == "read");
  CHECK(src_of(de, 2) == "config");
  CHECK((*de)["config"]["hf_dir"] == "/m/depth-anything/DA3-GIANT-1.1");
  CHECK((*de)["config"]["mode"] == "picture");
  CHECK(!(*de)["config"].contains("sage_attn"));
  auto sunk = [&](const std::string& id, const char* from, int port) {
    const Json* s = find_stage(g->spec, id);
    return s != nullptr && src_of(s, 0) == from &&
           (*s)["iports"][0]["oport"] == port;
  };
  CHECK(sunk(g->photo->depth_sink, "depth", 0));
  CHECK(sunk(g->photo->confidence_sink, "depth", 3));
  CHECK(sunk(g->cameras_sink, "depth", 4));
  CHECK(sunk(g->photo->pixels_sink, "read", 0));
  // A clip's frames: one video, their cameras in one world.
  j.params["view_files"] = Json::array({"/out/v-000.jpg", "/out/v-001.jpg"});
  auto clip = vp::build_to_3d(j);
  REQUIRE_OK(clip);
  CHECK((*find_stage(clip->spec, "depth"))["config"]["mode"] == "video");
  // A moving scene is never a photo's cloud.
  j.params["moving"] = true;
  auto mv = vp::build_to_3d(j);
  REQUIRE_OK(mv);
  CHECK(!mv->photo);
}

// What the photo's sinks hand over: vpipe.cameras/1 records read a view
// each (several in one record too); depth and confidence (f32 or f16)
// and pixels (u8 planes, an alpha left out) a view each, K rescaled to
// the depth's size; a view without a camera refused. And a cloud vpipe
// wrote given the first camera, its farthest Gaussians by their depth
// along it left out past `far_keep`, its focus their median.
TEST(graph_builder, a_photos_views_and_cameras_are_read)
{
  const Json rec1 = {{"views", Json::array({
      {{"width", 8}, {"height", 4},
       {"intrinsics", {4, 0, 4, 0, 4, 2, 0, 0, 1}},
       {"extrinsics", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 2, 0, 0, 0, 1}}},
      {{"width", 8}, {"height", 4},
       {"intrinsics", {5, 0, 4, 0, 5, 2, 0, 0, 1}}}})}};
  const Json rec2 = {{"views", Json::array({{{"width", 8}, {"height", 4}}})}};
  const auto cams = vp::camera_views({rec1, rec2});
  REQUIRE(cams.size() == 3);
  CHECK(cams[0].has_k && cams[0].has_w2c);
  CHECK(cams[0].w2c[11] == 2);
  CHECK(cams[1].has_k && !cams[1].has_w2c);
  CHECK(cams[1].K[0] == 5);
  CHECK(!cams[2].has_k);

  auto f32 = [](int w, int h, float v) {
    std::vector<float> f(std::size_t(w) * h, v);
    std::vector<std::uint8_t> b(f.size() * 4);
    std::memcpy(b.data(), f.data(), b.size());
    return make_owned_tensor(Tensor::DType::F32, {1, h, w}, std::move(b),
                             Json::object());
  };
  auto f16 = [](int w, int h, float v) {
    std::vector<_Float16> f(std::size_t(w) * h, _Float16(v));
    std::vector<std::uint8_t> b(f.size() * 2);
    std::memcpy(b.data(), f.data(), b.size());
    return make_owned_tensor(Tensor::DType::F16, {1, h, w}, std::move(b),
                             Json::object());
  };
  // Pixels RGBA at twice the depth's size: red 10, green 20, blue 30.
  std::vector<std::uint8_t> px(4 * 16 * 8, 0);
  std::fill(px.begin(), px.begin() + 128, 10);
  std::fill(px.begin() + 128, px.begin() + 256, 20);
  std::fill(px.begin() + 256, px.begin() + 384, 30);
  auto pixels = make_owned_tensor(Tensor::DType::U8, {4, 8, 16}, px,
                                  Json::object());
  // The camera given at 16 x 8 (twice the depth): K halved for it.
  vp::CameraView big = cams[0];
  big.width = 16;
  big.height = 8;
  big.K = {8, 0, 8, 0, 8, 4, 0, 0, 1};
  auto views = vp::photo_views({f32(8, 4, 2.0f), f32(8, 4, 3.0f)},
                               {f16(8, 4, 1.0f)}, {pixels, nullptr},
                               {big, cams[1]});
  REQUIRE_OK(views);
  REQUIRE(views->size() == 2);
  const media::PhotoView& v0 = (*views)[0];
  CHECK(v0.width == 8 && v0.height == 4);
  CHECK(v0.depth[5] == 2.0f);
  CHECK(v0.confidence.size() == 32);
  CHECK(v0.K[0] == 4 && v0.K[2] == 4 && v0.K[4] == 4 && v0.K[5] == 2);
  CHECK(v0.w2c[11] == 2);
  CHECK(v0.rgb_width == 16 && v0.rgb.size() == 3 * 128);
  CHECK(v0.rgb[0] == 10 && v0.rgb[128] == 20 && v0.rgb[256] == 30);
  CHECK((*views)[1].confidence.empty());
  CHECK((*views)[1].rgb.empty());
  CHECK(v0.sky.empty());
  // Depth Pro 2's camera: no record, its depth's sideband's focal length,
  // the principal point its middle; none where a depth says none.
  {
    auto dp = f32(8, 4, 2.0f);
    auto withf = std::make_shared<Tensor>(*dp);
    withf->meta = {{"focal_length_px", 6.0}};
    const auto pc = vp::cameras_of_depth({withf});
    REQUIRE(pc.size() == 1);
    CHECK(pc[0].has_k && pc[0].width == 8 && pc[0].height == 4);
    CHECK(pc[0].K == (std::array<double, 9>{6, 0, 4, 0, 6, 2, 0, 0, 1}));
    CHECK(vp::cameras_of_depth({dp}).empty());
    CHECK(vp::cameras_of_depth({withf, dp}).empty());
  }
  // A sky score where the model gives one: kept as the view's.
  {
    auto sk = vp::photo_views({f32(8, 4, 2.0f)}, {}, {}, {cams[0]},
                              {f32(8, 4, 0.75f)});
    REQUIRE_OK(sk);
    REQUIRE((*sk)[0].sky.size() == 32);
    CHECK((*sk)[0].sky[9] == 0.75f);
    // ...one of another size: none.
    auto off = vp::photo_views({f32(8, 4, 2.0f)}, {}, {}, {cams[0]},
                               {f32(4, 4, 0.75f)});
    REQUIRE_OK(off);
    CHECK((*off)[0].sky.empty());
  }
  // A picture of an odd width, its rows padded to a pitch (load-image's
  // decoder): read by its strides. 5 wide, 8 a row; each pixel its
  // channel x 100 + row x 10 + column, the padding 255.
  {
    std::vector<std::uint8_t> padded(3 * 4 * 8, 255);
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 5; ++x) {
          padded[std::size_t(c * 32 + y * 8 + x)] =
              std::uint8_t(c * 100 + y * 10 + x);
        }
      }
    }
    auto base = make_owned_tensor(Tensor::DType::U8, {3, 4, 8}, padded,
                                  Json::object());
    auto odd = std::make_shared<Tensor>(*base);
    odd->shape = {3, 4, 5};
    odd->strides = {32, 8, 1};
    auto v = vp::photo_views({f32(8, 4, 2.0f)}, {}, {odd}, {cams[0]});
    REQUIRE_OK(v);
    const media::PhotoView& o = (*v)[0];
    REQUIRE(o.rgb_width == 5 && o.rgb_height == 4 && o.rgb.size() == 60);
    bool all = true;
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 5; ++x) {
          all = all && o.rgb[std::size_t(c * 20 + y * 5 + x)] ==
                           c * 100 + y * 10 + x;
        }
      }
    }
    CHECK(all);
  }
  // The size a picture is handed over at: a width of 64s, the shape kept.
  {
    const media::PixelSize a = media::packed_size({7327, 4887}, 2048);
    CHECK(a.width == 2048 && a.height == 1366);
    const media::PixelSize b = media::packed_size({4887, 7327}, 2048);
    CHECK(b.width == 1344 && b.height == 2016);
    const media::PixelSize c = media::packed_size({1281, 726}, 2048);
    CHECK(c.width == 1280 && c.height == 726);
    const media::PixelSize d = media::packed_size({472, 1024}, 1024);
    CHECK(d.width == 448 && d.height == 972);
    const media::PixelSize e = media::packed_size({30, 20}, 1024);
    CHECK(e.width == 64 && e.height == 42);
  }
  CHECK(!vp::photo_views({f32(8, 4, 2.0f)}, {}, {}, {cams[2]}).ok());
  CHECK(!vp::photo_views({}, {}, {}, {}).ok());

  // vpipe's cloud: ten Gaussians straight ahead of an unmoved camera,
  // OpenCV's z 1 .. 10 (Valtz's y).
  media::Splats s;
  s.count = 10;
  for (int i = 0; i < 10; ++i) {
    s.position.insert(s.position.end(), {0, float(i + 1), 0});
    s.scale.insert(s.scale.end(), {-3, -3, -3});
    s.rotation.insert(s.rotation.end(), {1, 0, 0, 0});
    s.opacity.push_back(1);
    s.dc.insert(s.dc.end(), {0, 0, 0});
  }
  const fs::path ply = fs::temp_directory_path() / "valtz-stamp-test.ply";
  REQUIRE_OK(media::write_splats_ply({{&s, media::mat4_identity()}}, ply));
  vp::CameraView id;
  id.has_k = true;
  id.width = 8;
  id.height = 4;
  id.K = {4, 0, 4, 0, 4, 2, 0, 0, 1};
  REQUIRE_OK(vp::stamp_camera(ply, id, 0.7));
  auto back = media::read_splats(ply);
  REQUIRE_OK(back);
  CHECK(back->count == 7);   // depths 1 .. 7 kept
  for (std::size_t i = 0; i < back->count; ++i) {
    CHECK(back->position[i * 3 + 1] <= 7.0001f);
  }
  REQUIRE(back->camera.present);
  CHECK(std::abs(back->camera.forward.y - 1) < 1e-9);
  CHECK(std::abs(back->camera.focus - 4) < 1e-6);   // 1 .. 7's median
  // 2 atan(half its height / fy): 2 atan(2 / 4).
  CHECK(std::abs(back->camera.yfov - 2 * std::atan(0.5) * 180 / M_PI) <
        1e-6);
  fs::remove(ply);
}

// A clip made MOVING Gaussians (NoPo4D, vpipe 5312e37a): its frames one
// camera's, read at 448, SH degree 0, its record taken whole through a
// valtz-sink -- nothing baked, nothing written by vpipe -- and the seconds
// its frames span carried for the cloud's time.
TEST(graph_builder, a_clip_is_made_moving_gaussians)
{
  JobSpec j = job_for("nopo4d", kOpMakeGaussians);
  j.model.dir = "/m/bralani01/nopo4d";
  j.params = {{"seed", 2},
              {"scene", true},
              {"moving", true},
              {"process_res", 448},
              {"moving_duration", 2.79},
              {"view_files", Json::array({"/out/v-000.jpg",
                                          "/out/v-001.jpg"})},
              {"tuning", {{"i8_gemm", true}, {"sage_attn", true}}}};
  auto g = vp::build_to_3d(j);
  REQUIRE_OK(g);
  const Json* cf = find_stage(g->spec, "config");
  REQUIRE(cf != nullptr);
  CHECK(jget<std::string>(*cf, "type", "") == "nopo4d-model-config");
  CHECK((*cf)["config"]["cameras"] == 1);
  CHECK((*cf)["config"]["process_res"] == 448);
  CHECK((*cf)["config"]["sh_degree"] == 0);
  const Json* ga = find_stage(g->spec, "gaussians");
  REQUIRE(ga != nullptr);
  CHECK(src_of(ga, 0) == "views");
  CHECK(src_of(ga, 3) == "config");
  CHECK(!(*ga)["config"].contains("sage_attn"));
  CHECK(find_stage(g->spec, "write") == nullptr);  // no bake by vpipe
  REQUIRE(!g->gaussians_sink.empty());
  const Json* sk = find_stage(g->spec, g->gaussians_sink);
  REQUIRE(sk != nullptr);
  CHECK(src_of(sk, 0) == "gaussians");
  CHECK(std::abs(g->moving_duration - 2.79) < 1e-9);
  // A scene that does not move (Depth Anything 3): written by vpipe.
  j.params.erase("moving");
  auto still = vp::build_to_3d(j);
  REQUIRE_OK(still);
  CHECK(still->gaussians_sink.empty());
  CHECK(find_stage(still->spec, "write") != nullptr);
}

// vpipe's moving record, in glTF's axes, made Valtz's moving cloud: a
// point and a velocity at (x, -z, y), a rotation turned +90 about X, an
// angular velocity left in the Gaussian's own frame, opacity a logit, a
// scale its log, the colour's and the opacity's DC terms kept.
TEST(graph_builder, a_moving_record_is_valtzs_moving_cloud)
{
  const auto f32 = [](std::vector<std::int64_t> shape,
                      std::vector<float> v) {
    std::vector<std::uint8_t> b(v.size() * 4);
    std::memcpy(b.data(), v.data(), b.size());
    return make_owned_tensor(Tensor::DType::F32, std::move(shape),
                             std::move(b), Json::object());
  };
  std::map<std::string, TensorPtr> items = {
      {"positions", f32({1, 3}, {1, 2, 3})},
      {"scales", f32({1, 3}, {0.5f, 1, 2})},
      {"rotations", f32({1, 4}, {1, 0, 0, 0})},      // w x y z: none
      {"opacities", f32({1}, {0.5f})},
      {"sh", f32({1, 1, 3}, {0.1f, 0.2f, 0.3f})},
      {"times", f32({1}, {0.25f})},
      {"time_variances", f32({1}, {0.02f})},
      {"velocities_forward", f32({1, 3}, {0, 1, 0})},  // up, in glTF
      {"velocities_backward", f32({1, 3}, {0, 0, 1})}, // toward the viewer
      {"angular_velocities_forward", f32({1, 3}, {0, 0, 3})},
      {"angular_velocities_backward", f32({1, 3}, {0, 0, 0})},
      {"opacity_sh", f32({1, 1}, {0.4f})},
  };
  auto c = vp::moving_cloud(items, 2.5);
  REQUIRE_OK(c);
  REQUIRE(c->count == 1);
  CHECK(c->moving);
  CHECK(std::abs(c->duration - 2.5) < 1e-9);
  const auto near = [](double a, double b) { return std::abs(a - b) < 1e-5; };
  CHECK(near(c->position[0], 1) && near(c->position[1], -3) &&
        near(c->position[2], 2));
  CHECK(near(c->vel_fwd[0], 0) && near(c->vel_fwd[1], 0) &&
        near(c->vel_fwd[2], 1));                    // up is Valtz's +Z
  CHECK(near(c->vel_bwd[0], 0) && near(c->vel_bwd[1], -1) &&
        near(c->vel_bwd[2], 0));                    // toward: -Y
  CHECK(near(c->omega_fwd[2], 3));                  // its own frame
  // No turn in glTF is +90 about X in Valtz: (h, h, 0, 0).
  CHECK(near(c->rotation[0], std::sqrt(0.5)) &&
        near(c->rotation[1], std::sqrt(0.5)) && near(c->rotation[2], 0) &&
        near(c->rotation[3], 0));
  CHECK(near(c->opacity[0], 0));                    // logit(0.5)
  CHECK(near(c->scale[0], std::log(0.5)) && near(c->scale[2], std::log(2)));
  CHECK(near(c->dc[1], 0.2));
  CHECK(near(c->time[0], 0.25) && near(c->time_var[0], 0.02));
  CHECK(near(c->opacity_dc[0], 0.4));
  // No motion items: a still cloud.
  for (const char* k : {"times", "time_variances", "velocities_forward",
                        "velocities_backward", "angular_velocities_forward",
                        "angular_velocities_backward", "opacity_sh"}) {
    items.erase(k);
  }
  auto still = vp::moving_cloud(items, 2.5);
  REQUIRE_OK(still);
  CHECK(!still->moving);
}

TEST(graph_builder, a_picture_is_made_a_mesh_or_gaussians)
{
  JobSpec j = job_for("trellis2-4b", kOpMakeMesh);
  j.model.dir = "/m/microsoft/TRELLIS.2-4B";
  j.params = {{"seed", 9},
              {"pipeline", "512"},
              {"texture", "vertex"},
              {"faces", 200000},
              {"texture_size", 1024},
              {"steps", 0},
              {"ss_decoder_dir", "/m/microsoft/TRELLIS-image-large"},
              {"image_encoder_dir", "/m/facebook/dinov3"},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"sage_attn", true}, {"sage_pv8", true}}}};
  CHECK(!vp::build_to_3d(j).ok());  // no picture cut out yet
  j.params["picture"] = "/out/cut.png";
  auto g = vp::build_to_3d(j);
  REQUIRE_OK(g);
  CHECK(g->output.extension() == ".glb");
  const Json* rd = find_stage(g->spec, "read");
  REQUIRE(rd != nullptr);
  CHECK(jget<std::string>(*rd, "type", "") == "load-image");
  CHECK((*rd)["config"]["alpha"] == "keep");
  CHECK((*rd)["config"]["url"][0] == "/out/cut.png");
  const Json* me = find_stage(g->spec, "mesh");
  REQUIRE(me != nullptr);
  CHECK(jget<std::string>(*me, "type", "") == "generate-mesh");
  CHECK(src_of(me, 0) == "read");
  const Json& mc = (*me)["config"];
  CHECK(mc["hf_dir"] == "/m/microsoft/TRELLIS.2-4B");
  CHECK(mc["pipeline"] == "512");
  CHECK(mc["texture"] == "vertex");
  CHECK(mc["faces"] == 200000);
  CHECK(mc["texture_size"] == 1024);
  CHECK(mc["seed"] == 9);
  CHECK(!mc.contains("steps"));  // 0: the release's own
  CHECK(mc["ss_decoder"] == "/m/microsoft/TRELLIS-image-large");
  CHECK(mc["image_encoder"] == "/m/facebook/dinov3");
  CHECK(mc["i8_gemm_tier"] == "token");
  CHECK(mc["sage_attn"] == true);
  const Json* wr = find_stage(g->spec, "write");
  REQUIRE(wr != nullptr);
  CHECK(jget<std::string>(*wr, "type", "") == "save-mesh");
  CHECK(src_of(wr, 0) == "mesh");
  CHECK((*wr)["config"]["path"] == g->output.string());

  // Pixal3D: POSED VIEWS from a folder, no picture read; NAF beside the
  // image encoder.
  JobSpec px = job_for("pixal3d", kOpMakeMesh);
  px.model.dir = "/m/TencentARC/Pixal3D";
  px.params = {{"picture", "/out/cut.png"}, {"views", "/out/j-views"},
               {"pipeline", "auto"},
               {"image_encoder_dir", "/m/facebook/dinov3"},
               {"naf_dir", "/m/valeoai/NAF/naf_release.pth"}};
  auto pg = vp::build_to_3d(px);
  REQUIRE_OK(pg);
  CHECK(find_stage(pg->spec, "read") == nullptr);
  const Json* pm = find_stage(pg->spec, "mesh");
  REQUIRE(pm != nullptr);
  CHECK(jget(*pm, "iports", Json::array()).empty());
  CHECK((*pm)["config"]["views"] == "/out/j-views");
  CHECK((*pm)["config"]["naf"] == "/m/valeoai/NAF/naf_release.pth");
  CHECK((*pm)["config"]["pipeline"] == "auto");
  CHECK(!(*pm)["config"].contains("ss_decoder"));

  JobSpec k = job_for("triposplat", kOpMakeGaussians);
  k.model.dir = "/m/VAST-AI/TripoSplat";
  k.params = {{"seed", 3}, {"picture", "/out/cut.png"}, {"steps", 12},
              {"guidance_scale", 2.5}, {"gaussians", 65536},
              {"tuning", {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                          {"sage_attn", true}}}};
  auto h = vp::build_to_3d(k);
  REQUIRE_OK(h);
  CHECK(h->output.extension() == ".ply");
  const Json* cf = find_stage(h->spec, "config");
  REQUIRE(cf != nullptr);
  CHECK(jget<std::string>(*cf, "type", "") == "triposplat-model-config");
  CHECK((*cf)["config"]["steps"] == 12);
  CHECK((*cf)["config"]["guidance_scale"] == 2.5);
  CHECK((*cf)["config"]["gaussians"] == 65536);
  const Json* ga = find_stage(h->spec, "gaussians");
  REQUIRE(ga != nullptr);
  CHECK(jget<std::string>(*ga, "type", "") == "generate-gaussians");
  CHECK(src_of(ga, 0) == "read");
  CHECK(src_of(ga, 3) == "config");
  CHECK((*ga)["config"]["seed"] == 3);
  CHECK((*ga)["config"]["i8_gemm_tier"] == "token");
  CHECK(!(*ga)["config"].contains("sage_attn"));
  const Json* hw = find_stage(h->spec, "write");
  REQUIRE(hw != nullptr);
  CHECK(jget<std::string>(*hw, "type", "") == "save-gaussians");
  CHECK(src_of(hw, 0) == "gaussians");
}

TEST(graph_builder, a_guide_is_a_clips_depth_or_its_poses)
{
  JobSpec j = job_for("depth-pro2-s", kOpEstimateDepth);
  j.model.dir = "/m/apple/DepthPro2-S";
  j.params = {{"short_side", 512}, {"look", "gray"},
              {"video_mode", "buffered"}, {"window", 12},
              {"intermediate", "prores422hq"}};
  JobInput in;
  in.role = "source";
  in.path = "/p/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 1280;
  in.info.frame.height = 720;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 96;
  in.info.has_audio = true;
  j.inputs = {in};
  auto g = vp::build_guide(j);
  REQUIRE_OK(g);
  REQUIRE(g->movie);
  CHECK(g->movie->sample == media::Sample::U8);
  CHECK(g->movie->size.width == 910 && g->movie->size.height == 512);
  CHECK(g->movie->count == 96);
  CHECK(g->audio_part.empty());  // a guide has no sound
  const Json* de = find_stage(g->spec, "depth");
  REQUIRE(de != nullptr);
  CHECK(jget<std::string>(*de, "type", "") == "depth-estimate");
  CHECK(src_of(de, 0) == "read");
  CHECK(src_of(de, 2) == "depth-config");
  CHECK(jget<std::string>(config_of(de), "mode", "") == "video");
  CHECK(jget<std::string>(config_of(de), "hf_dir", "") ==
        "/m/apple/DepthPro2-S");
  const Json dc = config_of(find_stage(g->spec, "depth-config"));
  CHECK(jget<std::string>(dc, "focal_dir", "") == "none");
  CHECK(jget(dc, "window", 0) == 12);
  CHECK(jget(dc, "overlap", 0) == 3);
  const Json* map = find_stage(g->spec, "map");
  REQUIRE(map != nullptr);
  CHECK(jget<std::string>(*map, "type", "") == ex::kDepthMapType);
  CHECK(src_of(map, 0) == "depth");
  CHECK(jget(map->at("iports").at(0), "oport", -1) == 1);  // inverse depth
  CHECK(src_of(find_stage(g->spec, "write"), 0) == "map");
  CHECK(jget(config_of(find_stage(g->spec, "write")), "frames", 0) == 96);
  // Vpipe's colours: written from its third port, no map.
  j.params["look"] = "color";
  auto c = vp::build_guide(j);
  REQUIRE_OK(c);
  CHECK(find_stage(c->spec, "map") == nullptr);
  const Json* w = find_stage(c->spec, "write");
  CHECK(src_of(w, 0) == "depth");
  CHECK(jget(w->at("iports").at(0), "oport", -1) == 2);

  JobSpec p = job_for("rtmw-x-384x288", kOpEstimatePose);
  p.model.dir = "/m/akore/rtmw-x-384x288";
  p.params = {{"short_side", 0}, {"family", "rtmw"}, {"batch", 8},
              {"flip_test", true}, {"detector_path", "/m/yolox.mlpackage"},
              {"confidence", 0.4}, {"keypoint_score", 0.3},
              {"score_scale", 0.1},
              {"style", "openpose"}, {"face", false}, {"over", "picture"},
              {"intermediate", "prores422hq"}};
  p.inputs = {in};
  auto ps = vp::build_guide(p);
  REQUIRE_OK(ps);
  CHECK(ps->movie->size.width == 1280);
  const Json* det = find_stage(ps->spec, "detect");
  REQUIRE(det != nullptr);
  CHECK(jget<std::string>(config_of(det), "model_path", "") ==
        "/m/yolox.mlpackage");
  CHECK(jget(config_of(det), "confidence_threshold", 0.0) == 0.4);
  CHECK(src_of(find_stage(ps->spec, "track"), 0) == "detect");
  const Json* po = find_stage(ps->spec, "pose");
  CHECK(src_of(po, 1) == "track");
  CHECK(src_of(po, 2) == "pose-config");
  CHECK(jget<std::string>(*find_stage(ps->spec, "pose-config"), "type",
                          "") == "rtmw-pose-model-config");
  CHECK(!config_of(po).contains("i8_gemm"));
  // Its own cut on its own scale (RTMW's raw peaks): 0.3 of 0...1.
  CHECK(std::abs(jget(config_of(po), "min_keypoint_score", 0.0) - 3.0) <
        1e-9);
  // EVERY pose guide's records tidied: scores onto 0...1 by the model's
  // factor, sprawled hands out -- what the drawing reads.
  const Json* ti = find_stage(ps->spec, "tidy");
  REQUIRE(ti != nullptr);
  CHECK(jget<std::string>(*ti, "type", "") == ex::kPoseTidyType);
  CHECK(src_of(ti, 0) == "pose");
  CHECK(jget(config_of(ti), ex::kPoseTidyScale, 0.0) == 0.1);
  const Json* dr = find_stage(ps->spec, "draw");
  CHECK(jget<std::string>(*dr, "type", "") == "skeleton-to-video");
  CHECK(src_of(dr, 0) == "tidy");
  CHECK(jget(config_of(dr), "min_keypoint_score", 0.0) == 0.3);
  CHECK(src_of(dr, 1) == "read");  // over the picture
  CHECK(!jget(config_of(dr), "face", true));
  CHECK(jget(config_of(dr), "width", 0) == 1280);
  CHECK(find_stage(ps->spec, "mirror") == nullptr);
  // A DANCER AND THEIR MIRROR: the plugin's mirror-pose between the poses
  // and the drawing, the frames through it beside them (drawn over).
  p.params["mirror"] = true;
  p.params["mirror_window"] = 5000;
  auto mp = vp::build_guide(p);
  REQUIRE_OK(mp);
  const Json* mi = find_stage(mp->spec, "mirror");
  REQUIRE(mi != nullptr);
  CHECK(jget<std::string>(*mi, "type", "") == ex::kMirrorPoseType);
  CHECK(src_of(mi, 0) == "tidy");
  CHECK(src_of(mi, 1) == "read");
  CHECK(jget(config_of(mi), ex::kMirrorPoseWindow, 0) == 900);  // held
  CHECK(jget(config_of(mi), ex::kMirrorPoseScore, 0.0) == 0.3);
  const Json* md = find_stage(mp->spec, "draw");
  CHECK(src_of(md, 0) == "mirror");
  CHECK(src_of(md, 1) == "mirror");
  CHECK(jget(md->at("iports").at(1), "oport", -1) == 1);
  // On black: no frames through it.
  p.params["over"] = "black";
  auto mb = vp::build_guide(p);
  REQUIRE_OK(mb);
  CHECK(src_of(find_stage(mb->spec, "mirror"), 1) == "<none>");
  CHECK(src_of(find_stage(mb->spec, "draw"), 1) == "<none>");
  p.params.erase("mirror");
  p.params.erase("mirror_window");
  p.params["over"] = "picture";
  // Sapiens' gated mirror: its checkpoint by file. No detector: the
  // picture one person.
  p.params["family"] = "sapiens";
  p.params.erase("detector_path");
  p.params["checkpoint"] = "missing.pth";
  auto sp = vp::build_guide(p);
  REQUIRE_OK(sp);
  CHECK(find_stage(sp->spec, "detect") == nullptr);
  CHECK(jget<std::string>(*find_stage(sp->spec, "pose-config"), "type",
                          "") == "sapiens-pose-model-config");
  CHECK(src_of(find_stage(sp->spec, "pose"), 1).empty());
  // Sapiens' heatmap peaks are on 0...1 already: its factor 1, unless told.
  p.params.erase("score_scale");
  auto s1 = vp::build_guide(p);
  REQUIRE_OK(s1);
  CHECK(jget(config_of(find_stage(s1->spec, "tidy")), ex::kPoseTidyScale,
             0.0) == 1.0);
  CHECK(jget(config_of(find_stage(s1->spec, "pose")), "min_keypoint_score",
             0.0) == 0.3);

  // Edges: no model -- edge-detect's Canny on the frames read 8-bit.
  JobSpec e = job_for("", kOpExtractEdges);
  e.model = {};
  e.params = {{"short_side", 0}, {"low_threshold", 50.0},
              {"high_threshold", 150.0}, {"aperture", 5},
              {"l2_gradient", true}, {"channels", "luma"},
              {"invert", true}, {"intermediate", "prores422hq"}};
  e.inputs = {in};
  auto eg = vp::build_guide(e);
  REQUIRE_OK(eg);
  const Json* ed = find_stage(eg->spec, "edges");
  REQUIRE(ed != nullptr);
  CHECK(jget<std::string>(*ed, "type", "") == "edge-detect");
  CHECK(src_of(ed, 0) == "read");
  const Json ec = config_of(ed);
  CHECK(jget<std::string>(ec, "method", "") == "canny");
  CHECK(jget(ec, "low_threshold", 0.0) == 50.0);
  CHECK(jget(ec, "high_threshold", 0.0) == 150.0);
  CHECK(jget(ec, "aperture", 0) == 5);
  CHECK(jget(ec, "l2_gradient", false));
  CHECK(jget<std::string>(ec, "channels", "") == "luma");
  CHECK(jget(ec, "invert", false));
  CHECK(jget(ec, "output_channels", 0) == 3);
  CHECK(src_of(find_stage(eg->spec, "write"), 0) == "edges");
  CHECK(eg->movie->sample == media::Sample::U8);
}

// A continuation's GUIDE CLEANED (DESIGN §4e): its two graphs of the
// engine's own -- the kept latents' window decoded by the video VAE, its
// frames stacked into one f16 tensor; the cleaned frames fed from memory
// through a valtz-source, stacked, encoded, their latents saved.
TEST(graph_builder, a_guides_frames_are_decoded_and_encoded_for_cleaning)
{
  JobSpec d = job_for("minimax-h3-fl2va", std::string(vp::kOpCleanDecode));
  d.params = {{"latent", "/tmp/out/j-continue_latent.vpt"}, {"start", 35},
              {"count", 7}, {"width", 608}, {"height", 896}};
  auto g = vp::build_clean_decode(d);
  REQUIRE_OK(g);
  CHECK(g->output == fs::path("/tmp/out") / (d.id.str() + "-frames.vpt"));
  const Json lt = config_of(find_stage(g->spec, "latent"));
  CHECK(jget<std::string>(lt, "path", "") ==
        "/tmp/out/j-continue_latent.vpt");
  CHECK(jget(lt, "axis", 0) == 1 && jget(lt, "start", 0) == 35 &&
        jget(lt, "count", 0) == 7);
  CHECK(jget<std::string>(*find_stage(g->spec, "decode"), "type", "") ==
        "vae-decode");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "decode")), "dtype",
                          "") == "f16");
  CHECK(src_of(find_stage(g->spec, "decode"), 0) == "latent");
  CHECK(src_of(find_stage(g->spec, "stack"), 0) == "decode");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "stack")), "mode",
                          "") == "video");
  CHECK(src_of(find_stage(g->spec, "save"), 0) == "stack");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "save")), "path",
                          "") == g->output.string());
  CHECK(g->frames_stage.empty());
  d.params.erase("latent");
  CHECK(!vp::build_clean_decode(d).ok());

  JobSpec e = job_for("minimax-h3-fl2va", std::string(vp::kOpCleanEncode));
  e.params = {{"frames", "/tmp/out/cleaned-frames.vpt"}, {"count", 22},
              {"width", 608}, {"height", 896}};
  auto c = vp::build_clean_encode(e);
  REQUIRE_OK(c);
  CHECK(c->frames_stage == "frames");
  CHECK(c->frames_file == fs::path("/tmp/out/cleaned-frames.vpt"));
  CHECK(jget<std::string>(*find_stage(c->spec, "frames"), "type", "") ==
        valtz::exchange::kSourceType);
  CHECK(src_of(find_stage(c->spec, "stack"), 0) == "frames");
  const Json* enc = find_stage(c->spec, "encode");
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0) == "stack" && src_of(enc, 1) == "model-select");
  CHECK(src_of(find_stage(c->spec, "save"), 0) == "encode");
  CHECK(c->output == fs::path("/tmp/out") / (e.id.str() + "-latent.vpt"));
}

// The cleaning's arithmetic (guide-clean.h): the ramp's weights by where
// each latent frame's frames lie; the kept and cleaned latents mixed by
// them, through vpipe's tensor files; a restored frame's detail on its
// own large-scale tones.
TEST(graph_builder, a_cleaned_guide_is_ramped_in_and_keeps_its_tones)
{
  // A 22-frame guide: [1, 4, 4, 4, 4] then [1, 4], by their middles.
  const auto w = vp::guide_ramp_weights(7);
  REQUIRE(w.size() == 7);
  const double mids[] = {0, 2.5, 6.5, 10.5, 14.5, 17, 19.5};
  for (std::size_t i = 0; i < 7; ++i) {
    CHECK(std::abs(w[i] - mids[i] / 19.5) < 1e-9);
  }
  CHECK(vp::guide_ramp_weights(1) == std::vector<double>{1.0});

  const fs::path dir = test::temp_dir("guide-clean");
  auto write = [&](const fs::path& p, std::vector<std::int64_t> dims,
                   float v, std::string sideband) {
    vp::TensorFile t;
    t.dims = std::move(dims);
    t.bytes.resize(static_cast<std::size_t>(t.count()) * 4);
    auto* f = reinterpret_cast<float*>(t.bytes.data());
    for (std::int64_t i = 0; i < t.count(); ++i) {
      f[i] = v;
    }
    t.sideband = std::move(sideband);
    return vp::write_tensor_file(p, t);
  };
  // Kept: 2 channels, 12 latent frames of 0; the window from 5.
  REQUIRE_OK(write(dir / "kept.vpt", {2, 12, 1, 3}, 0.0f, "{\"k\":1}"));
  REQUIRE_OK(write(dir / "clean.vpt", {2, 7, 1, 3}, 1.0f,
                   "{\"frames\":22}"));
  auto back = vp::read_tensor_file(dir / "clean.vpt");
  REQUIRE_OK(back);
  CHECK(back->dims == std::vector<std::int64_t>({2, 7, 1, 3}));
  CHECK(back->sideband == "{\"frames\":22}");
  REQUIRE_OK(vp::ramp_guide(dir / "kept.vpt", 5, dir / "clean.vpt",
                            dir / "guide.vpt", true));
  auto r = vp::read_tensor_file(dir / "guide.vpt");
  REQUIRE_OK(r);
  CHECK(r->dims == std::vector<std::int64_t>({2, 7, 1, 3}));
  CHECK(r->sideband == "{\"frames\":22}");
  const auto* rf = reinterpret_cast<const float*>(r->bytes.data());
  for (std::int64_t c = 0; c < 2; ++c) {
    for (std::int64_t t = 0; t < 7; ++t) {
      for (std::int64_t i = 0; i < 3; ++i) {
        CHECK(std::abs(rf[(c * 7 + t) * 3 + i] - w[t]) < 1e-6);
      }
    }
  }
  // No ramp: the cleaned alone. A window off the kept ones' end refused.
  REQUIRE_OK(vp::ramp_guide(dir / "kept.vpt", 5, dir / "clean.vpt",
                            dir / "all.vpt", false));
  auto all = vp::read_tensor_file(dir / "all.vpt");
  REQUIRE_OK(all);
  CHECK(reinterpret_cast<const float*>(all->bytes.data())[0] == 1.0f);
  CHECK(!vp::ramp_guide(dir / "kept.vpt", 6, dir / "clean.vpt",
                        dir / "off.vpt", true)
             .ok());

  // A flat 0.3 blurred stays 0.3; a restored frame's checker of +-0.05
  // about 0.8 keeps its checker on the source's 0.3.
  const int W = 64, H = 48;
  const std::size_t plane = static_cast<std::size_t>(W) * H;
  std::vector<float> flat(plane, 0.3f);
  vp::gaussian_blur(flat, W, H, 24);
  for (const float v : flat) {
    CHECK(std::abs(v - 0.3f) < 1e-5f);
  }
  std::vector<float> detail(3 * plane), tone(3 * plane, 0.3f);
  for (std::size_t c = 0; c < 3; ++c) {
    for (int y = 0; y < H; ++y) {
      for (int x = 0; x < W; ++x) {
        detail[c * plane + static_cast<std::size_t>(y) * W + x] =
            0.8f + ((x + y) % 2 ? 0.05f : -0.05f);
      }
    }
  }
  vp::tone_transfer(detail, tone, W, H, 24);
  double mean = 0;
  for (const float v : detail) {
    mean += v;
  }
  mean /= static_cast<double>(detail.size());
  CHECK(std::abs(mean - 0.3) < 0.002);
  const std::size_t mid = static_cast<std::size_t>(H / 2) * W + W / 2;
  CHECK(std::abs(detail[mid] - detail[mid + 1]) > 0.09f);
}

// FL2VA from a picture: the picture is fed at its own size, cropped with
// Lanczos to EXACTLY the clip's frame (vpipe drops an anchor of another
// size and the clip quietly becomes text-to-video), VAE-encoded and
// wired to generate-video's first-keyframe port.
TEST(graph_builder, minimax_h3_clip_opens_on_a_picture)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "the fox runs off"}, {"width", 960},
              {"height", 544}, {"frames", 124}, {"steps", 6}};
  vp::RefImage first{"/tmp/fox.png", {1536, 1024}, false, true};
  auto g = vp::build_video(j, first);
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 1);
  CHECK(g->references[0].stage == "first");
  CHECK(g->references[0].size.width == 1536);
  CHECK(g->references[0].fitted.width == 960 &&
        g->references[0].fitted.height == 544);
  const Json* fit = find_stage(g->spec, "first-fit");
  REQUIRE(fit);
  CHECK(src_of(fit, 0) == "first");
  CHECK(jget<std::string>(config_of(fit), "fit", "") == "crop");
  CHECK(jget(config_of(fit), "width", 0) == 960);
  const Json* enc = find_stage(g->spec, "first-latent");
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0) == "first-fit" && src_of(enc, 1) == "model-select");
  CHECK(src_of(find_stage(g->spec, "generate-video"), 5) == "first-latent");

  // A family that takes no first frame refuses one.
  JobSpec k = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  k.params = j.params;
  k.model.engine["vpipe"]["first_frame"] = false;
  CHECK(!vp::build_video(k, first).ok());
}

// FL2VA's two keyframes: the picture it ends on fitted as the first is
// -- at its own size, cropped to the frame -- but as it looks (the
// request's look is the first's), VAE-encoded into generate-video's
// LAST-keyframe port, 6. Alone (L2VA, vpipe 4a4a1f3a) it is shown to the
// prompt encoder too, on its first picture's port, as vpipe's
// last-frame-to-video graph shows it. Never on a family that ends on
// none.
// One rank of a DiT split with another Mac (DESIGN §11c): the request's
// share and the transport's params on generate-video, the plugin's
// transport named; unsplit, nothing.
TEST(graph_builder, a_split_dits_rank_names_its_transport)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a fox in snow"}, {"width", 640}, {"height", 352},
              {"frames", 39}, {"steps", 8}};
  auto plain = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(plain);
  const Json* pg = find_stage(plain->spec, "generate-video");
  REQUIRE(pg);
  CHECK(!config_of(pg).contains("tensor_parallel"));
  j.params["tensor_parallel"] = {
      {"rank", 1}, {"ranks", 2}, {"heads", {44, 56}},
      {"ffn", {11264, 14336}},
      {"params", {{"role", "connect"}, {"links", {"169.254.1.2:47300"}}}}};
  auto g = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  const Json tp = jget(config_of(gen), "tensor_parallel", Json());
  CHECK(jget<std::string>(tp, "transport", "") == "valtz-tp");
  CHECK(jget<int>(tp, "rank", -1) == 1);
  CHECK(jget(tp, "heads", Json()) == Json({44, 56}));
  CHECK(jget<std::string>(jget(tp, "params", Json()), "role", "") ==
        "connect");
  CHECK(find_stage(g->spec, "vae-decode") != nullptr);
  // The member's rank, the clip made by the other: its denoise alone --
  // the latent written, nothing decoded, no sound, no movie.
  j.params["denoise_only"] = true;
  auto d = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(d);
  const Json* saved = find_stage(d->spec, "denoised");
  REQUIRE(saved);
  CHECK(jget<std::string>(*saved, "type", "") == "save-tensor");
  CHECK(!d->denoised.empty());
  CHECK(d->video_part.empty() && d->audio_part.empty());
  for (const char* gone : {"vae-decode", "save-video", "audio-vae-decode",
                           "save-audio"}) {
    CHECK(find_stage(d->spec, gone) == nullptr);
  }
  // The DECODE split too (a `decode_share`; DESIGN §11c): this Mac's
  // vae-decode a share of it through the same transport, the member's
  // denoise followed by its own share -- decoded, handed over, nothing
  // written -- and generate-video told the bands' floor, not the share.
  j.params.erase("denoise_only");
  j.params["tensor_parallel"]["rank"] = 0;
  j.params["tensor_parallel"]["decode_share"] = {0.0, 0.36};
  j.params["tensor_parallel"]["min_band_rows"] = 2304;
  auto s = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(s);
  const Json* sg = find_stage(s->spec, "generate-video");
  REQUIRE(sg);
  const Json stp = jget(config_of(sg), "tensor_parallel", Json());
  CHECK(!stp.contains("decode_share"));
  CHECK(jget<int>(stp, "min_band_rows", 0) == 2304);
  const Json* sd = find_stage(s->spec, "vae-decode");
  REQUIRE(sd);
  const Json dtp = jget(config_of(sd), "tensor_parallel", Json());
  CHECK(jget<std::string>(dtp, "transport", "") == "valtz-tp");
  CHECK(jget(dtp, "decode_share", Json()) == Json({0.0, 0.36}));
  CHECK(find_stage(s->spec, "save-video") != nullptr);
  j.params["denoise_only"] = true;
  j.params["tensor_parallel"]["rank"] = 1;
  j.params["tensor_parallel"]["decode_share"] = {0.36, 1.0};
  auto m = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(m);
  const Json* md = find_stage(m->spec, "vae-decode");
  REQUIRE(md);
  CHECK(jget(jget(config_of(md), "tensor_parallel", Json()),
             "decode_share", Json()) == Json({0.36, 1.0}));
  CHECK(find_stage(m->spec, "denoised") != nullptr);
  for (const char* gone : {"save-video", "audio-vae-decode", "save-audio"}) {
    CHECK(find_stage(m->spec, gone) == nullptr);
  }
}

// MAGI-2-preview split over Thunderbolt (DESIGN §11c, vpipe
// tensor-parallel-magi2/1): the catalog's widths -- its 24 query heads,
// each MoE head's 256 experts, its own family -- and a rank as H3's: the
// transport named on generate-video (its refine, inside it, on the same
// channel), the conditioner and its negative on both; the member's rank
// its denoise alone, the refined latent written.
// A VIDU S3 clip split (DESIGN §11c, vpipe's tensor-parallel-vidu-s3/1):
// its catalog widths -- 32 heads, the feed-forward following (`ffn` never
// sent: the stage refuses it), Pro in whole quarters, Mini at any head --
// the rank's share and the transport on its stage, its checkpoint
// checked; this Mac's rank writes the clip, the member's writes its own
// and lets it go, no preview.
TEST(graph_builder, a_split_vidu_clip_has_its_two_ranks)
{
  for (const char* id : {"vidu-s3-avatar-pro", "vidu-s3-avatar-mini",
                         "vidu-s3-editing-pro", "vidu-s3-editing-mini"}) {
    const Json tp = jget(jget(job_for(id, kOpGenerateVideo).model.engine,
                              "vpipe", Json()),
                         "tensor_parallel", Json());
    CHECK(jget(tp, "heads", 0) == 32 && jget(tp, "heads_only", false));
    CHECK(jget<std::string>(tp, "needs", "") == "vidu-s3");
    CHECK(jget(tp, "head_group", 0) ==
          (std::string_view(id).ends_with("pro") ? 8 : 1));
  }
  JobSpec j = job_for("vidu-s3-avatar-mini", kOpGenerateVideo);
  j.model.dir = "/m/GensPI/Vidu-S3/avatar-mini";
  j.model.preview = "/m/madebyollin/taehv/taew2_2.safetensors";
  j.params = {{"prompt", "She speaks."}, {"resolution", "384"},
              {"tensor_parallel",
               {{"rank", 0}, {"ranks", 2}, {"heads", {0, 20}},
                {"ffn", {0, 20}}, {"checkpoint_id", true},
                {"params", {{"role", "connect"}}}}}};
  vp::ViduMedia a;
  a.image = "/in/portrait.png";
  a.audio = "/in/speech.wav";
  a.duration = 2.0;
  auto g = vp::build_vidu(j, a);
  REQUIRE_OK(g);
  const Json gtp =
      jget(config_of(find_stage(g->spec, "generate")), "tensor_parallel",
           Json());
  CHECK(jget<std::string>(gtp, "transport", "") == "valtz-tp");
  CHECK(jget(gtp, "heads", Json()) == Json({0, 20}));
  CHECK(jget(gtp, "checkpoint_id", false));
  CHECK(!gtp.contains("ffn"));
  CHECK(find_stage(g->spec, "preview-sink") != nullptr);
  CHECK(!g->video_part.empty() && g->denoised.empty());
  j.params["denoise_only"] = true;
  j.params["tensor_parallel"]["rank"] = 1;
  auto d = vp::build_vidu(j, a);
  REQUIRE_OK(d);
  CHECK(!d->denoised.empty() && d->video_part.empty() &&
        d->audio_part.empty());
  const Json* save = find_stage(d->spec, "save-video");
  REQUIRE(save);
  CHECK(jget<std::string>(config_of(save), "path", "") ==
        d->denoised.string());
  CHECK(find_stage(d->spec, "save-audio") != nullptr);
  CHECK(find_stage(d->spec, "preview-sink") == nullptr);
  CHECK(!config_of(find_stage(d->spec, "generate")).contains("preview_vae"));
}

TEST(graph_builder, a_split_magi2_clip_has_its_two_ranks)
{
  JobSpec j = job_for("magi2-preview", kOpGenerateVideo);
  const Json tp = jget(jget(j.model.engine, "vpipe", Json()),
                       "tensor_parallel", Json());
  CHECK(jget(tp, "heads", 0) == 24 && jget(tp, "ffn", 0) == 256);
  CHECK(jget<std::string>(tp, "needs", "") == "magi2");
  CHECK(!jget(tp, "adapters", true));
  j.params = {{"prompt", "a fox in snow"}, {"width", 1920},
              {"height", 1088}, {"frames", 125}, {"fps", 12.5},
              {"steps", 100},
              {"tensor_parallel",
               {{"rank", 0}, {"ranks", 2}, {"heads", {0, 12}},
                {"ffn", {0, 128}},
                {"params", {{"role", "connect"}}}}}};
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  const Json gtp = jget(config_of(gen), "tensor_parallel", Json());
  CHECK(jget<std::string>(gtp, "transport", "") == "valtz-tp");
  CHECK(jget(gtp, "heads", Json()) == Json({0, 12}));
  CHECK(src_of(gen, 1) == "diffusion-conditioner");
  CHECK(jget(config_of(find_stage(g->spec, "magi2-model-config")),
             "refine_width", 0) == 1920);
  CHECK(find_stage(g->spec, "vae-decode") != nullptr);
  j.params["denoise_only"] = true;
  j.params["tensor_parallel"]["rank"] = 1;
  auto d = vp::build_video(j, std::nullopt);
  REQUIRE_OK(d);
  CHECK(find_stage(d->spec, "denoised") != nullptr);
  CHECK(find_stage(d->spec, "diffusion-conditioner") != nullptr);
  for (const char* gone : {"vae-decode", "save-video", "audio-vae-decode"}) {
    CHECK(find_stage(d->spec, gone) == nullptr);
  }
}

// A MiniMax H3 PICTURE split (DESIGN §11c): MiniMax-H3-Image's one
// latent frame is the same forward, so a rank names the transport on
// its generate-video as a clip's does; this Mac's rank decodes and
// writes the picture, the member's writes its latent alone -- nothing
// decoded, no PNG. P-H3-Image on FL2VA's DiT alike. The catalog gives
// both the split's widths.
TEST(graph_builder, a_split_h3_picture_is_decoded_on_one_rank)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"minimax-h3-image", "p-h3-image"}) {
    const auto* e = cat->find(id);
    REQUIRE(e);
    const Json w = jget(jget(e->engine, "vpipe", Json::object()),
                        "tensor_parallel", Json());
    CHECK(jget(w, "heads", 0) == 56 && jget(w, "ffn", 0) == 14336);
  }
  auto j = job_for("minimax-h3-image", kOpGenerateImage);
  j.model.encoder = "/models/MiniMaxAI/MiniMax-H3/FL2VA";
  j.params["width"] = 1024;
  j.params["height"] = 1024;
  j.params["tensor_parallel"] = {
      {"rank", 0}, {"ranks", 2}, {"heads", {0, 28}},
      {"ffn", {0, 7168}},
      {"params", {{"role", "connect"}, {"links", Json::array()}}}};
  auto here = vp::build_text_to_image(j);
  REQUIRE_OK(here);
  const Json* gen = find_stage(here->spec, "generate-video");
  REQUIRE(gen);
  const Json tp = jget(config_of(gen), "tensor_parallel", Json());
  CHECK(jget<std::string>(tp, "transport", "") == "valtz-tp");
  CHECK(jget(tp, "heads", Json()) == Json({0, 28}));
  CHECK(find_stage(here->spec, "vae-decode") != nullptr);
  CHECK(find_stage(here->spec, "save-image") != nullptr);
  CHECK(here->denoised.empty());
  j.params["tensor_parallel"]["rank"] = 1;
  j.params["tensor_parallel"]["heads"] = {28, 56};
  j.params["denoise_only"] = true;
  auto there = vp::build_text_to_image(j);
  REQUIRE_OK(there);
  const Json* saved = find_stage(there->spec, "denoised");
  REQUIRE(saved);
  CHECK(jget<std::string>(*saved, "type", "") == "save-tensor");
  CHECK(src_of(saved, 0) == "generate-video");
  CHECK(!there->denoised.empty());
  for (const char* gone : {"vae-decode", "save-image"}) {
    CHECK(find_stage(there->spec, gone) == nullptr);
  }
}

// A FLUX.3 picture split (DESIGN §11c; vpipe's tensor-parallel-flux3/1):
// its rank's share on generate-image through the plugin's transport,
// this Mac's rank decoding and writing the picture, the member's writing
// its latent alone. The catalog gives FLUX.3's widths, the feature it
// needs, no adapters on a rank and the size it is split up to.
TEST(graph_builder, a_split_flux3_picture_is_decoded_on_one_rank)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto* e = cat->find("flux3-klein");
  REQUIRE(e);
  const Json w = jget(jget(e->engine, "vpipe", Json::object()),
                      "tensor_parallel", Json());
  CHECK(jget(w, "heads", 0) == 24 && jget(w, "ffn", 0) == 9216);
  CHECK(jget<std::string>(w, "needs", "") == "flux3");
  CHECK(!jget(w, "adapters", true));
  CHECK(!w.contains("max_pixels") && !w.contains("above_pixels"));
  auto j = job_for("flux3-klein", kOpGenerateImage);
  j.params["width"] = 1024;
  j.params["height"] = 1024;
  j.params["tensor_parallel"] = {
      {"rank", 0}, {"ranks", 2}, {"heads", {0, 8}}, {"ffn", {0, 3072}},
      {"params", {{"role", "connect"}, {"links", Json::array()}}}};
  auto here = vp::build_text_to_image(j);
  REQUIRE_OK(here);
  const Json* gen = find_stage(here->spec, "generate-image");
  REQUIRE(gen);
  const Json tp = jget(config_of(gen), "tensor_parallel", Json());
  CHECK(jget<std::string>(tp, "transport", "") == "valtz-tp");
  CHECK(jget(tp, "heads", Json()) == Json({0, 8}));
  CHECK(find_stage(here->spec, "vae-decode") != nullptr);
  CHECK(find_stage(here->spec, "save-image") != nullptr);
  CHECK(here->denoised.empty());
  j.params["tensor_parallel"]["rank"] = 1;
  j.params["tensor_parallel"]["heads"] = {8, 24};
  j.params["denoise_only"] = true;
  auto there = vp::build_text_to_image(j);
  REQUIRE_OK(there);
  const Json* saved = find_stage(there->spec, "denoised");
  REQUIRE(saved);
  CHECK(src_of(saved, 0) == "generate-image");
  CHECK(!there->denoised.empty());
  for (const char* gone : {"vae-decode", "save-image"}) {
    CHECK(find_stage(there->spec, gone) == nullptr);
  }
  // Unsplit: nothing of it.
  j.params.erase("tensor_parallel");
  j.params.erase("denoise_only");
  auto plain = vp::build_text_to_image(j);
  REQUIRE_OK(plain);
  CHECK(!config_of(find_stage(plain->spec, "generate-image"))
             .contains("tensor_parallel"));
}

// Krea 2, MOSS-Image, Z-Image and Fibo 2.0 split as FLUX.3 and Qwen-Image
// 2.1 do (DESIGN §11c, §15 0zzzv): each by its vpipe feature, no adapter
// on a rank, at any size (the person's pair decides: a pair of equal Macs
// gains at 1024², one Mac twice the other's maybe not). Krea 2's
// shares are whole groups of four heads (GQA), and a feed-forward whose
// rows are not a whole number a head is cut in whole grains.
TEST(graph_builder, the_picture_families_split_at_any_size)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  struct Want { const char* id; const char* needs; int heads, ffn, grain; };
  for (const Want& m : {Want{"krea2-turbo", "krea2", 48, 16384, 256},
                        Want{"moss-image-sft", "moss-image", 24, 8192, 256},
                        Want{"moss-image-base", "moss-image", 24, 8192, 256},
                        Want{"z-image-turbo", "z-image", 30, 10240, 256},
                        Want{"fibo2-edit-turbo", "fibo2", 28, 9536, 64}}) {
    const auto* e = cat->find(m.id);
    REQUIRE(e);
    const Json w = jget(jget(e->engine, "vpipe", Json::object()),
                        "tensor_parallel", Json());
    CHECK(jget(w, "heads", 0) == m.heads && jget(w, "ffn", 0) == m.ffn);
    CHECK(jget<std::string>(w, "needs", "") == m.needs);
    CHECK(!jget(w, "adapters", true));
    CHECK(jget(w, "ffn_grain", 1) == m.grain);
    CHECK(!w.contains("max_pixels") && !w.contains("above_pixels"));
    CHECK(m.ffn % m.grain == 0);
  }
  const auto* k = cat->find("krea2-turbo");
  CHECK(jget(jget(jget(k->engine, "vpipe", Json::object()),
                  "tensor_parallel", Json()),
             "head_group", 0) == 4);
  // No picture family's split row bounds its size.
  for (const auto& e : cat->models()) {
    const Json w = jget(jget(e.engine, "vpipe", Json::object()),
                        "tensor_parallel", Json());
    CHECK(!w.contains("max_pixels") && !w.contains("above_pixels"));
  }
}

// A Qwen-Image 2.1 picture split (DESIGN §11c; vpipe's
// tensor-parallel-qwen-image-21/1), the base model and the Turbo alike:
// the catalog's widths, the feature it needs, no adapters on a rank; its
// share on generate-image, the member's rank writing its latent alone.
TEST(graph_builder, a_split_qwen_image_picture_is_decoded_on_one_rank)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"qwen-image-2.1", "qwen-image-2.1-turbo"}) {
    const auto* e = cat->find(id);
    REQUIRE(e);
    const Json w = jget(jget(e->engine, "vpipe", Json::object()),
                        "tensor_parallel", Json());
    CHECK(jget(w, "heads", 0) == 32 && jget(w, "ffn", 0) == 12288);
    CHECK(jget<std::string>(w, "needs", "") == "qwen-image-21");
    CHECK(!jget(w, "adapters", true));
    CHECK(!w.contains("max_pixels") && !w.contains("above_pixels"));
    auto j = job_for(id, kOpGenerateImage);
    j.params["width"] = 1024;
    j.params["height"] = 1024;
    j.params["tensor_parallel"] = {
        {"rank", 1}, {"ranks", 2}, {"heads", {12, 32}},
        {"ffn", {4608, 12288}},
        {"params", {{"role", "listen"}, {"links", Json::array()}}}};
    j.params["denoise_only"] = true;
    auto g = vp::build_text_to_image(j);
    REQUIRE_OK(g);
    const Json* gen = find_stage(g->spec, "generate-image");
    REQUIRE(gen);
    const Json tp = jget(config_of(gen), "tensor_parallel", Json());
    CHECK(jget<std::string>(tp, "transport", "") == "valtz-tp");
    CHECK(jget(tp, "heads", Json()) == Json({12, 32}));
    CHECK(find_stage(g->spec, "denoised") != nullptr);
    CHECK(find_stage(g->spec, "vae-decode") == nullptr);
  }
}

// A clip past 768P split (DESIGN §11c, §4q): the draft and its refine
// each a rank -- both generate-videos carry the share, the draft's let go
// once made, as H3's always is (the catalog's `unload_when_idle`: the
// refine's share is another, cut under its own adapter); this Mac's rank
// decodes the refine as ever, the member's writes the refine's latent
// and decodes nothing.
TEST(graph_builder, a_split_2k_clip_drafts_and_refines_on_both_ranks)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a lighthouse at dusk"}, {"width", 2560},
              {"height", 1440}, {"frames", 39}, {"steps", 4},
              {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate", "open-h3-regenerate-2k"},
              {"regenerate_tuning",
               {{"i8_gemm", true}, {"i8_gemm_tier", "token"}}},
              {"regenerate_spec", {{"steps", 3}}},
              {"tensor_parallel",
               {{"rank", 0}, {"ranks", 2}, {"heads", {0, 16}},
                {"ffn", {0, 4096}},
                {"params", {{"role", "connect"},
                            {"links", {"169.254.1.2:47300"}}}}}}};
  j.model.regenerate_lora = "/m/regen/lora/open_h3_regenerate_2k_lora.st";
  j.model.latent_upscaler = "/m/regen/latent_upsampler/up.safetensors";
  auto g = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(g);
  const Json* draft = find_stage(g->spec, "generate-video");
  const Json* refine = find_stage(g->spec, "regenerate");
  REQUIRE(draft);
  REQUIRE(refine);
  for (const Json* gen : {draft, refine}) {
    const Json tp = jget(config_of(gen), "tensor_parallel", Json());
    CHECK(jget<std::string>(tp, "transport", "") == "valtz-tp");
    CHECK(jget(tp, "heads", Json()) == Json({0, 16}));
  }
  CHECK(jget<std::string>(config_of(draft), "unload_when_idle", "") ==
        "always");
  CHECK(find_stage(g->spec, "regenerate-decode") != nullptr);
  // The member's rank: through the refine, its latent written.
  j.params["denoise_only"] = true;
  j.params["tensor_parallel"]["rank"] = 1;
  auto d = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(d);
  const Json* saved = find_stage(d->spec, "denoised");
  REQUIRE(saved);
  CHECK(src_of(saved, 0) == "regenerate");
  CHECK(find_stage(d->spec, "latent-upscale") != nullptr);
  CHECK(jget(jget(config_of(find_stage(d->spec, "regenerate")),
                  "tensor_parallel", Json()),
             "rank", -1) == 1);
  for (const char* gone : {"vae-decode", "regenerate-decode", "save-video",
                           "audio-vae-decode", "save-audio",
                           "draft-decode"}) {
    CHECK(find_stage(d->spec, gone) == nullptr);
  }
  // A 2K draft is not kept warm (its refine needs the room); a plain
  // clip's DiT is, by the Mac's rule (param keep_models).
  j.params["keep_models"] = 600.0;
  auto kd = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(kd);
  CHECK(!config_of(find_stage(kd->spec, "generate-video"))
             .contains("keep_loaded"));
  {
    JobSpec p = job_for("minimax-h3-fl2va", kOpGenerateVideo);
    p.params = {{"prompt", "a fox"}, {"width", 832}, {"height", 480},
                {"frames", 39}, {"steps", 4}, {"keep_models", 600.0}};
    auto pg = vp::build_video(p, std::nullopt, {});
    REQUIRE_OK(pg);
    CHECK(jget(config_of(find_stage(pg->spec, "generate-video")),
               "keep_loaded", 0.0) == 600.0);
    CHECK(jget(config_of(find_stage(pg->spec, "vae-decode")),
               "keep_loaded", 0.0) == 600.0);
  }
  // The refine's decoder is kept, as any decoder is.
  j.params.erase("denoise_only");
  auto kr = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(kr);
  CHECK(jget(config_of(find_stage(kr->spec, "regenerate-decode")),
             "keep_loaded", 0.0) == 600.0);
  // Unsplit, neither carries one.
  j.params.erase("keep_models");
  j.params.erase("tensor_parallel");
  j.params.erase("denoise_only");
  auto u = vp::build_video(j, std::nullopt, {});
  REQUIRE_OK(u);
  CHECK(!config_of(find_stage(u->spec, "generate-video"))
             .contains("tensor_parallel"));
  CHECK(!config_of(find_stage(u->spec, "regenerate"))
             .contains("tensor_parallel"));
}

TEST(graph_builder, minimax_h3_clip_ends_on_a_picture)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "she opens the umbrella"}, {"width", 832},
              {"height", 480}, {"frames", 124}, {"steps", 8},
              {"base_adjust", {{"exposure", 0.5}}}};
  vp::RefImage first{"/tmp/closed.png", {1536, 1024}, false, true};
  vp::RefImage last{"/tmp/open.png", {1024, 1536}, false, true};
  auto g = vp::build_video(j, first, {}, last);
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 2);
  CHECK(g->references[1].stage == "last");
  CHECK(g->references[1].size.width == 1024 &&
        g->references[1].size.height == 1536);
  CHECK(g->references[1].fitted.width == 832 &&
        g->references[1].fitted.height == 480);
  CHECK(g->references[0].adjust.exposure == 0.5);
  CHECK(g->references[1].adjust.exposure == 0.0);
  const Json* fit = find_stage(g->spec, "last-fit");
  REQUIRE(fit);
  CHECK(src_of(fit, 0) == "last");
  CHECK(jget<std::string>(config_of(fit), "fit", "") == "crop");
  const Json* enc = find_stage(g->spec, "last-latent");
  REQUIRE(enc);
  CHECK(src_of(enc, 0) == "last-fit" && src_of(enc, 1) == "model-select");
  const Json* gen = find_stage(g->spec, "generate-video");
  CHECK(src_of(gen, 5) == "first-latent");
  CHECK(src_of(gen, 6) == "last-latent");

  // FL2VA's base graph shows the prompt encoder neither.
  const Json* cond = find_stage(g->spec, "diffusion-conditioner");
  REQUIRE(cond);
  CHECK((*cond)["iports"].size() == 3);
  // The last alone: port 6, and port 3 of the conditioner; nothing
  // opens it.
  auto l2 = vp::build_video(j, std::nullopt, {}, last);
  REQUIRE_OK(l2);
  REQUIRE(l2->references.size() == 1);
  CHECK(l2->references[0].stage == "last");
  CHECK(l2->references[0].adjust.exposure == 0.0);
  const Json* lgen = find_stage(l2->spec, "generate-video");
  CHECK(src_of(lgen, 5).empty());
  CHECK(src_of(lgen, 6) == "last-latent");
  CHECK(!find_stage(l2->spec, "first"));
  const Json* lcond = find_stage(l2->spec, "diffusion-conditioner");
  REQUIRE(lcond);
  REQUIRE((*lcond)["iports"].size() == 4);
  CHECK(src_of(lcond, 3) == "last-fit");
  // With Pika H3 Flex, both shown on 3 and 4; the last alone on 3.
  JobSpec pk = j;
  pk.params["tuning"] = {{"pika_flex", true}};
  auto pg = vp::build_video(pk, first, {}, last);
  REQUIRE_OK(pg);
  const Json* pcond = find_stage(pg->spec, "diffusion-conditioner");
  REQUIRE((*pcond)["iports"].size() == 5);
  CHECK(src_of(pcond, 3) == "first-fit" && src_of(pcond, 4) == "last-fit");
  auto pl = vp::build_video(pk, std::nullopt, {}, last);
  REQUIRE_OK(pl);
  const Json* plc = find_stage(pl->spec, "diffusion-conditioner");
  REQUIRE((*plc)["iports"].size() == 4);
  CHECK(src_of(plc, 3) == "last-fit");
  JobSpec k = j;
  k.model.engine["vpipe"]["last_frame"] = false;
  CHECK(!vp::build_video(k, first, {}, last).ok());
  CHECK(!vp::build_video(k, std::nullopt, {}, last).ok());
  // One picture: nothing on port 6.
  auto one = vp::build_video(j, first);
  REQUIRE_OK(one);
  CHECK(src_of(find_stage(one->spec, "generate-video"), 6).empty());
}

// MAGI-2-preview as vpipe's magi2 graphs lay it: its conditioner's
// negative on generate-video's port 1, the steps and flow shift on
// magi2-model-config (over generate-video's), 12.5 fps; a picture shown
// to the conditioner (port 3) and VAE-encoded onto port 5; past 544 on
// the short side, the preview made at 512 and refined to the size asked
// (floored to 16) at 25 fps.
TEST(graph_builder, magi2_makes_a_clip_and_refines_it_past_540p)
{
  JobSpec j = job_for("magi2-preview", kOpGenerateVideo);
  j.params = {{"prompt", "a fox trots through snow"}, {"width", 896},
              {"height", 512}, {"frames", 125}, {"fps", 12.5},
              {"steps", 100}, {"seed", 7},
              {"tuning", {{"shift", 6.0}}}};
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 1) == "diffusion-conditioner");
  CHECK((*gen)["iports"][1]["oport"] == 1);
  CHECK(src_of(gen, 9) == "magi2-model-config");
  CHECK(jget(config_of(gen), "fps", 0.0) == 12.5);
  const Json* mc = find_stage(g->spec, "magi2-model-config");
  REQUIRE(mc);
  CHECK(jget(config_of(mc), "steps", 0) == 100);
  CHECK(jget(config_of(mc), "shift", 0.0) == 6.0);
  CHECK(jget(config_of(mc), "video_guidance", 0.0) == 5.0);
  CHECK(!config_of(mc).contains("refine_width"));
  const Json* save = find_stage(g->spec, "save-video");
  REQUIRE(save);
  CHECK(jget(config_of(save), "fps", 0.0) == 12.5);
  CHECK(find_stage(g->spec, "audio-vae-decode"));
  CHECK(!find_stage(g->spec, "preview-sink"));
  // Nothing of it kept: the negative is made with the conditioning.
  CHECK(g->encodings.empty());

  // Its live preview (taew2_2, Wan 2.2's latent): on its config stage,
  // the clip each step; Live Preview off, none.
  JobSpec pj = j;
  pj.model.preview = "/m/madebyollin/taehv/taew2_2.safetensors";
  auto pg = vp::build_video(pj, std::nullopt);
  REQUIRE_OK(pg);
  const Json pc = config_of(find_stage(pg->spec, "magi2-model-config"));
  CHECK(jget<std::string>(pc, "preview_vae", "") ==
        pj.model.preview.string());
  CHECK(jget(pc, "preview_every", 0) == 1);
  CHECK(pg->preview_sink == "preview-sink");
  pj.params["preview"] = false;
  auto np = vp::build_video(pj, std::nullopt);
  REQUIRE_OK(np);
  CHECK(!config_of(find_stage(np->spec, "magi2-model-config"))
             .contains("preview_vae"));
  CHECK(np->preview_sink.empty());

  // A picture: shown to the conditioner, its latent the first frame.
  vp::RefImage first{"/tmp/still.png", {1536, 1024}, false, true};
  auto i2v = vp::build_video(j, first);
  REQUIRE_OK(i2v);
  const Json* cond = find_stage(i2v->spec, "diffusion-conditioner");
  REQUIRE(cond);
  CHECK(src_of(cond, 3) == "first-fit");
  CHECK(src_of(find_stage(i2v->spec, "generate-video"), 5) ==
        "first-latent");

  // 1920 x 1088 asked: a 512 preview of its shape, refined to it.
  JobSpec hd = j;
  hd.params["width"] = 1920;
  hd.params["height"] = 1088;
  auto r = vp::build_video(hd, std::nullopt);
  REQUIRE_OK(r);
  const Json* rgen = find_stage(r->spec, "generate-video");
  CHECK(jget(config_of(rgen), "height", 0) == 512);
  CHECK(jget(config_of(rgen), "width", 0) == 928);
  const Json* rmc = find_stage(r->spec, "magi2-model-config");
  CHECK(jget(config_of(rmc), "refine_width", 0) == 1920);
  CHECK(jget(config_of(rmc), "refine_height", 0) == 1088);
  CHECK(jget(config_of(find_stage(r->spec, "save-video")), "fps", 0.0) ==
        25.0);
  CHECK(r->width == 1920 && r->height == 1088);
  // Its steps and the refine's, for the progress to count apart: the
  // option's default 5, or Custom's.
  CHECK(r->preview_steps == 100 && r->refine_steps == 5);
  CHECK(g->refine_steps == 0);
  hd.params["tuning"]["refine_steps"] = 8;
  auto r8 = vp::build_video(hd, std::nullopt);
  REQUIRE_OK(r8);
  CHECK(r8->refine_steps == 8);

  // Sol on the preview: on generate-video, a threshold a step as vpipe's
  // sol_tau_steps beside its first entry.
  JobSpec sj = j;
  sj.params["tuning"] = {{"sol_attn", true}, {"sol_tau", "0,0.25,0.5"}};
  auto sg = vp::build_video(sj, std::nullopt);
  REQUIRE_OK(sg);
  const Json sc = config_of(find_stage(sg->spec, "generate-video"));
  CHECK(jget(sc, "sol_attn", false));
  CHECK(jget(sc, "sol_tau", -1.0) == 0.0);
  CHECK(jget<std::string>(sc, "sol_tau_steps", "") == "0,0.25,0.5");
}

// Past 768P a clip is DRAFTED at 768 on its short side and REGENERATED
// at the size asked (Open-H3-Regenerate-2K, DESIGN §4q): the draft's
// latent itself -- never decoded -- enlarged by the latent upscaler and
// refined in three steps under the merged LoRA; the draft's soundtrack.
TEST(graph_builder, spark_attn_reaches_every_h3_denoise)
{
  // A clip in one pass: the switch, its share where not the release's,
  // its mode where not "full" -- never Sol's keys beside it.
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a fox in snow"}, {"width", 832},
              {"height", 480}, {"frames", 39}, {"steps", 8}, {"seed", 7},
              {"tuning", {{"spark_attn", true}, {"spark_topk", 0.2},
                          {"spark_mode", "full"}, {"sage_attn", true},
                          {"sol_tau", 1.0}}}};
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  Json gc = config_of(find_stage(g->spec, "generate-video"));
  CHECK(jget(gc, "spark_attn", false) && jget(gc, "sage_attn", false));
  CHECK(jget(gc, "spark_topk", 0.0) == 0.2);
  CHECK(!gc.contains("spark_mode") && !gc.contains("sol_attn") &&
        !gc.contains("sol_threshold"));
  // Off: none of its keys (a job's graph as it always was).
  j.params["tuning"] = {{"spark_attn", false}, {"spark_topk", 0.2},
                        {"spark_mode", "topk_only"}};
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  gc = config_of(find_stage(g->spec, "generate-video"));
  for (const char* k : {"spark_attn", "spark_topk", "spark_mode"}) {
    CHECK(!gc.contains(k));
  }
  // Both asked (a settled tuning never has both): Sol's, as vpipe would
  // refuse the two.
  j.params["tuning"] = {{"spark_attn", true}, {"sol_attn", true}};
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  gc = config_of(find_stage(g->spec, "generate-video"));
  CHECK(jget(gc, "sol_attn", false) && !gc.contains("spark_attn"));
  // TWO PASSES: the second pass's denoise as the first's.
  j.params["width"] = 1376;
  j.params["height"] = 768;
  j.model.latent_upscaler = "/m/up/latent.safetensors";
  j.params["tuning"] = {{"two_pass", true}, {"two_pass_scale", 0.8},
                        {"two_pass_upscaler", "latent"},
                        {"spark_attn", true},
                        {"spark_mode", "reblock_only"}};
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  for (const char* id : {"generate-video", "refine"}) {
    const Json* st = find_stage(g->spec, id);
    REQUIRE(st);
    CHECK(jget(config_of(st), "spark_attn", false));
    CHECK(jget<std::string>(config_of(st), "spark_mode", "") ==
          "reblock_only");
  }
  CHECK(!config_of(find_stage(g->spec, "latent-upscale"))
             .contains("spark_attn"));
  // PAST 768P: the 2K refine its own (its tuning), the draft the clip's.
  JobSpec r = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  r.params = {{"prompt", "a lighthouse at dusk"}, {"width", 2560},
              {"height", 1440}, {"frames", 39}, {"steps", 8},
              {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate", "open-h3-regenerate-2k"},
              {"tuning", {{"sol_attn", true}}},
              {"regenerate_tuning",
               {{"spark_attn", true}, {"spark_topk", 0.15}}},
              {"regenerate_spec", {{"steps", 3}}}};
  r.model.regenerate_lora = "/m/regen/lora/open_h3_regenerate_2k_lora.st";
  r.model.latent_upscaler = "/m/regen/latent_upsampler/up.safetensors";
  g = vp::build_video(r, std::nullopt);
  REQUIRE_OK(g);
  const Json dc = config_of(find_stage(g->spec, "generate-video"));
  const Json rc = config_of(find_stage(g->spec, "regenerate"));
  CHECK(jget(dc, "sol_attn", false) && !dc.contains("spark_attn"));
  CHECK(jget(rc, "spark_attn", false) && !rc.contains("sol_attn"));
  CHECK(jget(rc, "spark_topk", 0.0) == 0.15);
  // MiniMax-H3-Image's one frame alike.
  JobSpec p = job_for("minimax-h3-image", kOpGenerateImage);
  p.model.encoder = "/models/MiniMaxAI/MiniMax-H3/FL2VA";
  p.params["width"] = 4096;
  p.params["height"] = 4096;
  p.params["tuning"] = {{"spark_attn", true}};
  auto pg = vp::build_text_to_image(p);
  REQUIRE_OK(pg);
  const Json* pgen = find_stage(pg->spec, "generate-video");
  REQUIRE(pgen);
  CHECK(jget(config_of(pgen), "spark_attn", false));
}

TEST(graph_builder, a_clip_past_768p_is_drafted_and_regenerated)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a lighthouse at dusk"}, {"width", 2560},
              {"height", 1440}, {"frames", 39}, {"steps", 8},
              {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate", "open-h3-regenerate-2k"},
              {"regenerate_tuning",
               {{"i8_gemm", true}, {"i8_gemm_tier", "token"}}},
              {"regenerate_spec", {{"steps", 3}}}};
  j.model.regenerate_lora = "/m/regen/lora/open_h3_regenerate_2k_lora.st";
  j.model.latent_upscaler = "/m/regen/latent_upsampler/up.safetensors";
  vp::RefImage first{"/tmp/first.png", {1920, 1080}, false, true};
  auto g = vp::build_video(j, first);
  REQUIRE_OK(g);
  CHECK(g->width == 2560 && g->height == 1440);
  // The draft, and the picture it opens on, at 768P.
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "width", 0) == 1376);
  CHECK(jget(config_of(gen), "height", 0) == 768);
  REQUIRE(g->references.size() == 1);
  CHECK(g->references[0].fitted.width == 1376 &&
        g->references[0].fitted.height == 768);
  // Its latent straight into the upscaler, at the size asked.
  const Json* up = find_stage(g->spec, "latent-upscale");
  REQUIRE(up);
  CHECK(src_of(up, 0) == "generate-video" && oport_of(up, 0) == 0);
  CHECK(jget<std::string>(config_of(up), "hf_dir", "") ==
        j.model.latent_upscaler.string());
  CHECK(jget(config_of(up), "width", 0) == 2560);
  CHECK(jget(config_of(up), "height", 0) == 1440);
  CHECK(jget(config_of(up), "frames", 0) == 39);
  CHECK(jget<std::string>(config_of(up), "i8_gemm_tier", "") == "token");
  // The refine: the same words and model, the merged LoRA alone on its
  // config, the enlarged latent on init_latent, three steps.
  const Json* cfg = find_stage(g->spec, "regenerate-config");
  REQUIRE(cfg);
  CHECK(jget<std::string>(config_of(cfg), "lora", "") ==
        j.model.regenerate_lora.string());
  CHECK(jget(config_of(cfg), "lora_scale", 0.0) == 1.0);
  CHECK(!config_of(cfg).contains("preview_vae"));
  // No start asked (a clip made before Keep the Draft): NVIDIA's grid,
  // vpipe's default.
  CHECK(!config_of(cfg).contains("refine_start_sigma"));
  const Json* ref = find_stage(g->spec, "regenerate");
  REQUIRE(ref);
  CHECK(jget<std::string>(*ref, "type", "") == "generate-video");
  REQUIRE((*ref)["iports"].size() == 12);
  CHECK(src_of(ref, 0) == src_of(gen, 0));
  CHECK(src_of(ref, 2) == "model-select");
  CHECK(src_of(ref, 9) == "regenerate-config");
  CHECK(src_of(ref, 11) == "latent-upscale");
  CHECK(src_of(ref, 5).empty() && src_of(ref, 6).empty());
  CHECK(jget(config_of(ref), "width", 0) == 2560);
  CHECK(jget(config_of(ref), "steps", 0) == 3);
  CHECK(jget(config_of(ref), "seed", 0) == 7);
  CHECK(jget<std::string>(config_of(ref), "i8_gemm_tier", "") == "token");
  // Decoded from the refine, the released decoder; the draft never.
  CHECK(!find_stage(g->spec, "vae-decode"));
  const Json* dec = find_stage(g->spec, "regenerate-decode");
  REQUIRE(dec);
  CHECK(src_of(dec, 0) == "regenerate");
  CHECK(!config_of(dec).contains("fast_decoder"));
  CHECK(src_of(find_stage(g->spec, "save-video"), 0) ==
        "regenerate-decode");
  CHECK(src_of(find_stage(g->spec, "audio-vae-decode"), 0) ==
        "generate-video");
  CHECK(oport_of(find_stage(g->spec, "audio-vae-decode"), 0) == 1);
  // The draft decoded beside the refine for the stage alone -- 8-bit,
  // its decoder let go once done -- stacked into one clip for its sink;
  // small enough to hold (39 frames at 1376 x 768: as it is).
  const Json* ddec = find_stage(g->spec, "draft-decode");
  REQUIRE(ddec);
  CHECK(jget<std::string>(*ddec, "type", "") == "vae-decode");
  CHECK(src_of(ddec, 0) == "generate-video" && oport_of(ddec, 0) == 0);
  CHECK(src_of(ddec, 1) == "model-select");
  CHECK(!config_of(ddec).contains("dtype"));
  CHECK(jget<std::string>(config_of(ddec), "unload_when_idle", "") ==
        "destroy");
  CHECK(!find_stage(g->spec, "draft-fit"));
  const Json* stack = find_stage(g->spec, "draft-stack");
  REQUIRE(stack);
  CHECK(src_of(stack, 0) == "draft-decode");
  CHECK(jget<std::string>(config_of(stack), "mode", "") == "video");
  CHECK(jget(config_of(stack), "group_size", -1) == 0);
  CHECK(g->draft_sink == "draft-sink");
  CHECK(src_of(find_stage(g->spec, "draft-sink"), 0) == "draft-stack");
  // A long clip's draft made smaller: 124 frames at 1376 x 768 are 393
  // MB of frames, 256 at most.
  JobSpec longer = j;
  longer.params["frames"] = 124;
  auto lg = vp::build_video(longer, first);
  REQUIRE_OK(lg);
  const Json* fit = find_stage(lg->spec, "draft-fit");
  REQUIRE(fit);
  CHECK(src_of(fit, 0) == "draft-decode");
  CHECK(src_of(find_stage(lg->spec, "draft-stack"), 0) == "draft-fit");
  const int fw = jget(config_of(fit), "width", 0);
  const int fh = jget(config_of(fit), "height", 0);
  CHECK(fw == 1136 && fh == 634);
  CHECK(3.0 * fw * fh * 124 <= 256.0 * 1024 * 1024);
  // No previews, no draft decoded.
  JobSpec quiet = j;
  quiet.params["preview"] = false;
  auto q = vp::build_video(quiet, first);
  REQUIRE_OK(q);
  CHECK(q->draft_sink.empty() && !find_stage(q->spec, "draft-decode"));
  // The fast decoder, with the refine's tier -- the draft's too, at its
  // own accuracy.
  JobSpec fast = j;
  fast.model.fast_decoder = "/m/regen/vae_fast/fast.safetensors";
  auto f = vp::build_video(fast, first);
  REQUIRE_OK(f);
  const Json* fdec = find_stage(f->spec, "regenerate-decode");
  CHECK(jget<std::string>(config_of(fdec), "fast_decoder", "") ==
        fast.model.fast_decoder.string());
  CHECK(jget<std::string>(config_of(fdec), "i8_gemm_tier", "") == "token");
  const Json dfast = config_of(find_stage(f->spec, "draft-decode"));
  CHECK(jget<std::string>(dfast, "fast_decoder", "") ==
        fast.model.fast_decoder.string());
  CHECK(!dfast.contains("i8_gemm_tier"));
  // Keep the Draft: the refine starts at the refiner's keep_draft_sigma;
  // NVIDIA's Recipe at the release's grid.
  JobSpec keep = j;
  keep.params["regenerate_tuning"]["refine_start"] = "draft";
  keep.params["regenerate_spec"]["keep_draft_sigma"] = 0.75;
  auto kg = vp::build_video(keep, first);
  REQUIRE_OK(kg);
  CHECK(jget(config_of(find_stage(kg->spec, "regenerate-config")),
             "refine_start_sigma", 0.0) == 0.75);
  keep.params["regenerate_spec"].erase("keep_draft_sigma");
  auto kd = vp::build_video(keep, first);
  REQUIRE_OK(kd);
  CHECK(jget(config_of(find_stage(kd->spec, "regenerate-config")),
             "refine_start_sigma", 0.0) == 0.7);
  CHECK(jget(config_of(find_stage(kd->spec, "regenerate")), "steps", 0) ==
        3);
  keep.params["regenerate_tuning"]["refine_start"] = "release";
  auto kr = vp::build_video(keep, first);
  REQUIRE_OK(kr);
  CHECK(!config_of(find_stage(kr->spec, "regenerate-config"))
             .contains("refine_start_sigma"));
  CHECK(jget(config_of(find_stage(kr->spec, "regenerate")), "steps", 0) ==
        3);
  // A VAE of Custom's: one source, read by both decoders.
  JobSpec own = j;
  own.model.vae = "/m/my-vae";
  auto o = vp::build_video(own, first);
  REQUIRE_OK(o);
  int selects = 0;
  for (const Json& st : o->spec["stages"]) {
    selects += jget<std::string>(st, "id", "") == "vae-select";
  }
  CHECK(selects == 1);
  CHECK(src_of(find_stage(o->spec, "draft-decode"), 1) == "vae-select");
  CHECK(src_of(find_stage(o->spec, "regenerate-decode"), 1) ==
        "vae-select");
  CHECK(jget<std::string>(config_of(find_stage(o->spec, "vae-select")),
                          "hf_dir", "") == "/m/my-vae");
  // The Fast Decoder off: the refine's decode is that VAE's alone; on,
  // the fast decoder decodes in its place (vpipe's vae-decode).
  CHECK(!config_of(find_stage(o->spec, "regenerate-decode"))
             .contains("fast_decoder"));
  JobSpec own_fast = own;
  own_fast.model.fast_decoder = "/m/vae_fast/fast.safetensors";
  auto of = vp::build_video(own_fast, first);
  REQUIRE_OK(of);
  CHECK(jget<std::string>(config_of(find_stage(of->spec,
                                               "regenerate-decode")),
                          "fast_decoder", "") ==
        "/m/vae_fast/fast.safetensors");
  // Sol, Sage and its int8 P·V on the refine alone (vpipe's banded
  // forward takes them): the draft runs its own Favor. Sol's exact
  // flavour and a threshold a step (Med's refine): vpipe's sol_threshold
  // and sol_tau_steps, its first entry the sol_tau.
  JobSpec attn = j;
  attn.params["regenerate_tuning"] = {{"sol_attn", true},
                                      {"sol_threshold", "exact"},
                                      {"sol_tau", "1,1,1.25"},
                                      {"sage_attn", true},
                                      {"sage_pv8", true}};
  auto a = vp::build_video(attn, first);
  REQUIRE_OK(a);
  const Json rc = config_of(find_stage(a->spec, "regenerate"));
  CHECK(jget(rc, "sol_attn", false) && jget(rc, "sage_attn", false));
  CHECK(jget(rc, "sage_pv8", false));
  CHECK(jget(rc, "sol_tau", 0.0) == 1.0);
  CHECK(jget<std::string>(rc, "sol_tau_steps", "") == "1,1,1.25");
  CHECK(jget<std::string>(rc, "sol_threshold", "") == "exact");
  const Json dc = config_of(find_stage(a->spec, "generate-video"));
  CHECK(!dc.contains("sage_pv8"));
  CHECK(!dc.contains("sol_threshold") && !dc.contains("sol_tau_steps"));
  // One threshold, diag: the keys vpipe had before them, alone.
  attn.params["regenerate_tuning"] = {{"sol_attn", true},
                                      {"sol_threshold", "diag"},
                                      {"sol_tau", 1.75}};
  auto d = vp::build_video(attn, first);
  REQUIRE_OK(d);
  const Json rd = config_of(find_stage(d->spec, "regenerate"));
  CHECK(jget(rd, "sol_tau", 0.0) == 1.75);
  CHECK(!rd.contains("sol_tau_steps") && !rd.contains("sol_threshold"));
  // Exact with Sol off: nothing of it.
  attn.params["regenerate_tuning"] = {{"sol_attn", false},
                                      {"sol_threshold", "exact"}};
  auto off = vp::build_video(attn, first);
  REQUIRE_OK(off);
  CHECK(!config_of(find_stage(off->spec, "regenerate"))
             .contains("sol_threshold"));
  // VDN in Sol's place: the branch on the refine's OWN config stage (the
  // draft's stays without it), its reach on the refine's generate-video.
  JobSpec vdn = j;
  vdn.params["regenerate_tuning"] = {{"vdn", true}, {"vdn_range", 2}};
  vdn.model.regenerate_branch = "/m/vdn/stage-dmd-step-250";
  auto vg = vp::build_video(vdn, first);
  REQUIRE_OK(vg);
  CHECK(jget<std::string>(config_of(find_stage(vg->spec,
                                               "regenerate-config")),
                          "linear_branch", "") ==
        vdn.model.regenerate_branch.string());
  CHECK(!config_of(find_stage(vg->spec, "minimax-h3-model-config"))
             .contains("linear_branch"));
  const Json vr = config_of(find_stage(vg->spec, "regenerate"));
  CHECK(jget(vr, "vdn_range", -1) == 2 && !vr.contains("sol_attn"));
  CHECK(!vr.contains("vdn_range_steps"));
  // ...its reach a step: the refine's three.
  vdn.params["regenerate_tuning"]["vdn_range"] = "3,1,1";
  auto vs = vp::build_video(vdn, first);
  REQUIRE_OK(vs);
  const Json vsr = config_of(find_stage(vs->spec, "regenerate"));
  CHECK(jget(vsr, "vdn_range", -1) == 3);
  CHECK(jget<std::string>(vsr, "vdn_range_steps", "") == "3,1,1");
  CHECK(!config_of(find_stage(vg->spec, "generate-video"))
             .contains("vdn_range"));
  // A draft without the refiner's files is refused; none asked, the clip
  // is made at its size as it always was.
  JobSpec bare = j;
  bare.model.regenerate_lora.clear();
  CHECK(!vp::build_video(bare, first).ok());
  JobSpec plain = j;
  plain.params.erase("draft");
  auto p = vp::build_video(plain, first);
  REQUIRE_OK(p);
  CHECK(!find_stage(p->spec, "latent-upscale"));
  CHECK(jget(config_of(find_stage(p->spec, "generate-video")), "width",
             0) == 2560);
  CHECK(src_of(find_stage(p->spec, "vae-decode"), 0) == "generate-video");
}

// A Ref2VA clip past 768P (DESIGN §4q): drafted by Ref2VA from its
// references at 768P, its latent enlarged and refined on FL2VA -- the
// refiner's base -- against words of its own, read by FL2VA's prompt
// encoder: FL2VA's model-select, DiT and conditioner, Ref2VA's VAE. An
// FL2VA clip given words for its refine reads them through its own
// encoder; a continuation is regenerated too (DESIGN §4e).
TEST(graph_builder, a_ref2va_clip_is_drafted_and_refined_on_fl2va)
{
  static auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Picture 1> walks along the shore"},
              {"width", 2560}, {"height", 1440}, {"frames", 39},
              {"fps", 24.0}, {"steps", 8}, {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate", "open-h3-regenerate-2k"},
              {"regenerate_prompt", "a woman in a red coat walks along "
                                    "the shore at dusk"},
              {"regenerate_tuning", {{"sol_attn", true}}},
              {"regenerate_spec", {{"steps", 3},
                                   {"base", "minimax-h3-fl2va"}}}};
  j.model.dit = "/m/ref2va-community-dit";
  j.model.encoder_weights = "/m/ref2va-encoder.ckpt";
  j.model.regenerate_lora = "/m/regen/lora.safetensors";
  j.model.latent_upscaler = "/m/regen/up.safetensors";
  j.model.regenerate_base = "/models/minimax-h3-fl2va";
  j.model.regenerate_base_engine = cat->find("minimax-h3-fl2va")->engine;
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/woman.png";
  refs[0].kind = "image";
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  // The draft: Ref2VA's, from its references, at 768P.
  const Json* gen = find_stage(g->spec, "generate-video");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "video-ref-encoder");
  CHECK(src_of(gen, 2) == "model-select");
  CHECK(jget(config_of(gen), "width", 0) == 1376);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "model-select")),
                          "hf_dir", "") == "/models/minimax-h3-ref2va");
  // The refine: FL2VA's model, its own words through FL2VA's encoder.
  const Json* bm = find_stage(g->spec, "regenerate-model-select");
  REQUIRE(bm);
  CHECK(jget<std::string>(config_of(bm), "hf_dir", "") ==
        "/models/minimax-h3-fl2va");
  const Json* words = find_stage(g->spec, "regenerate-prompt");
  REQUIRE(words);
  CHECK(jget<std::string>(config_of(words), "text", "") ==
        "a woman in a red coat walks along the shore at dusk");
  const Json* cond = find_stage(g->spec, "regenerate-conditioner");
  REQUIRE(cond);
  CHECK(jget<std::string>(*cond, "type", "") == "diffusion-conditioner");
  CHECK(src_of(cond, 0) == "regenerate-prompt");
  CHECK(src_of(cond, 2) == "regenerate-model-select");
  CHECK(!config_of(cond).contains("encoder_dir"));
  const Json* ref = find_stage(g->spec, "regenerate");
  REQUIRE(ref);
  CHECK(src_of(ref, 0) == "regenerate-conditioner");
  CHECK(src_of(ref, 2) == "regenerate-model-select");
  CHECK(src_of(ref, 11) == "latent-upscale");
  CHECK(!config_of(ref).contains("dit_dir"));  // FL2VA's own
  CHECK(jget(config_of(ref), "sol_attn", false));
  CHECK(src_of(find_stage(g->spec, "latent-upscale"), 0) == "generate-video");
  // Decoded by the job's own VAE (one codec), the draft shown too.
  const Json* dec = find_stage(g->spec, "regenerate-decode");
  REQUIRE(dec);
  CHECK(src_of(dec, 1) == "model-select");
  CHECK(find_stage(g->spec, "draft-decode"));
  // FL2VA's DiT and encoder linked apart: the refine's.
  j.model.regenerate_base_dit = "/m/fl2va-dt.ckpt";
  j.model.regenerate_base_encoder = "/m/fl2va-encoder.ckpt";
  auto linked = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(linked);
  CHECK(jget<std::string>(config_of(find_stage(linked->spec, "regenerate")),
                          "dit_dir", "") == "/m/fl2va-dt.ckpt");
  CHECK(jget<std::string>(
            config_of(find_stage(linked->spec, "regenerate-conditioner")),
            "encoder_dir", "") == "/m/fl2va-encoder.ckpt");
  // A continuation: drafted from the clip it continues and regenerated
  // too, its seam matched on the refine's frames.
  refs[0].kind = "video";
  refs[0].list = false;
  refs[0].continues = true;
  auto cont = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(cont);
  CHECK(find_stage(cont->spec, "latent-upscale"));
  const Json* seam = find_stage(cont->spec, "seam");
  REQUIRE(seam);
  CHECK(src_of(seam, 0) == "regenerate-decode");
  // FL2VA given words for its refine: its own encoder reads them, on its
  // own model-select; none given, the draft's conditioning as before.
  JobSpec f = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  f.params = {{"prompt", "a lighthouse at dusk"}, {"width", 2560},
              {"height", 1440}, {"frames", 39}, {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate_prompt", "a white lighthouse, sharp detail"},
              {"regenerate_spec", {{"steps", 3},
                                   {"base", "minimax-h3-fl2va"}}}};
  f.model.regenerate_lora = "/m/regen/lora.safetensors";
  f.model.latent_upscaler = "/m/regen/up.safetensors";
  auto fg = vp::build_video(f, std::nullopt);
  REQUIRE_OK(fg);
  CHECK(!find_stage(fg->spec, "regenerate-model-select"));
  const Json* fc = find_stage(fg->spec, "regenerate-conditioner");
  REQUIRE(fc);
  CHECK(src_of(fc, 2) == "model-select");
  CHECK(src_of(find_stage(fg->spec, "regenerate"), 0) ==
        "regenerate-conditioner");
  f.params.erase("regenerate_prompt");
  auto plain = vp::build_video(f, std::nullopt);
  REQUIRE_OK(plain);
  CHECK(!find_stage(plain->spec, "regenerate-conditioner"));
  CHECK(src_of(find_stage(plain->spec, "regenerate"), 0) ==
        "diffusion-conditioner");
}

// A clip REGENERATED as an upscale (Render Upscaled by Open-H3-Regenerate-
// 2K, DESIGN §4q): read whole at 768P at most, encoded with its posterior
// sampled, enlarged, refined against its words, cut at its frames, its
// own sound joined after.
TEST(graph_builder, a_clip_is_regenerated_as_an_upscale)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpUpscaleVideo);
  j.model.regenerate_lora = "/m/regen/lora.safetensors";
  j.model.latent_upscaler = "/m/regen/up.safetensors";
  j.params = {{"width", 1920}, {"height", 1080},
              {"encode", {{"width", 1376}, {"height", 768}}},
              {"first", 0}, {"count", 121}, {"seed", 3},
              {"prompt", "a fox in snow"},
              {"regenerate_spec", {{"steps", 3}, {"posterior_seed", 42}}},
              {"tuning", {{"ane_ffn", true}}}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 1280;
  in.info.frame.height = 720;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 130;
  in.info.has_audio = true;
  j.inputs.push_back(in);
  auto g = vp::build_regenerate_video(j);
  REQUIRE_OK(g);
  REQUIRE(g->movie);
  CHECK(g->movie->gate.group == 0);
  CHECK(g->movie->count == 121);
  CHECK(g->audio_is_source);
  CHECK(g->frames == 121);
  const Json* fit = find_stage(g->spec, "fit");
  REQUIRE(fit);
  CHECK(src_of(fit, 0) == "read");
  CHECK(jget(config_of(fit), "width", 0) == 1376);
  CHECK(jget<std::string>(config_of(fit), "fit", "") == "crop");
  const Json* enc = find_stage(g->spec, "encode");
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0) == "stack");
  CHECK(jget<std::string>(config_of(enc), "posterior", "") == "sample");
  CHECK(jget(config_of(enc), "posterior_seed", 0) == 42);
  CHECK(src_of(find_stage(g->spec, "latent-upscale"), 0) == "encode");
  const Json* ref = find_stage(g->spec, "regenerate");
  REQUIRE(ref);
  CHECK(src_of(ref, 0) == "diffusion-conditioner");
  CHECK(src_of(ref, 11) == "latent-upscale");
  CHECK(jget(config_of(ref), "frames", 0) == 121);
  CHECK(jget(config_of(ref), "ane_ffn", false));
  // 1080 rows compute at 1088 and come back cut to 1080: no fit after.
  CHECK(!find_stage(g->spec, "fit-out"));
  const Json* tap = find_stage(g->spec, "tap");
  CHECK(src_of(tap, 0) == "regenerate-decode");
  CHECK(src_of(find_stage(g->spec, "write"), 0) == "tap");
  // A size the upscaler rounds DOWN (962 rows: 960) is fitted back.
  JobSpec odd = j;
  odd.params["height"] = 962;
  auto o = vp::build_regenerate_video(odd);
  REQUIRE_OK(o);
  CHECK(src_of(find_stage(o->spec, "fit-out"), 0) == "regenerate-decode");
  CHECK(src_of(find_stage(o->spec, "tap"), 0) == "fit-out");
  // Read at its own size: nothing fitted before the VAE.
  JobSpec own = j;
  own.params["encode"] = {{"width", 1280}, {"height", 720}};
  auto w = vp::build_regenerate_video(own);
  REQUIRE_OK(w);
  CHECK(!find_stage(w->spec, "fit"));
  CHECK(src_of(find_stage(w->spec, "stack"), 0) == "read");
  // Without words, or without the refiner, refused.
  JobSpec mute = j;
  mute.params.erase("prompt");
  CHECK(!vp::build_regenerate_video(mute).ok());
  JobSpec bare = j;
  bare.model.latent_upscaler.clear();
  CHECK(!vp::build_regenerate_video(bare).ok());
}

// IN CONTEXT (Open-H3-Regenerate-2K-IC, DESIGN §4q; vpipe c8fc15e5's
// minimax-h3-regenerate-2k-ic graph): an FL2VA clip past 768P drafted as
// ever, the draft decoded whole for Ref2VA's reference encoder -- its
// pixels to the vision tower, its latent folded onto them
// (`attach_latent` [2]: one latent for the reference and the upscaler)
// -- and the enlarged latent regenerated beside it on Ref2VA, under
// HyperFlow, LMS Sharp and the IC LoRA in that order, at the release's
// shifts and held timesteps, its prompt the task then the scene. The
// stage's preview reads the same decode. Render Upscaled the same,
// the clip as it was read its reference, no conditioner of words.
TEST(graph_builder, a_clip_is_regenerated_in_context)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  const JobSpec ref2va = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  const Json spec = {
      {"in_context", true},
      {"steps", 3},
      {"posterior_seed", 0},
      {"config", {{"video_shift", 12.0}, {"audio_shift", 3.0},
                  {"condition_timestep", 0.999},
                  {"condition_audio_timestep", 1.0}}},
      {"task", "Enhance <Video 1> into a high-quality version of the "
               "same video."}};
  j.params = {{"prompt", "<Picture 1> walks along the shore"},
              {"width", 2560}, {"height", 1440}, {"frames", 39},
              {"steps", 8}, {"seed", 7},
              {"draft", {{"width", 1376}, {"height", 768}}},
              {"regenerate", "open-h3-regenerate-2k-ic"},
              {"regenerate_prompt", "A woman walks along the shore."},
              {"regenerate_tuning", {{"sage_attn", true}, {"vdn", true}}},
              {"regenerate_adapters",
               Json::array({"/m/hf/hyperflow.st", "/m/ic/sharp.st"})},
              {"regenerate_spec", spec}};
  j.model.regenerate_lora = "/m/ic/lora/open_h3_regenerate_2k_ic_lora.st";
  j.model.latent_upscaler = "/m/regen/up.st";
  j.model.regenerate_base = "/models/minimax-h3-ref2va";
  j.model.regenerate_base_engine = ref2va.model.engine;
  j.model.regenerate_base_encoder = "/m/ref2va-encoder";
  j.model.regenerate_branch = "/m/vdn";
  vp::RefImage first{"/tmp/first.png", {1920, 1080}, false, true};
  auto g = vp::build_video(j, first);
  REQUIRE_OK(g);
  // The draft, decoded whole -- the released decoder, 8-bit -- and
  // stacked into one clip for the reference encoder.
  const Json* ddec = find_stage(g->spec, "draft-decode");
  REQUIRE(ddec);
  CHECK(src_of(ddec, 0) == "generate-video" && oport_of(ddec, 0) == 0);
  CHECK(!config_of(ddec).contains("fast_decoder"));
  const Json* clip = find_stage(g->spec, "draft-clip");
  REQUIRE(clip);
  CHECK(jget<std::string>(*clip, "type", "") == "temporal-stack");
  CHECK(src_of(clip, 0) == "draft-decode");
  CHECK(jget<std::string>(config_of(clip), "mode", "") == "video");
  // The preview from that decode: no second one.
  int decodes = 0;
  for (const auto& st : g->spec["stages"]) {
    decodes += jget<std::string>(st, "id", "") == "draft-decode" ? 1 : 0;
  }
  CHECK(decodes == 1);
  CHECK(src_of(find_stage(g->spec, "draft-stack"), 0) == "draft-decode");
  // The reference: Ref2VA's encoder, the words the task's then the
  // scene's -- never the draft's own tags.
  const Json* words = find_stage(g->spec, "regenerate-prompt");
  REQUIRE(words);
  CHECK(jget<std::string>(config_of(words), "text", "") ==
        "Enhance <Video 1> into a high-quality version of the same video."
        "\n\nScene description: A woman walks along the shore.");
  const Json* refs = find_stage(g->spec, "regenerate-references");
  REQUIRE(refs);
  CHECK(jget<std::string>(*refs, "type", "") == "video-ref-encoder");
  CHECK(src_of(refs, 0) == "regenerate-prompt");
  CHECK(src_of(refs, 1) == "regenerate-model-select");
  CHECK(src_of(refs, 2) == "draft-clip");
  CHECK(src_of(refs, 3) == "generate-video" && oport_of(refs, 3) == 0);
  CHECK(config_of(refs)["attach_latent"] == Json::array({2}));
  CHECK(jget(config_of(refs), "frames", 0) == 39);
  CHECK(jget<std::string>(config_of(refs), "encoder_dir", "") ==
        "/m/ref2va-encoder");
  CHECK(jget<std::string>(config_of(refs), "unload_when_idle", "") ==
        "destroy");
  CHECK(jget<std::string>(
            config_of(find_stage(g->spec, "regenerate-model-select")),
            "hf_dir", "") == "/models/minimax-h3-ref2va");
  // No conditioner of words: the references carry them.
  CHECK(!find_stage(g->spec, "regenerate-conditioner"));
  // Its config: the release's, its adapters first, its LoRA last; no
  // start, no VDN.
  const Json c = config_of(find_stage(g->spec, "regenerate-config"));
  CHECK(jget<std::string>(c, "lora", "") == "/m/hf/hyperflow.st");
  CHECK(jget<std::string>(c, "lora2", "") == "/m/ic/sharp.st");
  CHECK(jget<std::string>(c, "lora3", "") ==
        j.model.regenerate_lora.string());
  CHECK(jget(c, "lora3_scale", 0.0) == 1.0);
  CHECK(jget(c, "video_shift", 0.0) == 12.0);
  CHECK(jget(c, "condition_timestep", 0.0) == 0.999);
  CHECK(jget(c, "condition_audio_timestep", 0.0) == 1.0);
  CHECK(!c.contains("refine_start_sigma"));
  CHECK(!c.contains("linear_branch"));
  // The refine: the references' rows on 7 and 8, the enlarged latent on
  // 11, three steps.
  const Json* ref = find_stage(g->spec, "regenerate");
  REQUIRE(ref);
  CHECK(src_of(ref, 0) == "regenerate-references" && oport_of(ref, 0) == 0);
  CHECK(src_of(ref, 2) == "regenerate-model-select");
  CHECK(src_of(ref, 7) == "regenerate-references" && oport_of(ref, 7) == 1);
  CHECK(src_of(ref, 8) == "regenerate-references" && oport_of(ref, 8) == 2);
  CHECK(src_of(ref, 9) == "regenerate-config");
  CHECK(src_of(ref, 11) == "latent-upscale");
  CHECK(jget(config_of(ref), "steps", 0) == 3);
  CHECK(jget(config_of(ref), "sage_attn", false));
  CHECK(src_of(find_stage(g->spec, "latent-upscale"), 0) ==
        "generate-video");
  // Without words of its own: the prompt's.
  JobSpec bare = j;
  bare.params.erase("regenerate_prompt");
  auto b = vp::build_video(bare, first);
  REQUIRE_OK(b);
  CHECK(jget<std::string>(
            config_of(find_stage(b->spec, "regenerate-prompt")), "text",
            "")
            .ends_with("Scene description: <Picture 1> walks along the "
                       "shore"));
  // No previews: the draft still decoded, for the reference alone.
  JobSpec quiet = j;
  quiet.params["preview"] = false;
  auto q = vp::build_video(quiet, first);
  REQUIRE_OK(q);
  CHECK(find_stage(q->spec, "draft-decode") && q->draft_sink.empty());

  // Render Upscaled in context: Ref2VA's own job, the clip as it was
  // read its reference.
  JobSpec u = job_for("minimax-h3-ref2va", kOpUpscaleVideo);
  u.model.regenerate_lora = j.model.regenerate_lora;
  u.model.latent_upscaler = j.model.latent_upscaler;
  u.params = {{"width", 1920}, {"height", 1080},
              {"encode", {{"width", 1376}, {"height", 768}}},
              {"first", 0}, {"count", 39}, {"seed", 3},
              {"prompt", "a fox in snow"},
              {"regenerate_adapters", j.params["regenerate_adapters"]},
              {"regenerate_spec", spec}};
  JobInput in;
  in.role = "source";
  in.path = "/tmp/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 1376;
  in.info.frame.height = 768;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 39;
  u.inputs.push_back(in);
  auto ug = vp::build_regenerate_video(u);
  REQUIRE_OK(ug);
  CHECK(!find_stage(ug->spec, "diffusion-conditioner"));
  CHECK(jget(config_of(find_stage(ug->spec, "encode")), "posterior_seed",
             -1) == 0);
  const Json* urefs = find_stage(ug->spec, "regenerate-references");
  REQUIRE(urefs);
  CHECK(src_of(urefs, 1) == "model-select");
  CHECK(src_of(urefs, 2) == "stack");
  CHECK(src_of(urefs, 3) == "encode");
  CHECK(jget<std::string>(
            config_of(find_stage(ug->spec, "regenerate-prompt")), "text",
            "")
            .ends_with("Scene description: a fox in snow"));
  const Json* uref = find_stage(ug->spec, "regenerate");
  CHECK(src_of(uref, 0) == "regenerate-references");
  CHECK(src_of(uref, 2) == "model-select");
  CHECK(src_of(uref, 11) == "latent-upscale");
}

// A crop rides on the picture it belongs to, made real only as it is
// fed: an edit's base is fed as the crop's CANVAS (here a square cut
// from a 3:2 picture), and the crop goes with the feed to the decoder.
TEST(graph_builder, a_cropped_base_is_fed_as_its_canvas)
{
  JobSpec j = job_for("qwen-image-2.1", kOpEditImage);
  j.params["width"] = 1024;
  j.params["height"] = 1024;
  j.params["base_crop"] = {{"content_w", 1536}, {"content_h", 1024},
                           {"canvas_w", 1024},  {"canvas_h", 1024},
                           {"scale", 1.2},      {"rotate", 5.0}};
  std::vector<vp::RefImage> refs = {{"/tmp/base.png", {1536, 1024}, false,
                                     true}};
  auto g = vp::build_image_edit(j, refs);
  REQUIRE_OK(g);
  REQUIRE(g->references.size() == 1);
  const auto& f = g->references[0];
  CHECK(f.size.width == 1024 && f.size.height == 1024);
  CHECK(f.crop.scale_x == 1.2 && f.crop.rotate == 5.0);

  // A clip's first frame takes the same.
  JobSpec v = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  v.params = {{"prompt", "go"}, {"width", 832}, {"height", 480},
              {"base_crop", j.params["base_crop"]}};
  auto gv = vp::build_video(v, refs[0]);
  REQUIRE_OK(gv);
  REQUIRE(gv->references.size() == 1);
  CHECK(gv->references[0].size.width == 1024);
  CHECK(gv->references[0].crop.scale_y == 1.2);
}

// A trimmed clip exports from its mark-in, exactly as many frames as the
// marks keep, and its sound the same span.
TEST(graph_builder, a_trimmed_clip_exports_its_span)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpExportMedia);
  job.output_dir = "/tmp/out";
  job.params = {{"format", "h264"},
                {"trim", {{"in", 12}, {"out", 35}, {"rate_num", 24},
                          {"rate_den", 1}}}};
  JobInput clip;
  clip.role = "source";
  clip.path = "/in/clip.mp4";
  clip.info.type = media::MediaType::Video;
  clip.info.frame_rate = Rational{24, 1};
  clip.info.frame_count = 56;
  clip.info.has_audio = true;
  job.inputs = {clip};
  auto g = vp::build_export(job);
  REQUIRE_OK(g);
  const Json r = config_of(find_stage(g->spec, vp::kExportRead));
  CHECK(std::abs(jget(r, "start_s", 0.0) - 0.5) < 1e-9);
  CHECK(jget(r, "max_frames", 0) == 24);
  CHECK(std::abs(g->audio_start - 0.5) < 1e-9);
  CHECK(std::abs(g->audio_duration - 1.0) < 1e-9);
  CHECK(g->audio_part == clip.path && g->audio_is_source);

  // A mark-out alone runs from the start; past the end, to the end.
  job.params["trim"] = {{"out", 500}, {"rate_num", 24}, {"rate_den", 1}};
  auto all = vp::build_export(job);
  REQUIRE_OK(all);
  CHECK(jget(config_of(find_stage(all->spec, vp::kExportRead)),
             "max_frames", 0) ==
        56);
}

// A clip with a look exports through a valtz-source: Valtz decodes its
// frames with the look at each one (media::decode_movie) from the trim's
// mark-in, and vpipe writes them; tagged with the clip's colour and rate.
TEST(graph_builder, a_clip_with_a_look_is_fed_frame_by_frame)
{
  JobSpec job;
  job.id = JobId::make();
  job.op = std::string(kOpExportMedia);
  job.output_dir = "/tmp/out";
  job.params = {
      {"format", "hevc10"},
      {"adjust", {{"keys", Json::array({{{"frame", 0}},
                                        {{"frame", 55}, {"exposure", 1}}})},
                  {"rate_num", 24}, {"rate_den", 1}}},
      {"trim", {{"in", 12}, {"out", 35}}}};
  JobInput clip;
  clip.role = "source";
  clip.path = "/in/clip.mp4";
  clip.info.type = media::MediaType::Video;
  clip.info.frame_rate = Rational{24, 1};
  clip.info.frame_count = 56;
  clip.info.frame.width = 832;
  clip.info.frame.height = 480;
  clip.info.frame.color.primaries = media::Primaries::BT709;
  clip.info.frame.color.transfer = media::Transfer::BT709;
  job.inputs = {clip};
  auto g = vp::build_export(job);
  REQUIRE_OK(g);
  REQUIRE(g->movie.has_value());
  const auto& m = *g->movie;
  CHECK(m.first == 12 && m.count == 24);
  CHECK(m.size.width == 832 && m.size.height == 480);
  CHECK(m.adjust.keys.size() == 2);
  CHECK(jget(m.tags, "color_transfer", 0) == 1);
  CHECK(jget<std::int64_t>(m.tags, "fps_num", 0) == 24);
  const Json* read = find_stage(g->spec, vp::kExportRead);
  REQUIRE(read);
  CHECK(jget<std::string>(*read, "type", "") == valtz::exchange::kSourceType);
  CHECK(src_of(find_stage(g->spec, vp::kExportWrite), 0) ==
        vp::kExportRead);
}

// Favor's Custom, as a recipe records it ("tuning", and the branch the
// job was given): each option reaches the stage that takes it.
TEST(graph_builder, tuning_reaches_the_stages)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a kite"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"steps", 8}, {"seed", 1},
              {"tuning", {{"steps", 8}, {"hyperflow", true},
                          {"sol_attn", true}, {"sol_tau", 1.3},
                          {"sage_attn", true}, {"i8_gemm", false},
                          {"motion_cache", true}, {"video_shift", 10.0},
                          {"audio_shift", 2.5}, {"turbo", false}}}};
  j.model.lora = "/models/hyperflow/adapter.safetensors";
  j.model.branch = "/models/vdn/stage-dmd-step-250";
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json c = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(c, "linear_branch", "") == j.model.branch.string());
  CHECK(jget(c, "video_shift", 0.0) == 10.0);
  CHECK(jget(c, "audio_shift", 0.0) == 2.5);
  const Json gc = config_of(find_stage(g->spec, "generate-video"));
  CHECK(jget(gc, "sol_attn", false) && jget(gc, "sol_tau", 0.0) == 1.3);
  CHECK(jget(gc, "sage_attn", false) && jget(gc, "motion_cache", false));
  CHECK(!jget(gc, "i8_gemm", true));  // Custom's, over the catalog's
  CHECK(!gc.contains("hyperflow") && !gc.contains("turbo"));
  // VDN's reach, with VDN on alone.
  CHECK(!gc.contains("vdn_range"));
  JobSpec reach = j;
  reach.params["tuning"]["vdn"] = true;
  reach.params["tuning"]["vdn_range"] = 0;
  auto rg = vp::build_video(reach, std::nullopt);
  REQUIRE_OK(rg);
  CHECK(jget(config_of(find_stage(rg->spec, "generate-video")),
             "vdn_range", -1) == 0);
  // ...a reach a STEP: vpipe's vdn_range_steps, its first entry the
  // vdn_range beside it.
  reach.params["tuning"]["vdn_range"] = "2,1,1";
  auto sg = vp::build_video(reach, std::nullopt);
  REQUIRE_OK(sg);
  const Json stc = config_of(find_stage(sg->spec, "generate-video"));
  CHECK(jget(stc, "vdn_range", -1) == 2);
  CHECK(jget<std::string>(stc, "vdn_range_steps", "") == "2,1,1");
  // VDN off: neither.
  reach.params["tuning"]["vdn"] = false;
  auto ng = vp::build_video(reach, std::nullopt);
  REQUIRE_OK(ng);
  CHECK(!config_of(find_stage(ng->spec, "generate-video"))
             .contains("vdn_range_steps"));

  // A picture: the scheduler's shift, and the tiers generate-image takes.
  JobSpec p = job_for("krea2-turbo", kOpGenerateImage);
  p.params = {{"prompt", "a kite"}, {"width", 512}, {"height", 512},
              {"steps", 8}, {"seed", 1},
              {"tuning", {{"steps", 8}, {"shift", 0.5}, {"sol_attn", true},
                          {"sage_attn", false}, {"i8_gemm", true},
                          {"ane_ffn", true}, {"ane_qkv", true}}}};
  auto pg = vp::build_text_to_image(p);
  REQUIRE_OK(pg);
  const Json sc = config_of(find_stage(pg->spec, "scheduler-select"));
  CHECK(jget(sc, "shift", 0.0) == 0.5);
  const Json ic = config_of(find_stage(pg->spec, "generate-image"));
  CHECK(jget(ic, "sol_attn", false) && jget(ic, "i8_gemm", false));
  CHECK(jget(ic, "ane_ffn", false) && jget(ic, "ane_qkv", false));
  CHECK(!ic.contains("shift") && !ic.contains("steps_on"));
}

// Z-Image Turbo from words, as vpipe's own pipeline wires it
// (docs/pipelines/z-image-turbo-text-to-image): its config stage --
// guidance 0, the preview keys -- into the conditioner's model_config
// (5) and generate-image's (7); the scheduler simple, its shift 3.0
// linear, at the steps asked; no reference lists; a 16-bit result.
TEST(graph_builder, z_image_turbo_from_words)
{
  JobSpec j = job_for("z-image-turbo", kOpGenerateImage);
  j.model.preview = "/models/madebyollin/taef1";
  j.params = {{"prompt", "a red fox in snow"}, {"width", 512},
              {"height", 512}, {"steps", 8}, {"seed", 42}};
  auto g = vp::build_text_to_image(j);
  REQUIRE_OK(g);
  const Json& spec = g->spec;
  const Json* cfg = find_stage(spec, "z-image-model-config");
  REQUIRE(cfg);
  CHECK(jget<std::string>(*cfg, "type", "") == "z-image-model-config");
  const Json cc = config_of(cfg);
  CHECK(jget(cc, "guidance_scale", -1.0) == 0.0);
  CHECK(jget<std::string>(cc, "preview_vae", "") ==
        "/models/madebyollin/taef1");
  CHECK(g->preview_sink == "preview-sink");

  const Json sc = config_of(find_stage(spec, "scheduler-select"));
  CHECK(jget(sc, "steps", 0) == 8);
  CHECK(jget(sc, "shift", 0.0) == 3.0);
  CHECK(jget<std::string>(sc, "type", "") == "simple");
  CHECK(jget<std::string>(sc, "shift_type", "") == "linear");

  const Json* cond = find_stage(spec, "diffusion-conditioner");
  CHECK(src_of(cond, 0) == "text-prompt");
  CHECK(src_of(cond, 1).empty());                 // no negative
  CHECK(src_of(cond, 2) == "model-select");
  CHECK(src_of(cond, 5) == "z-image-model-config");
  const Json* gen = find_stage(spec, "generate-image");
  CHECK(src_of(gen, 0) == "diffusion-conditioner");
  CHECK(src_of(gen, 2) == "model-select");
  CHECK(src_of(gen, 4) == "scheduler-select");
  CHECK(src_of(gen, 7) == "z-image-model-config");
  CHECK(!find_stage(spec, vp::kRefList));
  const Json gc = config_of(gen);
  CHECK(jget(gc, "width", 0) == 512 && jget(gc, "height", 0) == 512);
  CHECK(jget(gc, "steps", 0) == 8 && jget(gc, "seed", 0) == 42);
  const Json* dec = find_stage(spec, "vae-decode");
  CHECK(src_of(dec, 0) == "generate-image");
  CHECK(jget(config_of(find_stage(spec, "save-image")), "bit_depth", 0) ==
        16);
}

// The LoRA slots after the first -- style or identity adapters, up to
// vpipe's eight in all -- reach the stage that takes them, each at its
// strength -- a negative one too, the adapter subtracted: H3's config
// stage, generate-image for pictures. A slot is its index, so one left
// empty keeps its place.
// A LoRA trained (DESIGN §8c): vpipe's training graph as its ready
// one lays it out -- the dataset into the conditioner and the VAE, both
// with the optimizer into train-lora -- its keys as settled, nothing
// registered, its previews named for the run beside the adapter, and
// its metrics and checkpoints to sinks.
TEST(graph_builder, a_lora_is_trained_as_vpipes_graph)
{
  JobSpec j = job_for("qwen-image-2.1", kOpTrainLora);
  j.params = {{"dataset", {{"dir", "/t/boxy/dataset"},
                           {"trigger_word", "ohwx"},
                           {"resolution", Json::array({512, 768})}}},
              {"optimizer", {{"optimizer", "lion"}}},
              {"train", {{"output_dir", "/t/boxy"}, {"name", "boxy"},
                         {"steps", 30}, {"rank", 8}}},
              {"run", "0000000000042"}};
  auto g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  CHECK(g->output == "/t/boxy/boxy.safetensors");
  CHECK(g->command_stage == "train");
  const Json* ds = find_stage(g->spec, "dataset");
  const Json* tr = find_stage(g->spec, "train");
  const Json* cond = find_stage(g->spec, "conditioner");
  const Json* enc = find_stage(g->spec, "vae-encode");
  REQUIRE(ds && tr && cond && enc);
  CHECK(jget<std::string>(config_of(ds), "trigger_word", "") == "ohwx");
  CHECK(src_of(cond, 0) == "dataset" && src_of(enc, 0) == "dataset");
  CHECK(src_of(tr, 0) == "conditioner" && src_of(tr, 1) == "vae-encode" &&
        src_of(tr, 2) == "dataset" && src_of(tr, 4) == "optimizer");
  const Json tc = config_of(tr);
  CHECK(jget(tc, "steps", 0) == 30 && jget(tc, "rank", 0) == 8);
  CHECK(!jget(tc, "register", true));
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "optimizer")),
                          "optimizer", "") == "lion");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "save-preview")),
                          "path", "") ==
        "/t/boxy/previews/0000000000042-%04d.png");
  CHECK(find_stage(g->spec, g->metrics_sink) != nullptr);
  CHECK(find_stage(g->spec, g->checkpoint_sink) != nullptr);
  // Its name and its folders it cannot do without.
  j.params["train"].erase("name");
  CHECK(!vp::build_train_lora(j).ok());
}

// A LoRA TRAINED SPLIT across the paired Macs (DESIGN §11c): rank 0 is
// the whole graph, train-lora given its share and the transport; rank 1
// a train-lora stage alone -- no dataset, no encoders, no previews'
// decode -- its dataset rank 0's, its state where it is told.
TEST(graph_builder, a_lora_trained_split_has_its_two_ranks)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpTrainLora);
  const Json tp = {{"rank", 0}, {"ranks", 2},
                   {"heads", Json::array({0, 40})},
                   {"ffn", Json::array({0, 10240})},
                   {"needs", "h3-train"},
                   {"params", {{"role", "connect"}}}};
  j.params = {{"dataset", {{"dir", "/t/fox/dataset"}}},
              {"optimizer", {{"optimizer", "adamw"}}},
              {"train", {{"output_dir", "/t/fox"}, {"name", "fox"}}},
              {"shape", "h3"}, {"tensor_parallel", tp}};
  auto g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  const Json tc = config_of(find_stage(g->spec, "train"));
  CHECK(jget(jget(tc, "tensor_parallel", Json()), "rank", -1) == 0);
  CHECK(jget<std::string>(jget(tc, "tensor_parallel", Json()), "transport",
                          "") == ex::kTpTransport);
  // What the member checks it trains is Valtz's, never vpipe's.
  CHECK(!jget(tc, "tensor_parallel", Json()).contains("needs"));
  CHECK(find_stage(g->spec, "dataset") != nullptr);

  JobSpec f = job_for("minimax-h3-fl2va", kOpTrainLora);
  Json peer = tp;
  peer["rank"] = 1;
  f.params = {{"train_follower", true}, {"shape", "h3"},
              {"train", {{"output_dir", "/s/ranks/fox"}, {"name", "fox"},
                         {"resume", "auto"}}},
              {"tensor_parallel", peer}};
  g = vp::build_train_lora(f);
  REQUIRE_OK(g);
  const Json* tr = find_stage(g->spec, "train");
  REQUIRE(tr);
  CHECK(tr->at("iports").empty());
  CHECK(find_stage(g->spec, "dataset") == nullptr);
  CHECK(find_stage(g->spec, "conditioner") == nullptr);
  CHECK(find_stage(g->spec, "vae-decode") == nullptr);
  const Json fc = config_of(tr);
  CHECK(jget<std::string>(fc, "hf_dir", "") == f.model.dir.string());
  CHECK(jget<std::string>(fc, "output_dir", "") == "/s/ranks/fox");
  CHECK(jget(jget(fc, "tensor_parallel", Json()), "rank", -1) == 1);
  CHECK(find_stage(g->spec, g->metrics_sink) != nullptr);
  // Its share it cannot do without.
  f.params.erase("tensor_parallel");
  CHECK(!vp::build_train_lora(f).ok());
}

// A LoRA trained DATA-PARALLEL (DESIGN §11c): the plan's tensor_parallel
// with mode "data" reaches train-lora as vpipe's data_parallel -- the
// ranks, each one's samples, the transport and its params -- no share
// of the DiT; any family (Qwen-Image 2.1 here); the member's graph the
// train-lora stage alone.
TEST(graph_builder, a_lora_trained_data_parallel_has_its_two_ranks)
{
  JobSpec j = job_for("qwen-image-2.1", kOpTrainLora);
  const Json plan = {{"rank", 0}, {"ranks", 2}, {"mode", "data"},
                     {"samples", Json::array({1, 2})},
                     {"params", {{"role", "connect"}}}};
  j.params = {{"dataset", {{"dir", "/t/fox/dataset"}}},
              {"optimizer", {{"optimizer", "adamw"}}},
              {"train", {{"output_dir", "/t/fox"}, {"name", "fox"}}},
              {"tensor_parallel", plan}};
  auto g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  const Json tc = config_of(find_stage(g->spec, "train"));
  CHECK(!tc.contains("tensor_parallel"));
  const Json dp = jget(tc, "data_parallel", Json());
  CHECK(jget(dp, "rank", -1) == 0);
  CHECK(jget(dp, "samples", Json()) == Json::array({1, 2}));
  CHECK(jget<std::string>(dp, "transport", "") == ex::kTpTransport);
  CHECK(jget<std::string>(jget(dp, "params", Json()), "role", "") ==
        "connect");
  CHECK(!dp.contains("heads") && !dp.contains("mode"));

  JobSpec f = job_for("qwen-image-2.1", kOpTrainLora);
  Json peer = plan;
  peer["rank"] = 1;
  f.params = {{"train_follower", true},
              {"train", {{"output_dir", "/s/ranks/fox"}, {"name", "fox"},
                         {"resume", "auto"}}},
              {"tensor_parallel", peer}};
  g = vp::build_train_lora(f);
  REQUIRE_OK(g);
  const Json fc = config_of(find_stage(g->spec, "train"));
  CHECK(jget(jget(fc, "data_parallel", Json()), "rank", -1) == 1);
  CHECK(!fc.contains("tensor_parallel"));
  CHECK(find_stage(g->spec, "dataset") == nullptr);
}

// MiniMax H3's training graphs (vpipe's minimax-h3-train-lora*): FL2VA's
// clips with their soundtracks in and their previews out as MP4s, its
// keyframe tasks shown to the conditioner; Ref2VA's references through
// video-ref-encoder into train's 6 and 7; MiniMax-H3-Image's conditioner
// on another model's text encoder, its edit pairs as Ref2VA's.
TEST(graph_builder, minimax_h3_trains_on_clips_references_and_edits)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpTrainLora);
  const Json base = {
      {"dataset", {{"dir", "/t/fox/dataset"}, {"trigger_word", "ohwx"},
                   {"media", "auto"}, {"frames", Json::array({39})},
                   {"task_mix", {{"t2va", 1}, {"i2va", 1}}}}},
      {"optimizer", {{"optimizer", "adamw8bit"}}},
      {"train", {{"output_dir", "/t/fox"}, {"name", "fox"}}},
      {"run", "0000000000007"}, {"shape", "h3"}, {"clips", true}};
  j.params = base;
  auto g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  const Json* tr = find_stage(g->spec, "train");
  const Json* cond = find_stage(g->spec, "conditioner");
  const Json* aenc = find_stage(g->spec, "audio-vae-encode");
  REQUIRE(tr && cond && aenc);
  CHECK(src_of(aenc, 0) == "dataset");
  CHECK(src_of(tr, 5) == "audio-vae-encode");
  CHECK(src_of(cond, 3) == "dataset");     // the keyframes, shown
  CHECK(find_stage(g->spec, "audio-vae-decode") != nullptr);
  const Json* sp = find_stage(g->spec, "save-preview");
  REQUIRE(sp);
  CHECK(jget<std::string>(*sp, "type", "") == "save-video");
  CHECK(jget<std::string>(config_of(sp), "output_url", "") ==
        "/t/fox/previews/0000000000007-%04d.mp4");
  // Stills alone: no soundtrack, previews as pictures, train's 5 unwired.
  j.params["clips"] = false;
  g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  CHECK(find_stage(g->spec, "audio-vae-encode") == nullptr);
  CHECK(jget<std::string>(*find_stage(g->spec, "save-preview"), "type",
                          "") == "save-image");
  CHECK(find_stage(g->spec, "train")->at("iports").size() == 5);

  // Ref2VA: the references' rows.
  j = job_for("minimax-h3-ref2va", kOpTrainLora);
  j.params = base;
  j.params["shape"] = "h3-ref2va";
  j.params["reference_short_edge"] = 1024;
  g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  tr = find_stage(g->spec, "train");
  const Json* vre = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(tr && vre);
  CHECK(find_stage(g->spec, "conditioner") == nullptr);
  CHECK(src_of(tr, 0) == "video-ref-encoder" &&
        src_of(tr, 6) == "video-ref-encoder" &&
        src_of(tr, 7) == "video-ref-encoder");
  CHECK(jget(config_of(vre), "references_from_prompt", false));
  CHECK(jget(config_of(vre), "frames", 0) == 39);
  CHECK(jget(config_of(vre), "reference_image_short_edge", 0) == 1024);

  // MiniMax-H3-Image: on another model's text encoder, or edits.
  j = job_for("minimax-h3-image", kOpTrainLora);
  j.params = base;
  j.params["shape"] = "h3-image";
  CHECK(!vp::build_train_lora(j).ok());   // no encoder named
  j.model.encoder = "/m/MiniMax-H3/FL2VA";
  g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "conditioner")),
                          "encoder_dir", "") == "/m/MiniMax-H3/FL2VA");
  CHECK(find_stage(g->spec, "audio-vae-encode") == nullptr);
  j.params["edit"] = true;
  g = vp::build_train_lora(j);
  REQUIRE_OK(g);
  tr = find_stage(g->spec, "train");
  vre = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(tr && vre);
  CHECK(jget<std::string>(config_of(vre), "encoder_dir", "") ==
        "/m/MiniMax-H3/FL2VA");
  CHECK(src_of(tr, 5).empty() && src_of(tr, 6) == "video-ref-encoder");
}

// DIALS on H3's config stage: a constant row at its strength; a
// schedule as vpipe's time curve -- the row at the largest strength, its
// keys strength / that in normalized time -- a picture's constants alone,
// a Dial off or at 0 left out.
TEST(graph_builder, minimax_h3_dials_ride_the_config)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a kite"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"steps", 6}, {"seed", 1},
              {"tuning", {{"dials", Json::array({
                  {{"path", "/d/aura.safetensors"}, {"on", true},
                   {"strength", 1.25}},
                  {{"path", "/d/drain.safetensors"}, {"on", true},
                   {"strength", 1.0},
                   {"points", Json::array({Json::array({0.0, 0.0}),
                                           Json::array({0.5, -1.0}),
                                           Json::array({1.0, 2.0})})}},
                  {{"path", "/d/off.safetensors"}, {"on", false},
                   {"strength", 1.0}},
                  {{"path", "/d/zero.safetensors"}, {"on", true},
                   {"strength", 0.0}},
              })}}}};
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json c = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  const Json rows = jget(c, "dials", Json::array());
  REQUIRE(rows.size() == 2);
  CHECK(rows[0]["dial"] == "/d/aura.safetensors");
  CHECK(rows[0]["strength"].get<double>() == 1.25);
  CHECK(!rows[0].contains("time"));
  CHECK(rows[1]["strength"].get<double>() == 2.0);
  const Json t = rows[1]["time"];
  CHECK(t["type"] == "keys" && t["unit"] == "normalized" &&
        t["interp"] == "linear");
  REQUIRE(t["points"].size() == 3);
  CHECK(t["points"][1][1].get<double>() == -0.5);
  CHECK(t["points"][2][1].get<double>() == 1.0);

  // A picture (MiniMax-H3-Image): the constant rows; a schedule its
  // strength (the core settles a picture's to a constant).
  JobSpec p = job_for("minimax-h3-image", kOpGenerateImage);
  p.params = {{"prompt", "a kite"}, {"width", 1024}, {"height", 1024},
              {"seed", 1}, {"tuning", j.params["tuning"]}};
  auto pg = vp::build_text_to_image(p);
  REQUIRE_OK(pg);
  const Json pc = config_of(find_stage(pg->spec, "minimax-h3-model-config"));
  for (const auto& r : jget(pc, "dials", Json::array())) {
    CHECK(!r.contains("time"));
  }
}

TEST(graph_builder, every_lora_slot)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a kite"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"steps", 6}, {"seed", 1},
              {"lora_scale", 1.0}};
  j.model.lora = "/loras/turbo.safetensors";
  for (int k = 2; k <= kLoraSlots; ++k) {
    j.model.more_loras.push_back(std::format("/loras/s{}.safetensors", k));
    j.params[std::format("lora{}_scale", k)] = k / 10.0;
  }
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json c = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(c, "lora", "") == "/loras/turbo.safetensors");
  for (int k = 2; k <= kLoraSlots; ++k) {
    const std::string key = std::format("lora{}", k);
    CHECK(jget<std::string>(c, key.c_str(), "") ==
          std::format("/loras/s{}.safetensors", k));
    CHECK(jget(c, (key + "_scale").c_str(), 0.0) == k / 10.0);
  }
  CHECK(!c.contains("lora9"));

  JobSpec p = job_for("krea2-turbo", kOpGenerateImage);
  p.params = {{"prompt", "a kite"}, {"width", 512}, {"height", 512},
              {"steps", 8}, {"seed", 1}, {"lora2_scale", 0.9},
              {"lora4_scale", -0.5}};
  p.model.more_loras = {"/loras/m87.safetensors", "",
                        "/loras/ink.safetensors"};
  auto pg = vp::build_text_to_image(p);
  REQUIRE_OK(pg);
  const Json ic = config_of(find_stage(pg->spec, "generate-image"));
  CHECK(jget<std::string>(ic, "lora2", "") == "/loras/m87.safetensors");
  CHECK(jget(ic, "lora2_scale", 0.0) == 0.9);
  CHECK(!ic.contains("lora3"));
  CHECK(jget<std::string>(ic, "lora4", "") == "/loras/ink.safetensors");
  CHECK(jget(ic, "lora4_scale", 0.0) == -0.5);
  CHECK(!ic.contains("lora"));
}

// Community checkpoints: the DiT as generate-*'s dit_dir; the VAE through
// its own model-select, so the DiT stages keep the model's.
TEST(graph_builder, community_dit_and_vae)
{
  JobSpec p = job_for("krea2-turbo", kOpGenerateImage);
  p.params = {{"prompt", "a kite"}, {"width", 512}, {"height", 512},
              {"steps", 8}, {"seed", 1}};
  p.model.dit = "/ckpt/krea-finetune.safetensors";
  p.model.vae = "/ckpt/better-vae";
  auto g = vp::build_text_to_image(p);
  REQUIRE_OK(g);
  const Json ic = config_of(find_stage(g->spec, "generate-image"));
  CHECK(jget<std::string>(ic, "dit_dir", "") == p.model.dit.string());
  CHECK(src_of(find_stage(g->spec, "generate-image"), 2) == "model-select");
  const Json* vs = find_stage(g->spec, "vae-select");
  REQUIRE(vs);
  CHECK(jget<std::string>(config_of(vs), "hf_dir", "") ==
        p.model.vae.string());
  CHECK(src_of(find_stage(g->spec, "vae-decode"), 1) == "vae-select");

  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a kite"}, {"width", 832}, {"height", 480},
              {"frames", 39}, {"steps", 6}, {"seed", 1}};
  j.model.dit = "/ckpt/h3-fp8.safetensors";
  auto v = vp::build_video(j, std::nullopt);
  REQUIRE_OK(v);
  CHECK(jget<std::string>(config_of(find_stage(v->spec, "generate-video")),
                          "dit_dir", "") == j.model.dit.string());
  CHECK(!find_stage(v->spec, "vae-select"));
  CHECK(src_of(find_stage(v->spec, "vae-decode"), 1) == "model-select");
}

// A family's own options, declared by its extension (catalog
// engine.vpipe.options): each settled value goes to the stage the option
// names -- generate-image, or the family's config stage.
TEST(graph_builder, declared_options_reach_their_stages)
{
  JobSpec p = job_for("krea2-turbo", kOpGenerateImage);
  p.model.engine["vpipe"]["options"] = {
    {{"key", "acme_cache"}, {"type", "bool"}},
    {{"key", "acme_window"}, {"type", "int"}, {"stage", "config"}},
    {{"key", "acme_unset"}, {"type", "bool"}}};
  p.params = {{"prompt", "a kite"}, {"width", 512}, {"height", 512},
              {"steps", 8}, {"seed", 1},
              {"tuning", {{"acme_cache", true}, {"acme_window", 6}}}};
  auto g = vp::build_text_to_image(p);
  REQUIRE_OK(g);
  const Json ic = config_of(find_stage(g->spec, "generate-image"));
  CHECK(jget(ic, "acme_cache", false));
  CHECK(!ic.contains("acme_window") && !ic.contains("acme_unset"));
  const Json cc = config_of(find_stage(g->spec, "krea2-model-config"));
  CHECK(jget(cc, "acme_window", 0) == 6);
}

// ---- kept encodings (DESIGN §4l) ------------------------------------------

namespace {

// An EncodingCache holding the keys in `held`.
struct FakeCache {
  vp::EncodingCache     c;
  std::set<std::string> held;

  explicit FakeCache(std::string model = "stamp-1")
  {
    c.engine = "vpipe test";
    c.model = std::move(model);
    c.kept = [this](const std::string& k) { return held.contains(k); };
  }
  FakeCache(const FakeCache&) = delete;
};

const vp::EncodingIo*
io_of(const vp::BuiltGraph& g, std::string_view what, std::size_t nth = 0)
{
  for (const auto& io : g.encodings) {
    if (io.what == what && nth-- == 0) {
      return &io;
    }
  }
  return nullptr;
}

std::string
type_of(const Json* stage)
{
  return stage ? jget<std::string>(*stage, "type", "") : "<none>";
}

}

// A prompt's conditioning: tapped beside the DiT as it is made, named by
// the words, the model's files, vpipe's build and the config beat it
// reads -- not the seed, the steps, the size or the preview -- and, kept,
// fed in the conditioner's place: no text encoder, no words read.
TEST(graph_builder, a_prompts_conditioning_is_tapped_then_fed)
{
  JobSpec j = job_for("krea2-turbo", kOpGenerateImage);
  j.model.preview = "/models/tae";
  FakeCache fc;
  auto miss = vp::build_text_to_image(j, &fc.c);
  REQUIRE_OK(miss);
  const auto* io = io_of(*miss, "conditioning");
  REQUIRE(io);
  CHECK(!io->fed);
  REQUIRE(io->ports.size() == 1);
  const Json* tap = find_stage(miss->spec, io->ports[0].stage);
  CHECK(type_of(tap) == ex::kSinkType);
  CHECK(src_of(tap, 0) == "diffusion-conditioner" && oport_of(tap, 0) == 0);
  CHECK(src_of(find_stage(miss->spec, "generate-image"), 0) ==
        "diffusion-conditioner");
  const std::string key = io->key;
  CHECK(key.starts_with("enc-conditioning-"));
  CHECK(cache::CacheStore::valid_key(key));

  JobSpec other = j;
  other.params["seed"] = 8;
  other.params["steps"] = 4;
  other.params["width"] = 768;
  other.params["preview"] = false;
  auto same = vp::build_text_to_image(other, &fc.c);
  REQUIRE_OK(same);
  CHECK(io_of(*same, "conditioning")->key == key);
  other = j;
  other.params["prompt"] = "a hat";
  auto words = vp::build_text_to_image(other, &fc.c);
  REQUIRE_OK(words);
  CHECK(io_of(*words, "conditioning")->key != key);
  FakeCache moved("stamp-2");
  auto files = vp::build_text_to_image(j, &moved.c);
  REQUIRE_OK(files);
  CHECK(io_of(*files, "conditioning")->key != key);

  fc.held.insert(key);
  auto hit = vp::build_text_to_image(j, &fc.c);
  REQUIRE_OK(hit);
  CHECK(!find_stage(hit->spec, "diffusion-conditioner"));
  CHECK(!find_stage(hit->spec, "text-prompt"));
  const auto* fed = io_of(*hit, "conditioning");
  REQUIRE(fed && fed->fed && fed->key == key);
  CHECK(type_of(find_stage(hit->spec, fed->ports[0].stage)) ==
        ex::kSourceType);
  const Json* gen = find_stage(hit->spec, "generate-image");
  CHECK(src_of(gen, 0) == fed->ports[0].stage);
  CHECK(src_of(gen, 7) == "krea2-model-config");
  // No cache: the graph as ever.
  auto plain = vp::build_text_to_image(j);
  REQUIRE_OK(plain);
  CHECK(plain->encodings.empty());
  CHECK(!find_stage(plain->spec, vp::kConditioningTap));
}

// An edit's two encodings are kept apart: the pictures' latents by the
// pictures alone, the conditioning by the words -- and the pictures, where
// the text encoder sees them (Qwen-Image 2.1). Each kept is fed; a
// picture is still read while something encodes it, and not at all once
// both are kept (the base's EXIF still carried to the result).
TEST(graph_builder, an_edits_latents_and_conditioning_are_kept_apart)
{
  JobSpec j = job_for("qwen-image-2.1", kOpEditImage);
  std::vector<vp::RefImage> pics = {
      {"/base.png", {1024, 768}, false, true, ContentHash::of("base")},
      {"/ref.png", {512, 512}, false, false, ContentHash::of("ref")}};
  FakeCache fc;
  auto miss = vp::build_image_edit(j, pics, &fc.c);
  REQUIRE_OK(miss);
  const auto* cond = io_of(*miss, "conditioning");
  const auto* lat = io_of(*miss, "latents");
  REQUIRE(cond && lat);
  CHECK(!cond->fed && !lat->fed);
  REQUIRE(lat->ports.size() == 1);
  CHECK(lat->ports[0].list);
  const Json* tap = find_stage(miss->spec, lat->ports[0].stage);
  CHECK(src_of(tap, 0) == vp::kRefLatents && oport_of(tap, 0) == 1);
  const std::string cond_key = cond->key;
  const std::string lat_key = lat->key;

  // Latents kept, other words: the pictures read for the text encoder,
  // not encoded again.
  fc.held.insert(lat_key);
  JobSpec hat = j;
  hat.params["prompt"] = "a hat";
  auto lk = vp::build_image_edit(hat, pics, &fc.c);
  REQUIRE_OK(lk);
  CHECK(io_of(*lk, "latents")->fed && io_of(*lk, "latents")->key == lat_key);
  CHECK(io_of(*lk, "conditioning")->key != cond_key);
  CHECK(!find_stage(lk->spec, vp::kRefLatents));
  CHECK(lk->references.size() == 2);
  CHECK(src_of(find_stage(lk->spec, "diffusion-conditioner"), 6) ==
        vp::kRefList);
  CHECK(src_of(find_stage(lk->spec, "generate-image"), 8) ==
        vp::kKeptLatents);

  // Both kept: no encoder; the base alone read and fitted, for the
  // snapback -- and with Keep Unchanged Pixels off, no picture read.
  fc.held.insert(cond_key);
  auto both = vp::build_image_edit(j, pics, &fc.c);
  REQUIRE_OK(both);
  REQUIRE(both->references.size() == 1);
  CHECK(both->references[0].base);
  CHECK(find_stage(both->spec, "ref-0") && !find_stage(both->spec,
                                                       vp::kRefList));
  CHECK(src_of(find_stage(both->spec, "snapback"), 1) == "ref-0-fit");
  CHECK(src_of(find_stage(both->spec, "ref-0-fit"), 0) == "ref-0");
  JobSpec plain = j;
  plain.params["tuning"] = {{"snapback", false}};
  auto none = vp::build_image_edit(plain, pics, &fc.c);
  REQUIRE_OK(none);
  CHECK(none->references.empty());
  CHECK(!find_stage(none->spec, "ref-0") && !find_stage(none->spec,
                                                        vp::kRefList));
  CHECK(!find_stage(none->spec, "snapback"));
  CHECK(!find_stage(both->spec, "diffusion-conditioner"));
  CHECK(!find_stage(both->spec, "text-prompt"));
  CHECK(both->exif_from == "/base.png");
  const Json* gen = find_stage(both->spec, "generate-image");
  CHECK(src_of(gen, 0) == vp::kKeptConditioning);
  CHECK(src_of(gen, 8) == vp::kKeptLatents);

  // Another base: both are another encoding.
  auto moved = pics;
  moved[0].hash = ContentHash::of("another base");
  auto other = vp::build_image_edit(j, moved, &fc.c);
  REQUIRE_OK(other);
  CHECK(io_of(*other, "conditioning")->key != cond_key);
  CHECK(io_of(*other, "latents")->key != lat_key);
  // The same base with a look laid on: another picture.
  JobSpec looked = j;
  looked.params["base_adjust"] = {{"exposure", 0.5}};
  auto lit = vp::build_image_edit(looked, pics, &fc.c);
  REQUIRE_OK(lit);
  CHECK(io_of(*lit, "latents")->key != lat_key);
  // A picture whose bytes are not known: nothing kept for the edit.
  moved[0].hash = {};
  auto unknown = vp::build_image_edit(j, moved, &fc.c);
  REQUIRE_OK(unknown);
  CHECK(unknown->encodings.empty());
  CHECK(find_stage(unknown->spec, "diffusion-conditioner"));
}

// FLUX.2 klein's text encoder sees no picture: its conditioning is the
// words' alone, kept across bases, and with it kept the edit reads its
// pictures for the VAE only.
TEST(graph_builder, a_word_only_conditioning_is_kept_across_pictures)
{
  JobSpec j = job_for("flux2-klein-9b", kOpEditImage);
  std::vector<vp::RefImage> pics = {
      {"/base.png", {1024, 1024}, false, true, ContentHash::of("base")}};
  FakeCache fc;
  auto a = vp::build_image_edit(j, pics, &fc.c);
  REQUIRE_OK(a);
  pics[0].hash = ContentHash::of("another");
  auto b = vp::build_image_edit(j, pics, &fc.c);
  REQUIRE_OK(b);
  CHECK(io_of(*a, "conditioning")->key == io_of(*b, "conditioning")->key);
  CHECK(io_of(*a, "latents")->key != io_of(*b, "latents")->key);
  fc.held.insert(io_of(*a, "conditioning")->key);
  auto kept = vp::build_image_edit(j, pics, &fc.c);
  REQUIRE_OK(kept);
  CHECK(!find_stage(kept->spec, "diffusion-conditioner"));
  CHECK(find_stage(kept->spec, vp::kRefLatents));
  CHECK(kept->references.size() == 1);
}

// Draw Things checkpoints of a model's parts (ModelRef::encoder_weights /
// vae_weights; its DiT is `dit`) go to every stage that reads those
// WEIGHTS -- the conditioner, the reference encoder, each VAE -- as
// `encoder_dir` / `vae_dir`, the model's own folder still hf_dir; and an
// encoding made with them is keyed apart from one made without
// (EncodingCache::weights).
TEST(graph_builder, a_draw_things_models_parts_reach_their_stages)
{
  const std::string enc = "/dt/qwen_3_vl_8b_instruct_i8x.ckpt";
  const std::string vae = "/dt/qwen_image_2.1_vae_f16.ckpt";
  JobSpec e = job_for("qwen-image-2.1", kOpEditImage);
  e.model.encoder_weights = enc;
  e.model.vae_weights = vae;
  std::vector<vp::RefImage> pics = {
      {"/base.png", {1024, 768}, false, true, ContentHash::of("base")}};
  FakeCache plain;
  auto g = vp::build_image_edit(e, pics, &plain.c);
  REQUIRE_OK(g);
  CHECK(jget<std::string>(config_of(find_stage(g->spec,
                                               "diffusion-conditioner")),
                          "encoder_dir", "") == enc);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, vp::kRefLatents)),
                          "vae_dir", "") == vae);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "vae-decode")),
                          "vae_dir", "") == vae);
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "model-select")),
                          "hf_dir", "") == e.model.dir.string());
  // None linked: none laid on.
  JobSpec own = job_for("qwen-image-2.1", kOpEditImage);
  auto o = vp::build_image_edit(own, pics, &plain.c);
  REQUIRE_OK(o);
  CHECK(!config_of(find_stage(o->spec, "diffusion-conditioner"))
             .contains("encoder_dir"));
  CHECK(!config_of(find_stage(o->spec, "vae-decode")).contains("vae_dir"));
  // Keyed apart: the same job with Draw Things' encoder and VAE stamped
  // -- each encoding by the one it reads.
  FakeCache stamped;
  stamped.c.weights = {{"encoder", "e-1"}, {"vae", "v-1"}};
  auto st = vp::build_image_edit(e, pics, &stamped.c);
  REQUIRE_OK(st);
  CHECK(io_of(*st, "conditioning")->key != io_of(*g, "conditioning")->key);
  CHECK(io_of(*st, "latents")->key != io_of(*g, "latents")->key);
  FakeCache vae_only;
  vae_only.c.weights = {{"vae", "v-1"}};
  auto vo = vp::build_image_edit(e, pics, &vae_only.c);
  REQUIRE_OK(vo);
  CHECK(io_of(*vo, "conditioning")->key == io_of(*g, "conditioning")->key);
  CHECK(io_of(*vo, "latents")->key == io_of(*st, "latents")->key);

  // MiniMax H3: the conditioner, the keyframes' encoders, both decoders.
  const std::string h3e = "/dt/qwen_3_vl_32b_i8x.ckpt";
  const std::string h3v = "/dt/minimax_h3_vae_f16.ckpt";
  JobSpec f = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  f.params = {{"prompt", "she opens the umbrella"}, {"width", 832},
              {"height", 480}, {"frames", 39}, {"steps", 8}};
  f.model.encoder_weights = h3e;
  f.model.vae_weights = h3v;
  vp::RefImage first{"/closed.png", {1536, 1024}, false, true,
                     ContentHash::of("closed")};
  auto v = vp::build_video(f, first, {}, std::nullopt, &plain.c);
  REQUIRE_OK(v);
  CHECK(jget<std::string>(config_of(find_stage(v->spec,
                                               "diffusion-conditioner")),
                          "encoder_dir", "") == h3e);
  for (const char* id : {"first-latent", "vae-decode", "audio-vae-decode"}) {
    CHECK(jget<std::string>(config_of(find_stage(v->spec, id)), "vae_dir",
                            "") == h3v);
  }
  // Ref2VA's reference encoder: both.
  JobSpec r = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  r.params = {{"prompt", "<Picture 1> waves"}, {"width", 832},
              {"height", 480}, {"frames", 39}, {"steps", 8}};
  r.model.encoder_weights = h3e;
  r.model.vae_weights = h3v;
  std::vector<vp::RefMedia> refs(1);
  refs[0].path = "/p/cat.png";
  refs[0].kind = "image";
  refs[0].hash = ContentHash::of("cat");
  auto rv = vp::build_video(r, std::nullopt, refs, std::nullopt, &plain.c);
  REQUIRE_OK(rv);
  const Json rc = config_of(find_stage(rv->spec, "video-ref-encoder"));
  CHECK(jget<std::string>(rc, "encoder_dir", "") == h3e);
  CHECK(jget<std::string>(rc, "vae_dir", "") == h3v);
}

// A clip's encoders, kept as a picture's: H3's prompt reader (its 32B
// conditioner), the pictures it opens and ends on (each a VAE latent),
// and Ref2VA's reference encoder -- its three outputs -- the clip a
// continuation is matched to still read for its seam.
TEST(graph_builder, a_clips_encoders_are_kept)
{
  JobSpec f = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  f.params = {{"prompt", "she opens the umbrella"}, {"width", 832},
              {"height", 480}, {"frames", 124}, {"steps", 8}};
  vp::RefImage first{"/closed.png", {1536, 1024}, false, true,
                     ContentHash::of("closed")};
  vp::RefImage last{"/open.png", {1024, 1536}, false, true,
                    ContentHash::of("open")};
  FakeCache fc;
  auto miss = vp::build_video(f, first, {}, last, &fc.c);
  REQUIRE_OK(miss);
  const auto* cond = io_of(*miss, "conditioning");
  const auto* k0 = io_of(*miss, "keyframe", 0);
  const auto* k1 = io_of(*miss, "keyframe", 1);
  REQUIRE(cond && k0 && k1);
  CHECK(k0->ports[0].stage == "first-latent-tap");
  CHECK(src_of(find_stage(miss->spec, "first-latent-tap"), 0) ==
        "first-latent");
  CHECK(k0->key != k1->key);
  for (const auto* io : {cond, k0, k1}) {
    fc.held.insert(io->key);
  }
  auto hit = vp::build_video(f, first, {}, last, &fc.c);
  REQUIRE_OK(hit);
  CHECK(!find_stage(hit->spec, "diffusion-conditioner"));
  CHECK(!find_stage(hit->spec, "text-prompt"));
  CHECK(!find_stage(hit->spec, "first") && !find_stage(hit->spec, "last"));
  CHECK(hit->references.empty());
  const Json* gen = find_stage(hit->spec, "generate-video");
  CHECK(src_of(gen, 0) == vp::kKeptConditioning);
  CHECK(src_of(gen, 5) == "first-latent-kept");
  CHECK(src_of(gen, 6) == "last-latent-kept");

  JobSpec r = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  r.params = {{"prompt", "[video continuation + audio reference] ..."},
              {"width", 832}, {"height", 480}, {"frames", 124},
              {"fps", 24.0}, {"steps", 8}, {"seed", 7}};
  std::vector<vp::RefMedia> refs(2);
  refs[0].path = "/p/guide.mov";
  refs[0].kind = "video";
  refs[0].list = false;
  refs[0].audio = true;
  refs[0].continues = true;
  refs[0].width = 832;
  refs[0].height = 480;
  refs[0].count = 56;
  refs[0].hash = ContentHash::of("guide");
  refs[1].path = "/p/cat.png";
  refs[1].kind = "image";
  refs[1].hash = ContentHash::of("cat");
  auto rm = vp::build_video(r, std::nullopt, refs, std::nullopt, &fc.c);
  REQUIRE_OK(rm);
  const auto* io = io_of(*rm, "references");
  REQUIRE(io && !io->fed);
  REQUIRE(io->ports.size() == 3);
  for (int k = 0; k < 3; ++k) {
    const Json* t = find_stage(rm->spec, io->ports[k].stage);
    CHECK(src_of(t, 0) == "video-ref-encoder" && oport_of(t, 0) == k);
  }
  // Another seed and steps: the same references; another tail: not.
  JobSpec r2 = r;
  r2.params["seed"] = 9;
  auto same = vp::build_video(r2, std::nullopt, refs, std::nullopt, &fc.c);
  CHECK(io_of(*same, "references")->key == io->key);
  auto tail = refs;
  tail[0].count = 73;
  auto longer = vp::build_video(r, std::nullopt, tail, std::nullopt, &fc.c);
  CHECK(io_of(*longer, "references")->key != io->key);

  fc.held.insert(io->key);
  auto rh = vp::build_video(r, std::nullopt, refs, std::nullopt, &fc.c);
  REQUIRE_OK(rh);
  CHECK(!find_stage(rh->spec, "video-ref-encoder"));
  CHECK(!find_stage(rh->spec, "text-prompt"));
  const Json* rg = find_stage(rh->spec, "generate-video");
  CHECK(src_of(rg, 0) == "references-kept-conditioning");
  CHECK(src_of(rg, 7) == "references-kept-ref_video");
  CHECK(src_of(rg, 8) == "references-kept-ref_audio");
  // The seam still has its clip; the clip's sound, for the encoder only,
  // is not read.
  CHECK(src_of(find_stage(rh->spec, "seam"), 1) == "ref1");
  CHECK(find_stage(rh->spec, "ref1-read"));
  CHECK(!find_stage(rh->spec, "ref2-read"));
}

// Pika H3 Flex (vpipe 24246ed1): its adapter on the config stage as any
// LoRA (vpipe reads its manifest beside it) and, as its release's graphs
// have it, the keyframes SHOWN to the prompt encoder too -- its ports 3
// and 4 -- each picture fed once for both readers; kept, the
// conditioning is keyed by the pictures it was shown.
TEST(graph_builder, pika_h3_flex_shows_its_keyframes)
{
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Picture 1> opens the umbrella"},
              {"width", 832}, {"height", 480}, {"frames", 124},
              {"steps", 6},
              {"tuning", {{"pika_flex", true}, {"video_shift", 12},
                          {"audio_shift", 3}}}};
  j.model.lora = "/m/Pika-Labs/Pika-H3-Flex/fl2va/adapter.safetensors";
  vp::RefImage first{"/closed.png", {1536, 1024}, false, true,
                     ContentHash::of("closed")};
  vp::RefImage last{"/open.png", {1024, 1536}, false, true,
                    ContentHash::of("open")};
  auto g = vp::build_video(j, first, {}, last);
  REQUIRE_OK(g);
  const Json* cond = find_stage(g->spec, "diffusion-conditioner");
  REQUIRE(cond);
  REQUIRE((*cond)["iports"].size() == 5);
  CHECK(src_of(cond, 0) == "text-prompt");
  CHECK(src_of(cond, 2) == "model-select");
  CHECK(src_of(cond, 3) == "first-fit" && src_of(cond, 4) == "last-fit");
  CHECK(src_of(find_stage(g->spec, "first-latent"), 0) == "first-fit");
  CHECK(src_of(find_stage(g->spec, "last-latent"), 0) == "last-fit");
  REQUIRE(g->references.size() == 2);
  CHECK(g->references[0].stage == "first");
  CHECK(g->references[1].stage == "last");
  int fits = 0;
  for (const Json& st : g->spec["stages"]) {
    fits += jget<std::string>(st, "id", "") == "first-fit";
  }
  CHECK(fits == 1);
  const Json cfg = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(cfg, "lora", "") == j.model.lora.string());
  CHECK(jget(cfg, "lora_scale", 0.0) == 1.0);
  // Opening alone: nothing on port 4.
  auto one = vp::build_video(j, first);
  REQUIRE_OK(one);
  const Json* c1 = find_stage(one->spec, "diffusion-conditioner");
  CHECK(src_of(c1, 3) == "first-fit" && src_of(c1, 4).empty());
  // Without it, the words alone.
  JobSpec plain = j;
  plain.params["tuning"] = {{"pika_flex", false}};
  auto p = vp::build_video(plain, first, {}, last);
  REQUIRE_OK(p);
  CHECK((*find_stage(p->spec, "diffusion-conditioner"))["iports"].size() ==
        3);
  // Kept: the conditioning keyed by the pictures it was shown.
  FakeCache fc;
  auto a = vp::build_video(j, first, {}, last, &fc.c);
  auto b = vp::build_video(plain, first, {}, last, &fc.c);
  vp::RefImage other = last;
  other.hash = ContentHash::of("other");
  auto o = vp::build_video(j, first, {}, other, &fc.c);
  REQUIRE_OK(a);
  REQUIRE_OK(b);
  REQUIRE_OK(o);
  const auto* ka = io_of(*a, "conditioning");
  const auto* kb = io_of(*b, "conditioning");
  const auto* ko = io_of(*o, "conditioning");
  REQUIRE(ka && kb && ko);
  CHECK(ka->key != kb->key && ka->key != ko->key);
  // Its latents kept and not its conditioning: the pictures still fed,
  // for the encoder alone.
  fc.held.insert(io_of(*a, "keyframe", 0)->key);
  fc.held.insert(io_of(*a, "keyframe", 1)->key);
  auto d = vp::build_video(j, first, {}, last, &fc.c);
  REQUIRE_OK(d);
  CHECK(src_of(find_stage(d->spec, "diffusion-conditioner"), 3) ==
        "first-fit");
  CHECK(src_of(find_stage(d->spec, "generate-video"), 5) ==
        "first-latent-kept");
  CHECK(!find_stage(d->spec, "first-latent"));
  CHECK(d->references.size() == 2);
  // All kept: nothing read.
  fc.held.insert(ka->key);
  auto e = vp::build_video(j, first, {}, last, &fc.c);
  REQUIRE_OK(e);
  CHECK(!find_stage(e->spec, "diffusion-conditioner"));
  CHECK(e->references.empty());
}

// A kept encoding's file: every port's tensors -- bf16, a strided view
// made contiguous, a list, one of no bytes -- and their sidebands, read
// back as written; a file cut short or of another kind refused.
TEST(graph_builder, a_kept_encoding_is_written_and_read)
{
  const fs::path dir = test::temp_dir("kept-enc");
  std::vector<std::uint8_t> six(12);
  for (std::size_t i = 0; i < six.size(); ++i) {
    six[i] = static_cast<std::uint8_t>(i + 1);
  }
  vp::Kept k;
  k.ports.push_back({"conditioning", false,
                     {make_owned_tensor(Tensor::DType::BF16, {2, 3}, six,
                                        Json::object())},
                     {std::string("\x01\x02\x00sb", 5)}, {false}, ""});
  // [2, 2] of a [2, 3] u8: rows 3 apart.
  auto store = std::make_shared<std::vector<std::uint8_t>>(
      std::vector<std::uint8_t>{1, 2, 99, 3, 4, 99});
  auto view = std::make_shared<Tensor>();
  view->dtype = Tensor::DType::U8;
  view->shape = {2, 2};
  view->strides = {3, 1};
  view->data = store->data();
  view->byte_size = store->size();
  view->owner = store;
  std::vector<std::uint8_t> f8(8, 7);
  k.ports.push_back({"latents", true,
                     {view, make_owned_tensor(Tensor::DType::F32, {1, 2}, f8,
                                              Json::object())},
                     {"", "item"}, {true, false}, "list"});
  auto none = std::make_shared<Tensor>();
  none->dtype = Tensor::DType::F32;
  none->shape = {0, 96};
  k.ports.push_back({"ref_video", false, {none}, {""}, {false}, ""});
  const fs::path file = dir / "k.enc";
  REQUIRE_OK(vp::write_kept(file, k));
  auto back = vp::read_kept(file);
  REQUIRE_OK(back);
  REQUIRE(back->ports.size() == 3);
  const auto& c = back->ports[0];
  CHECK(c.name == "conditioning" && !c.list);
  REQUIRE(c.tensors.size() == 1);
  CHECK(c.tensors[0]->dtype == Tensor::DType::BF16);
  CHECK(c.tensors[0]->shape == (std::vector<std::int64_t>{2, 3}));
  CHECK(std::memcmp(c.tensors[0]->data, six.data(), 12) == 0);
  CHECK(c.sidebands[0] == std::string("\x01\x02\x00sb", 5));
  CHECK(c.shared == (std::vector<bool>{false}));
  const auto& l = back->ports[1];
  CHECK(l.list && l.list_sideband == "list");
  REQUIRE(l.tensors.size() == 2);
  CHECK(l.tensors[0]->byte_size == 4);
  CHECK(l.tensors[0]->data[0] == 1 && l.tensors[0]->data[1] == 2 &&
        l.tensors[0]->data[2] == 3 && l.tensors[0]->data[3] == 4);
  CHECK(l.sidebands[0].empty() && l.sidebands[1] == "item");
  CHECK(l.shared == (std::vector<bool>{true, false}));
  CHECK(l.tensors[1]->shape == (std::vector<std::int64_t>{1, 2}));
  const auto& z = back->ports[2];
  CHECK(z.tensors[0]->shape == (std::vector<std::int64_t>{0, 96}));
  CHECK(z.tensors[0]->byte_size == 0);
  CHECK(back->bytes() == 12 + 4 + 8);

  // Cut short, or not one at all.
  const auto size = fs::file_size(file);
  fs::resize_file(file, size - 3);
  CHECK(vp::read_kept(file).code() == Code::Corrupt);
  {
    std::ofstream o(file, std::ios::binary | std::ios::trunc);
    o << "not a kept encoding at all";
  }
  CHECK(vp::read_kept(file).code() == Code::Corrupt);
  CHECK(vp::read_kept(dir / "absent").code() == Code::NotFound);
}

// The model's files as they are: the same stamp until a file's size or
// time changes; a Finder's .DS_Store is not the model; no folder, none.
TEST(graph_builder, a_models_stamp_follows_its_files)
{
  const fs::path dir = test::temp_dir("stamp");
  fs::create_directories(dir / "text_encoder");
  {
    std::ofstream(dir / "model.safetensors") << "0123456789";
    std::ofstream(dir / "text_encoder" / "config.json") << "{}";
  }
  const std::string a = vp::model_stamp(dir);
  CHECK(a.size() == 64);
  std::ofstream(dir / ".DS_Store") << "finder";
  CHECK(vp::model_stamp(dir) == a);
  std::ofstream(dir / "model.safetensors", std::ios::app) << "more";
  CHECK(vp::model_stamp(dir) != a);
  CHECK(vp::model_stamp(dir / "absent").empty());
}

// The CODEC's int8 (Favor's `vae_i8_gemm`, `vae_i8_gemm_tier`) goes on
// the stages that run the codec as their own `i8_gemm` and tier -- the
// decode, and an edit's pictures' encode -- and not on the DiT's stage;
// off, the graph is as it was. An int8-made latent is kept apart.
TEST(graph_builder, the_codecs_int8_goes_on_its_vae_stages)
{
  std::vector<vp::RefImage> pics = {
      {"/base.png", {1024, 768}, false, true, ContentHash::of("base")}};
  FakeCache cache;
  auto edit = [&](const Json& tuning) {
    JobSpec e = job_for("qwen-image-2.1", kOpEditImage);
    e.params["tuning"] = tuning;
    return vp::build_image_edit(e, pics, &cache.c);
  };
  auto on = edit({{"vae_i8_gemm", true}, {"vae_i8_gemm_tier", "fast"}});
  REQUIRE_OK(on);
  for (const char* id : {"vae-decode", vp::kRefLatents}) {
    const Json c = config_of(find_stage(on->spec, id));
    CHECK(jget(c, "i8_gemm", false));
    CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "fast");
  }
  const Json gen = config_of(find_stage(on->spec, "generate-image"));
  CHECK(!gen.contains("i8_gemm") && !gen.contains("i8_gemm_tier"));
  CHECK(jget<std::string>(config_of(find_stage(on->spec, "vae-decode")),
                          "dtype", "") == "f16");
  // Accurate: the switch alone, vpipe's default tier.
  auto acc = edit({{"vae_i8_gemm", true}, {"vae_i8_gemm_tier", "accurate"}});
  REQUIRE_OK(acc);
  const Json ac = config_of(find_stage(acc->spec, "vae-decode"));
  CHECK(jget(ac, "i8_gemm", false) && !ac.contains("i8_gemm_tier"));
  // Off: neither key, and the DiT's own int8 stays the DiT's.
  auto off = edit({{"vae_i8_gemm", false}, {"vae_i8_gemm_tier", "fast"},
                   {"i8_gemm", true}});
  REQUIRE_OK(off);
  for (const char* id : {"vae-decode", vp::kRefLatents}) {
    const Json c = config_of(find_stage(off->spec, id));
    CHECK(!c.contains("i8_gemm") && !c.contains("i8_gemm_tier"));
  }
  CHECK(jget(config_of(find_stage(off->spec, "generate-image")), "i8_gemm",
             false));
  // The latents keyed by it; the conditioning, which the codec never
  // touches, not.
  auto plain = edit(Json::object());
  REQUIRE_OK(plain);
  CHECK(io_of(*on, "latents")->key != io_of(*plain, "latents")->key);
  CHECK(io_of(*acc, "latents")->key != io_of(*on, "latents")->key);
  CHECK(io_of(*off, "latents")->key == io_of(*plain, "latents")->key);
  CHECK(io_of(*on, "conditioning")->key ==
        io_of(*plain, "conditioning")->key);
}

// ...and the 2D AutoencoderKL FLUX.2 shares with FLUX.3, Z-Image,
// MOSS-Image and Fibo 2.0 (vpipe eeec3c5c): each takes the switch and its
// tier on its decode (an edit's encode too), and Fast runs it at Fast on
// a Mac with matrix cores.
TEST(graph_builder, the_flux2_vaes_take_the_codecs_int8)
{
  const Json on = {{"vae_i8_gemm", true}, {"vae_i8_gemm_tier", "fast"}};
  for (const char* id : {"flux2-klein-9b", "flux3-klein", "z-image-turbo",
                         "moss-image-sft", "moss-image-base"}) {
    JobSpec j = job_for(id, kOpGenerateImage);
    j.params["tuning"] = on;
    auto g = vp::build_text_to_image(j);
    REQUIRE_OK(g);
    const Json c = config_of(find_stage(g->spec, "vae-decode"));
    CHECK(jget(c, "i8_gemm", false));
    CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "fast");
  }
  std::vector<vp::RefImage> pics = {{"/base.png", {1024, 768}, false, true}};
  for (const char* id : {"flux2-klein-9b", "flux3-klein",
                         "fibo2-edit-turbo"}) {
    JobSpec j = job_for(id, kOpEditImage);
    j.params["tuning"] = on;
    auto e = vp::build_image_edit(j, pics);
    REQUIRE_OK(e);
    for (const char* st : {"vae-decode", vp::kRefLatents}) {
      CHECK(jget(config_of(find_stage(e->spec, st)), "i8_gemm", false));
    }
  }
}

// MOSS-IMAGE (vpipe 3b34e70a): text to image through generate-image, its
// config stage taking the guidance and the shift Custom sets (it has no
// scheduler-select), and its CFG run against the NEGATIVE the conditioner
// emits on its second output -- the empty prompt's; unwired, vpipe runs
// it without guidance. Kept, the conditioning is both outputs, tapped and
// fed together.
TEST(graph_builder, moss_image_runs_its_cfg_against_the_conditioners_negative)
{
  auto job = job_for("moss-image-sft", kOpGenerateImage);
  REQUIRE(job.model.family == "moss-image");
  job.params["tuning"] = {{"guidance_scale", 4.5}, {"shift", 6.0}};
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  CHECK(!find_stage(g->spec, "scheduler-select"));
  const Json* cfg = find_stage(g->spec, "moss-image-model-config");
  REQUIRE(cfg);
  CHECK(jget(config_of(cfg), "guidance_scale", 0.0) == 4.5);
  CHECK(jget(config_of(cfg), "shift", 0.0) == 6.0);
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(src_of(gen, 0) == "diffusion-conditioner" && oport_of(gen, 0) == 0);
  CHECK(src_of(gen, 1) == "diffusion-conditioner" && oport_of(gen, 1) == 1);
  CHECK(src_of(gen, 7) == "moss-image-model-config");
  CHECK(!config_of(gen).contains("guidance_scale"));
  // Another family's negative stays unwired.
  auto krea = vp::build_text_to_image(job_for("krea2-turbo",
                                              kOpGenerateImage));
  REQUIRE_OK(krea);
  CHECK(src_of(find_stage(krea->spec, "generate-image"), 1).empty());
  // Kept: both outputs tapped; then fed, the conditioner left out.
  FakeCache fc;
  auto t = vp::build_text_to_image(job, &fc.c);
  REQUIRE_OK(t);
  const auto* io = io_of(*t, "conditioning");
  REQUIRE(io);
  CHECK(!io->fed);
  REQUIRE(io->ports.size() == 2);
  CHECK(io->ports[1].name == "negative");
  const Json* tap = find_stage(t->spec, vp::kNegativeTap);
  REQUIRE(tap);
  CHECK(src_of(tap, 0) == "diffusion-conditioner" && oport_of(tap, 0) == 1);
  fc.held.insert(io->key);
  auto f = vp::build_text_to_image(job, &fc.c);
  REQUIRE_OK(f);
  CHECK(!find_stage(f->spec, "diffusion-conditioner"));
  const Json* fgen = find_stage(f->spec, "generate-image");
  REQUIRE(fgen);
  CHECK(src_of(fgen, 0) == vp::kKeptConditioning);
  CHECK(src_of(fgen, 1) == vp::kKeptNegative);
  const auto* fio = io_of(*f, "conditioning");
  REQUIRE(fio);
  CHECK(fio->fed);
  CHECK(fio->ports.size() == 2);
}

// REPRODUCIBILITY (Settings › General, DESIGN §10a): a job whose tuning
// says `autotune` false has every stage that builds a model told so --
// the conditioner, the generating stage, the VAE -- and nothing else; its
// locked share reaches the generating stage with the feed-forward on. A
// job without them has the graph it always had.
TEST(graph_builder, an_untuned_job_tells_every_model_stage)
{
  auto job = job_for("qwen-image-2.1", kOpGenerateImage);
  auto plain = vp::build_text_to_image(job);
  REQUIRE_OK(plain);
  vp::untune_stages(job, plain->spec);
  for (const auto& st : plain->spec["stages"]) {
    CHECK(!jget(st, "config", Json::object()).contains("autotune"));
    CHECK(!jget(st, "config", Json::object()).contains("ane_rows"));
  }
  job.params["tuning"] = {{"autotune", false}, {"ane_ffn", true},
                          {"ane_rows", 0.47}};
  auto g = vp::build_text_to_image(job);
  REQUIRE_OK(g);
  vp::untune_stages(job, g->spec);
  int told = 0;
  for (const auto& st : g->spec["stages"]) {
    const auto type = jget<std::string>(st, "type", "");
    const bool model = type == "generate-image" || type == "vae-decode" ||
                       type == "diffusion-conditioner";
    const Json cfg = jget(st, "config", Json::object());
    CHECK(cfg.contains("autotune") == model);
    if (model) {
      CHECK(cfg["autotune"] == false);
      ++told;
    }
  }
  CHECK(told == 3);
  const Json* gen = find_stage(g->spec, "generate-image");
  REQUIRE(gen);
  CHECK(jget(config_of(gen), "ane_rows", 0.0) == 0.47);
  // A share without the feed-forward says nothing to vpipe: not sent.
  job.params["tuning"] = {{"ane_rows", 0.47}};
  auto no_ane = vp::build_text_to_image(job);
  REQUIRE_OK(no_ane);
  const Json* gen2 = find_stage(no_ane->spec, "generate-image");
  REQUIRE(gen2);
  CHECK(!config_of(gen2).contains("ane_rows"));
}

// A RefMod's members as Ref2VA references (DESIGN §4s): a picture's or a
// clip's latent DECODED on a port for the vision tower -- vae-decode's
// clip for a clip, its frame for a picture -- then the latent itself on
// the next port, attached (the VAE skipped); a sound's latent a port of
// its own, unattached. All kept whole; a file read by its list as ever.
TEST(graph_builder, a_refmods_members_are_decoded_and_carried)
{
  JobSpec j = job_for("minimax-h3-ref2va", kOpGenerateVideo);
  j.params = {{"prompt", "<Picture 1> waves at <Video 1>"},
              {"width", 640}, {"height", 352}, {"frames", 39},
              {"fps", 24.0}, {"steps", 4}, {"seed", 7}};
  std::vector<vp::RefMedia> refs(4);
  refs[0].path = "/p/cat.png";
  refs[0].kind = "image";
  const auto member = [](vp::RefMedia& r, const char* kind, int i) {
    r.path = "/p/hero.safetensors";
    r.kind = kind;
    r.list = false;
    r.refmod = true;
    r.whole = true;
    r.latent.path = std::format("/t/refmod1-{}.vpt", i);
    r.latent.hash = ContentHash::of(std::format("hero:{}", i));
  };
  member(refs[1], "video", 0);
  member(refs[2], "image", 1);
  member(refs[3], "audio", 2);
  auto g = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(g);
  const Json* enc = find_stage(g->spec, "video-ref-encoder");
  REQUIRE(enc);
  const Json ec = config_of(enc);
  CHECK((ec["references"] == Json::array({"/p/cat.png"})));
  // The clip member: decoded, its clip on port 2; its latent on 3.
  CHECK(src_of(enc, 2) == "ref1" && oport_of(enc, 2) == 1);
  const Json* dec = find_stage(g->spec, "ref1");
  REQUIRE(dec);
  CHECK(jget<std::string>(*dec, "type", "") == "vae-decode");
  CHECK(src_of(dec, 0) == "ref1-latent" && src_of(dec, 1) == "model-select");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "ref1-latent")),
                          "path", "") == "/t/refmod1-0.vpt");
  CHECK(src_of(enc, 3) == "ref2");
  const Json lat = config_of(find_stage(g->spec, "ref2"));
  CHECK(jget<std::string>(lat, "path", "") == "/t/refmod1-0.vpt");
  CHECK(jget(lat["sideband"], "latent", false) &&
        jget(lat["sideband"], "attach", false));
  // The picture member: its one frame (oport 0); its latent attached.
  CHECK(src_of(enc, 4) == "ref3" && oport_of(enc, 4) == 0);
  CHECK(src_of(enc, 5) == "ref4");
  // The sound member: its latent alone, not attached.
  CHECK(src_of(enc, 6) == "ref5");
  const Json snd = config_of(find_stage(g->spec, "ref5"));
  CHECK(jget<std::string>(snd, "path", "") == "/t/refmod1-2.vpt");
  CHECK(jget(snd["sideband"], "latent", false) &&
        !jget(snd["sideband"], "attach", true));
  // Each member a reference read whole: 2, 3 and 4 after the picture.
  CHECK((ec["whole_references"] == Json::array({2, 3, 4})));
  // Too many ports: refused by name.
  std::vector<vp::RefMedia> many(4);
  for (int i = 0; i < 4; ++i) {
    member(many[static_cast<std::size_t>(i)], "video", i);
  }
  CHECK(!vp::build_video(j, std::nullopt, many).ok());

  // Given to the video model ALONE (ComfyUI's Apply): each member its
  // latent on one port, not presented -- nothing decoded, a picture's a
  // still -- so four fit where four decoded did not.
  for (auto& r : refs) {
    r.alone = r.refmod;
  }
  auto a = vp::build_video(j, std::nullopt, refs);
  REQUIRE_OK(a);
  const Json* aenc = find_stage(a->spec, "video-ref-encoder");
  REQUIRE(aenc);
  CHECK(!find_stage(a->spec, "ref1-latent"));
  for (int i = 0; i < 3; ++i) {
    const std::string id = std::format("ref{}", i + 1);
    CHECK(src_of(aenc, 2 + i) == id);
    const Json* st = find_stage(a->spec, id);
    REQUIRE(st);
    CHECK(jget<std::string>(*st, "type", "") == "load-tensor");
    const Json sb = config_of(st)["sideband"];
    CHECK(jget(sb, "latent", false) && !jget(sb, "present", true));
    CHECK(!sb.contains("attach"));
    CHECK(jget(sb, "image", false) == (i == 1));
  }
  CHECK((config_of(aenc)["whole_references"] == Json::array({2, 3, 4})));
  for (auto& r : many) {
    r.alone = true;
  }
  CHECK(vp::build_video(j, std::nullopt, many).ok());
}

// A RefMod MADE (DESIGN §4s): each source fitted as the job says and
// through H3's VAEs -- a picture stretched, a clip's frames every `step`th
// from `first` and stacked, a sound at 32 kHz stereo -- each latent saved
// for the engine, in the row's order.
TEST(graph_builder, a_refmod_is_made_of_its_sources)
{
  JobSpec j = job_for("minimax-h3-ref2va", "make-refmod");
  j.output_dir = "/t";
  j.inputs = {{"picture", "/p/cat.png", {}, {}},
              {"clip", "/p/clip.mp4", {}, {}},
              {"sound", "/p/voice.wav", {}, {}}};
  j.params = {{"sources",
               Json::array({{{"width", 1024}, {"height", 768},
                             {"fit", "crop"}},
                            {{"width", 1024}, {"height", 768},
                             {"fit", "crop"}, {"first", 0}, {"step", 3},
                             {"count", 22}},
                            {{"duration_s", 12.5}}})}};
  auto g = vp::build_make_refmod(j);
  REQUIRE_OK(g);
  CHECK(g->output == "/t/" + j.id.str() + ".safetensors");
  REQUIRE(g->refmod_parts.size() == 3);
  CHECK(g->refmod_parts[0].visual && !g->refmod_parts[0].video);
  CHECK(g->refmod_parts[1].visual && g->refmod_parts[1].video);
  CHECK(!g->refmod_parts[2].visual);
  // The picture: covered and cropped onto the canvas, encoded, saved.
  const Json fit = config_of(find_stage(g->spec, "src0-fit"));
  CHECK(jget(fit, "width", 0) == 1024 && jget(fit, "height", 0) == 768);
  CHECK(jget<std::string>(fit, "fit", "") == "crop");
  const Json* enc = find_stage(g->spec, "src0");
  REQUIRE(enc);
  CHECK(jget<std::string>(*enc, "type", "") == "vae-encode");
  CHECK(src_of(enc, 0) == "src0-fit" && src_of(enc, 1) == "model-select");
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "src0-save")),
                          "path", "") ==
        "/t/" + j.id.str() + "-refmod0.vpt");
  // The clip: 22 frames every third from 0, stacked into one clip.
  const Json span = config_of(find_stage(g->spec, "src1-span"));
  CHECK(jget(span, "start", -1) == 0 && jget(span, "step", 0) == 3 &&
        jget(span, "end", 0) == 64);
  CHECK(src_of(find_stage(g->spec, "src1"), 0) == "src1-clip");
  // The sound: its 12.5 s through the audio VAE.
  CHECK(std::abs(jget(config_of(find_stage(g->spec, "src2-read")),
                      "duration_s", 0.0) - 12.5) < 1e-9);
  CHECK(jget(config_of(find_stage(g->spec, "src2-pcm")),
             "output_sample_rate", 0) == 32000);
  CHECK(jget<std::string>(*find_stage(g->spec, "src2"), "type", "") ==
        "audio-vae-encode");
}


// A chat on a model of its own, as its makers send it (MiniMax-H3-Image-
// PE's request): its system message and the words as text-chat's
// conversation beat, thinking on and asked for at its effort, its own
// sampler. A plain chat stays the words alone.
TEST(graph_builder, a_chat_takes_its_makers_system_message_and_thinking)
{
  JobSpec chat;
  chat.id = JobId::make();
  chat.op = std::string(kOpChat);
  chat.model.dir = "/m/pe";
  chat.params = {{"text", "Rules. input_text: a fox"},
                 {"system", "Reason first."},
                 {"disable_thinking", false},
                 {"reasoning_effort", "xhigh"},
                 {"max_new_tokens", 4096},
                 {"sampling", {{"temperature", 1.0}, {"top_p", 0.95},
                               {"top_k", 20}}}};
  auto g = vp::build_chat(chat);
  REQUIRE_OK(g);
  const Json tp = config_of(find_stage(g->spec, "text-prompt"));
  const Json msgs = jget(jget(tp, "value", Json::object()), "messages",
                         Json::array());
  REQUIRE(msgs.size() == 2);
  CHECK(jget<std::string>(msgs[0], "role", "") == "system");
  CHECK(jget<std::string>(msgs[0], "content", "") == "Reason first.");
  CHECK(jget<std::string>(msgs[1], "role", "") == "user");
  CHECK(jget<std::string>(msgs[1], "content", "") ==
        "Rules. input_text: a fox");
  CHECK(!tp.contains("text"));
  const Json cc = config_of(find_stage(g->spec, "text-chat"));
  CHECK(!jget(cc, "disable_thinking", true));
  CHECK(jget<std::string>(cc, "reasoning_effort", "") == "xhigh");
  CHECK(jget(cc, "max_new_tokens", 0) == 4096);
  CHECK(jget(config_of(find_stage(g->spec, "sampler")), "temperature",
             0.0) == 1.0);
  // Thinking off: no effort asked for; no system: the words.
  chat.params["disable_thinking"] = true;
  chat.params.erase("system");
  g = vp::build_chat(chat);
  REQUIRE_OK(g);
  CHECK(!config_of(find_stage(g->spec, "text-chat"))
             .contains("reasoning_effort"));
  CHECK(jget<std::string>(config_of(find_stage(g->spec, "text-prompt")),
                          "text", "") == "Rules. input_text: a fox");
}

// A BATCH: one generate-image making its pictures together (one mosaic
// previewing them, the stage taking stop_images), each at the next seed,
// save-image numbering them -- one output a picture. One picture: none of
// it.
TEST(graph_builder, a_batch_of_pictures_is_made_together)
{
  JobSpec p = job_for("krea2-turbo", kOpGenerateImage);
  p.params = {{"prompt", "a kite"}, {"width", 512}, {"height", 512},
              {"steps", 8}, {"seed", 7}, {"batch_size", 4}};
  auto g = vp::build_text_to_image(p);
  REQUIRE_OK(g);
  const Json c = config_of(find_stage(g->spec, "generate-image"));
  CHECK(jget(c, "batch_size", 0) == 4);
  CHECK(jget<std::string>(c, "batch_mode", "") == "parallel");
  CHECK(jget<std::string>(c, "seed_sequence", "") == "increment");
  CHECK(jget(c, "seed", 0) == 7);
  CHECK(g->command_stage == "generate-image");
  REQUIRE(g->batch_files.size() == 4);
  const auto path = jget<std::string>(
      config_of(find_stage(g->spec, "save-image")), "path", "");
  CHECK(path.find("-%d") != std::string::npos);
  CHECK(g->batch_files[2].filename().string().find("-2.") !=
        std::string::npos);

  p.params["batch_size"] = 1;
  auto one = vp::build_text_to_image(p);
  REQUIRE_OK(one);
  CHECK(!config_of(find_stage(one->spec, "generate-image"))
             .contains("batch_size"));
  CHECK(one->batch_files.empty() && one->command_stage.empty());
}

// A MiniMax H3 partition's PARTS outside its folder (ModelRef::parts):
// each stage reading the model -- by its own `hf_dir`, or wired to its
// model-select -- given `<part>_dir`; another model's stages (a fast
// decoder, a picture's) and the stages that read none, not. A job whose
// parts are its folder's: the graph as it was.
TEST(graph_builder, an_h3_partitions_parts_apart_reach_its_stages)
{
  const auto stage_ = [](const char* id, const char* type, Json iports,
                         Json config) {
    return Json{{"id", id}, {"type", type}, {"iports", std::move(iports)},
                {"config", std::move(config)}};
  };
  const auto port_ = [](const char* src) {
    return Json{{"src", src}, {"oport", 0}};
  };
  const Json graph = {
      {"stages",
       Json::array(
           {stage_("model-select", "model-select", Json::array(),
                   {{"hf_dir", "/m/Ref2VA"}}),
            stage_("text-prompt", "text-prompt", Json::array(),
                   {{"text", "a fox"}}),
            stage_("cond", "video-ref-encoder",
                   Json::array({port_("text-prompt"),
                                port_("model-select")}),
                   Json::object()),
            stage_("gen", "generate-video",
                   Json::array({port_("cond"), Json(), port_("model-select")}),
                   Json::object()),
            stage_("audio", "audio-vae-decode", Json::array({port_("gen")}),
                   {{"hf_dir", "/m/Ref2VA/"}}),
            stage_("fast", "vae-decode", Json::array({port_("gen")}),
                   {{"hf_dir", "/m/fast-vae"}})})}};
  engine::JobSpec job;
  job.model.dir = "/m/Ref2VA";
  Json same = graph;
  vp::lay_parts_apart(job, same);
  CHECK(same == graph);

  job.model.parts = {{"text_encoder", "/v/text_encoder"},
                     {"video_vae", "/x/FL2VA/video_vae"},
                     {"audio_vae", "/c/vae/audio.safetensors"}};
  job.model.parts_for = {"/m/Ref2VA"};
  Json g = graph;
  vp::lay_parts_apart(job, g);
  const auto cfg = [&](const char* id) {
    for (const auto& st : g["stages"]) {
      if (st["id"] == id) {
        return st["config"];
      }
    }
    return Json();
  };
  for (const char* id : {"cond", "gen", "audio"}) {
    CHECK(jget<std::string>(cfg(id), "text_encoder_dir", "") ==
          "/v/text_encoder");
    CHECK(jget<std::string>(cfg(id), "video_vae_dir", "") ==
          "/x/FL2VA/video_vae");
    CHECK(jget<std::string>(cfg(id), "audio_vae_dir", "") ==
          "/c/vae/audio.safetensors");
  }
  for (const char* id : {"fast", "text-prompt", "model-select"}) {
    CHECK(!cfg(id).contains("text_encoder_dir"));
  }
}

// VIDU S3 (DESIGN §4y): one vidu-s3-generate stage -- the task's folder,
// the supplements found apart, the area preset, Favor's tiers -- its
// frames into the intermediate at 24 fps; Avatar's soundtrack the
// stage's own, Editing's the clip's.
TEST(graph_builder, vidu_s3_avatar_and_editing_are_one_stage)
{
  JobSpec j = job_for("vidu-s3-avatar-pro", kOpGenerateVideo);
  j.model.dir = "/m/GensPI/Vidu-S3/avatar-pro";
  j.model.parts = {{"text_encoder", "/m/google/t5gemma"},
                   {"video_vae", "/m/Wan-AI/Wan2.2-TI2V-5B/Wan2.2_VAE.pth"},
                   {"wav2vec", "/m/facebook/wav2vec2-base-960h"}};
  j.params = {{"prompt", "She speaks warmly to the camera."},
              {"resolution", "540p"}, {"seed", 7}, {"width", 1920},
              {"height", 1088},
              {"tuning", {{"sage_attn", true}, {"sage_pv8", true},
                          {"sol_attn", true}, {"sol_tau", 1.0},
                          {"i8_gemm", true}, {"i8_gemm_tier", "fast"},
                          {"refine_sol_attn", true},
                          {"refine_sol_tau", 1.5}}}};
  vp::ViduMedia a;
  a.image = "/in/portrait.png";
  a.audio = "/in/speech.wav";
  a.pictures = {"/in/hat.png"};
  a.duration = 3.0;
  auto g = vp::build_vidu(j, a);
  REQUIRE_OK(g);
  const Json* gen = find_stage(g->spec, "generate");
  REQUIRE(gen);
  CHECK(jget<std::string>(*gen, "type", "") == "vidu-s3-generate");
  const Json c = config_of(gen);
  CHECK(jget<std::string>(c, "hf_dir", "") ==
        "/m/GensPI/Vidu-S3/avatar-pro");
  CHECK(jget<std::string>(c, "text_encoder_dir", "") == "/m/google/t5gemma");
  CHECK(jget<std::string>(c, "video_vae", "").ends_with("Wan2.2_VAE.pth"));
  CHECK(jget<std::string>(c, "wav2vec_dir", "") ==
        "/m/facebook/wav2vec2-base-960h");
  CHECK(jget<std::string>(c, "image", "") == "/in/portrait.png");
  CHECK(jget<std::string>(c, "audio", "") == "/in/speech.wav");
  CHECK(jget(c, "duration", 0.0) == 3.0);
  CHECK(jget<std::string>(c, "resolution", "") == "540p");
  CHECK(jget<std::int64_t>(c, "seed", 0) == 7);
  CHECK(c["reference_timeline"][0]["images"][0] == "/in/hat.png");
  CHECK(jget(c, "sage_attn", false) && jget(c, "sage_pv8", false));
  CHECK(jget(c, "sol_attn", false) && jget(c, "sol_tau", 0.0) == 1.0);
  CHECK(jget<std::string>(c, "i8_gemm_tier", "") == "fast");
  CHECK(jget(c, "refine_sol_attn", false));
  CHECK(jget(c, "refine_sol_tau", 0.0) == 1.5);
  CHECK(!c.contains("watermark"));
  CHECK(!c.contains("video"));
  // No TAE given: no preview.
  CHECK(!c.contains("preview_vae"));
  CHECK(!find_stage(g->spec, "preview-sink"));
  const Json* save = find_stage(g->spec, "save-video");
  REQUIRE(save);
  CHECK(src_of(save, 0) == "generate");
  CHECK(jget(config_of(save), "fps", 0.0) == 24.0);
  const Json* sound = find_stage(g->spec, "save-audio");
  REQUIRE(sound);
  CHECK((*sound)["iports"][0]["oport"] == 1);
  CHECK(!g->audio_is_source);

  // Editing: the clip and its references, the clip's own sound kept.
  JobSpec e = job_for("vidu-s3-editing-pro", kOpGenerateVideo);
  e.model.dir = "/m/GensPI/Vidu-S3/editing-pro";
  e.params = {{"prompt", "Replace the jacket with the blazer."},
              {"resolution", "384"}, {"seed", 3}};
  vp::ViduMedia ed;
  ed.video = "/in/source.mov";
  ed.video_sound = true;
  ed.pictures = {"/in/blazer.png"};
  ed.duration = 2.0;
  auto eg = vp::build_vidu(e, ed);
  REQUIRE_OK(eg);
  const Json ec = config_of(find_stage(eg->spec, "generate"));
  CHECK(jget<std::string>(ec, "video", "") == "/in/source.mov");
  CHECK(ec["reference_images"][0] == "/in/blazer.png");
  CHECK(!ec.contains("image") && !ec.contains("audio") &&
        !ec.contains("wav2vec_dir"));
  CHECK(!find_stage(eg->spec, "save-audio"));
  CHECK(eg->audio_is_source);
  CHECK(eg->audio_part == "/in/source.mov");
  CHECK(eg->audio_duration == 2.0);
  // ...a clip of no sound: none joined.
  ed.video_sound = false;
  auto quiet = vp::build_vidu(e, ed);
  REQUIRE_OK(quiet);
  CHECK(quiet->audio_part.empty());
  // Its live preview: taew2_2 on the stage, port 2 into a sink -- and
  // none with Live Preview off.
  JobSpec pj = j;
  pj.model.preview = "/m/madebyollin/taehv/taew2_2.safetensors";
  auto pg = vp::build_vidu(pj, a);
  REQUIRE_OK(pg);
  const Json pc = config_of(find_stage(pg->spec, "generate"));
  CHECK(jget<std::string>(pc, "preview_vae", "") ==
        pj.model.preview.string());
  CHECK(jget(pc, "preview_every", 0) == 1);
  const Json* ps = find_stage(pg->spec, "preview-sink");
  REQUIRE(ps);
  CHECK(src_of(ps, 0) == "generate");
  CHECK(oport_of(ps, 0) == 2);
  CHECK(pg->preview_sink == "preview-sink");
  // Paced, as each render decodes the whole clip so far: none sooner
  // than the one before takes to play, 20 a clip at most.
  CHECK(jget(pc, "preview_limit", 0) == 20);
  CHECK(jget<std::string>(pc, "preview_pace", "") == "playback");
  pj.params["preview"] = false;
  auto off = vp::build_vidu(pj, a);
  REQUIRE_OK(off);
  CHECK(!find_stage(off->spec, "preview-sink"));
  CHECK(!config_of(find_stage(off->spec, "generate"))
             .contains("preview_vae"));
  // An avatar with no sound is refused.
  vp::ViduMedia mute = a;
  mute.audio.clear();
  CHECK(!vp::build_vidu(j, mute).ok());
}

TEST(graph_builder, an_attention_map_reaches_the_model_config)
{
  // A pseudo multi-segment: the controller's keys on H3's model config,
  // the pins following their chunk where asked.
  JobSpec j = job_for("minimax-h3-fl2va", kOpGenerateVideo);
  j.params = {{"prompt", "a fox in snow"}, {"width", 832},
              {"height", 480}, {"frames", 124}, {"steps", 8}, {"seed", 7},
              {"tuning", {{"spark_attn", true}, {"sage_attn", true}}},
              {"video_attention",
               {{"map", "[[1,1,0],[1,1,1],[0,1,1]]"},
                {"chunk_frames", "15,6,16"},
                {"pins", "chunk"}}}};
  auto g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  Json mc = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(jget<std::string>(mc, "video_attention_map", "") ==
        "[[1,1,0],[1,1,1],[0,1,1]]");
  CHECK(jget<std::string>(mc, "video_attention_chunk_frames", "") ==
        "15,6,16");
  CHECK(jget<std::string>(mc, "video_attention_pins", "") == "chunk");
  // Spark (or Sol, Sage) beside it, as ever: on generate-video.
  CHECK(jget(config_of(find_stage(g->spec, "generate-video")),
             "spark_attn", false));
  // Pins attended by every chunk: vpipe's default, unsaid.
  j.params["video_attention"]["pins"] = "all";
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  mc = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(!mc.contains("video_attention_pins"));
  // TWO PASSES: the second over the same frames, in the same chunks.
  j.params["width"] = 1376;
  j.params["height"] = 768;
  j.model.latent_upscaler = "/m/up/latent.safetensors";
  j.params["tuning"] = {{"two_pass", true}, {"two_pass_scale", 0.8},
                        {"two_pass_upscaler", "latent"}};
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  const Json rc = config_of(find_stage(g->spec, "refine-config"));
  CHECK(jget<std::string>(rc, "video_attention_map", "") ==
        "[[1,1,0],[1,1,1],[0,1,1]]");
  // None asked: no key (a job's graph as it always was).
  j.params.erase("video_attention");
  g = vp::build_video(j, std::nullopt);
  REQUIRE_OK(g);
  mc = config_of(find_stage(g->spec, "minimax-h3-model-config"));
  CHECK(!mc.contains("video_attention_map") &&
        !mc.contains("video_attention_chunk_frames"));
}

TEST(graph_builder, a_chats_reply_cut_at_its_budget_says_so)
{
  // vpipe writes `finish` for a conversation alone: a plain prompt's
  // (Enhance's) is told from its count -- its whole budget, the answer's
  // and the reasoning's, decoded: cut there (tgo-m5-3's Ref2VA Enhance on
  // Qwen4 thinking: 12,287 of 4,096 + 8,192).
  JobSpec job;
  job.params = {{"max_new_tokens", 4096}, {"reasoning_tokens", 8192}};
  CHECK(vp::chat_finish(job, {{"decoded", 12287}}) == "length");
  CHECK(vp::chat_finish(job, {{"decoded", 12288}}) == "length");
  CHECK(vp::chat_finish(job, {{"decoded", 4200}}) == "stop");
  // Without thinking, the answer's budget alone.
  job.params.erase("reasoning_tokens");
  CHECK(vp::chat_finish(job, {{"decoded", 4095}}) == "length");
  CHECK(vp::chat_finish(job, {{"decoded", 4000}}) == "stop");
  // A record that says why keeps it.
  CHECK(vp::chat_finish(job, {{"decoded", 4095}, {"finish", "stop"}}) ==
        "stop");
  // No budget given: the graph's default, 2048.
  job.params = Json::object();
  CHECK(vp::chat_finish(job, {{"decoded", 2047}}) == "length");
  CHECK(vp::chat_finish(job, {{"decoded", 100}}) == "stop");
  CHECK(vp::chat_finish(job, {{"decoded", 1500}}) == "stop");
}

TEST(graph_builder, a_clay_model_is_drawn_from_normals_and_depth)
{
  // People: normal-estimate by the job's model, valtz-clay its normals
  // beside the picture (Vision's mask), no depth.
  JobSpec j = job_for("sapiens2-normal-0.4b", kOpExtractClay);
  j.model.dir = "/m/facebook/sapiens2-normal-0.4b";
  j.params = {{"short_side", 768}, {"subject", "people"},
              {"light", "right"}, {"intermediate", "prores422hq"}};
  JobInput in;
  in.role = "source";
  in.path = "/p/clip.mov";
  in.info.type = media::MediaType::Video;
  in.info.frame.width = 1280;
  in.info.frame.height = 720;
  in.info.frame_rate = {24, 1};
  in.info.frame_count = 48;
  j.inputs = {in};
  auto p = vp::build_guide(j);
  REQUIRE_OK(p);
  const Json* nm = find_stage(p->spec, "normals");
  REQUIRE(nm != nullptr);
  CHECK(jget<std::string>(*nm, "type", "") == "normal-estimate");
  CHECK(src_of(nm, 0) == "read");
  CHECK(jget<std::string>(config_of(nm), "hf_dir", "") ==
        "/m/facebook/sapiens2-normal-0.4b");
  const Json* cl = find_stage(p->spec, "clay");
  REQUIRE(cl != nullptr);
  CHECK(jget<std::string>(*cl, "type", "") == ex::kClayType);
  CHECK(src_of(cl, 0) == "read");
  CHECK(src_of(cl, 1) == "normals");
  CHECK(src_of(cl, 2) == "<none>");  // nothing past the normals
  CHECK(jget<std::string>(config_of(cl), ex::kClayLight, "") == "right");
  CHECK(jget(config_of(cl), ex::kClayVideo, false));  // a clip
  CHECK(find_stage(p->spec, "depth") == nullptr);
  CHECK(src_of(find_stage(p->spec, "write"), 0) == "clay");
  CHECK(p->movie->sample == media::Sample::U8);

  // The scene: depth-estimate by the job's model, a frame at a time (a
  // window held ahead would wait on the clay, which reads its picture
  // beside it), no normals.
  JobSpec s = job_for("depth-pro2-s", kOpExtractClay);
  s.model.dir = "/m/apple/DepthPro2-S";
  s.params = {{"subject", "scene"}, {"intermediate", "prores422hq"}};
  s.inputs = {in};
  auto sg = vp::build_guide(s);
  REQUIRE_OK(sg);
  CHECK(find_stage(sg->spec, "normals") == nullptr);
  const Json* de = find_stage(sg->spec, "depth");
  REQUIRE(de != nullptr);
  CHECK(jget<std::string>(config_of(de), "hf_dir", "") ==
        "/m/apple/DepthPro2-S");
  CHECK(src_of(de, 2) == "depth-config");
  CHECK(jget<std::string>(config_of(find_stage(sg->spec, "depth-config")),
                          "video_mode", "") == "unbuffered");
  const Json* sc = find_stage(sg->spec, "clay");
  CHECK(src_of(sc, 1).empty());  // the normals' port left unwired
  CHECK(src_of(sc, 2) == "depth");
  CHECK(jget<std::string>(config_of(sc), ex::kClayLight, "") == "left");

  // Both: the normals by the job's model, the depth by `depth_dir`.
  j.params["subject"] = "both";
  j.params["depth_dir"] = "/m/apple/DepthPro2-S";
  auto bg = vp::build_guide(j);
  REQUIRE_OK(bg);
  const Json* bc = find_stage(bg->spec, "clay");
  CHECK(src_of(bc, 1) == "normals");
  CHECK(src_of(bc, 2) == "depth");
  CHECK(jget<std::string>(config_of(find_stage(bg->spec, "depth")),
                          "hf_dir", "") == "/m/apple/DepthPro2-S");
  // ...with no depth model: refused.
  j.params.erase("depth_dir");
  CHECK(!vp::build_guide(j).ok());
}
