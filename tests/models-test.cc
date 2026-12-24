#include "testing.h"

#include "drawthings-fixture.h"

#include "valtz/models/capabilities.h"
#include "valtz/models/drawthings.h"
#include "valtz/models/hardware.h"
#include "valtz/models/model-check.h"
#include "valtz/models/model-store.h"
#include "valtz/models/read-speed.h"
#include "valtz/models/tuning.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <set>

using namespace valtz;
using namespace valtz::models;

namespace {

HardwareInfo
box(std::uint32_t gb)
{
  HardwareInfo hw;
  hw.chip = "test";
  hw.ram_bytes = std::uint64_t{gb} << 30;
  return hw;
}

// A safetensors file as model-fetch writes it: its header, then every
// tensor's bytes -- or `cut` of them short, as a copy stopped midway.
void
write_safetensors(const std::filesystem::path& f,
                  const std::vector<std::pair<std::string,
                                              std::vector<int>>>& tensors,
                  std::size_t cut = 0)
{
  Json h = Json::object();
  std::uint64_t off = 0;
  for (const auto& [name, shape] : tensors) {
    std::uint64_t n = 2;
    for (int d : shape) {
      n *= static_cast<std::uint64_t>(d);
    }
    h[name] = {{"dtype", "BF16"}, {"shape", shape},
               {"data_offsets", {off, off + n}}};
    off += n;
  }
  std::string text = h.dump();
  text.append((8 - text.size() % 8) % 8, ' ');
  std::filesystem::create_directories(f.parent_path());
  std::ofstream out(f, std::ios::binary);
  std::uint64_t len = text.size();
  for (int i = 0; i < 8; ++i) {
    out.put(static_cast<char>((len >> (8 * i)) & 0xff));
  }
  out << text << std::string(off - std::min<std::uint64_t>(off, cut), '\0');
}

// A diffusers pipeline's folder, as Krea 2's download lays it out (its
// pipeline and DiT named `pipeline` / `dit`).
void
fake_pipeline(const std::filesystem::path& dir,
              const std::string& pipeline = "Krea2Pipeline",
              const std::string& dit = "Krea2Transformer2DModel")
{
  std::filesystem::create_directories(dir / "transformer");
  std::ofstream(dir / "model_index.json") << Json{
      {"_class_name", pipeline},
      {"transformer", {"diffusers", dit}},
      {"text_encoder", {"transformers", "Qwen3VLModel"}},
      {"vae", {"diffusers", "AutoencoderKLQwenImage"}},
      {"scheduler", Json::array({nullptr, nullptr})}}.dump();
  std::ofstream(dir / "transformer" / "config.json")
      << Json{{"_class_name", dit}}.dump();
  write_safetensors(dir / "transformer" / "dit-00001-of-00002.safetensors",
                    {{"blocks.0.attn.to_q.weight", {256, 256}},
                     {"blocks.0.norm.weight", {256}}});
  write_safetensors(dir / "transformer" / "dit-00002-of-00002.safetensors",
                    {{"blocks.1.attn.to_q.weight", {256, 256}}});
  std::ofstream(dir / "transformer" /
                "diffusion_pytorch_model.safetensors.index.json")
      << Json{{"weight_map",
               {{"blocks.0.attn.to_q.weight",
                 "dit-00001-of-00002.safetensors"},
                {"blocks.0.norm.weight", "dit-00001-of-00002.safetensors"},
                {"blocks.1.attn.to_q.weight",
                 "dit-00002-of-00002.safetensors"}}}}.dump();
  write_safetensors(dir / "text_encoder" / "model.safetensors",
                    {{"model.embed_tokens.weight", {512, 64}},
                     {"model.layers.0.mlp.up_proj.weight", {128, 64}}});
  write_safetensors(dir / "vae" / "diffusion_pytorch_model.safetensors",
                    {{"decoder.conv_in.weight", {16, 16, 3, 3}}});
}

// The keys of a check's notes, in order.
std::vector<std::string>
note_keys(const ModelCheck& c)
{
  std::vector<std::string> out;
  for (const auto& n : c.notes) {
    out.push_back(jget<std::string>(n.message, "key", ""));
  }
  return out;
}

bool
has_key(const ModelCheck& c, std::string_view key)
{
  const auto ks = note_keys(c);
  return std::ranges::find(ks, key) != ks.end();
}

void
fake_install(const std::filesystem::path& root, const ModelEntry& e)
{
  auto dir = root / e.hf_path / e.subdir;
  // A folder it shares (catalog `only`): weights in its first folder
  // there (MiniMax H3's partition: transformer/, its VAE: video_vae/).
  for (const auto& o : e.only) {
    if (o.find('.') == std::string::npos) {
      dir /= o;
      break;
    }
  }
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "model.safetensors") << "x";
  // ...and the files its check says a whole one has (`check.scan`).
  if (jget(e.check, "scan", false)) {
    for (const auto& f : jget(e.check, "files", Json::array())) {
      const auto p = root / e.hf_path / e.subdir / f.get<std::string>();
      std::filesystem::create_directories(p.parent_path());
      std::ofstream(p) << "x";
    }
  }
}

}

// The Neural Engine by the chip: 16 cores a die through M5, 32 from M6,
// an Ultra two dies.
TEST(models, neural_engine_cores_by_chip)
{
  CHECK(ane_cores_of_chip("Apple M1") == 16);
  CHECK(ane_cores_of_chip("Apple M5 Pro") == 16);
  CHECK(ane_cores_of_chip("Apple M5 Max") == 16);
  CHECK(ane_cores_of_chip("Apple M3 Ultra") == 32);
  CHECK(ane_cores_of_chip("Apple M5 Ultra") == 32);
  CHECK(ane_cores_of_chip("Apple M6") == 32);
  CHECK(ane_cores_of_chip("Apple M6 Max") == 32);
  CHECK(ane_cores_of_chip("Apple M6 Ultra") == 64);
  CHECK(ane_cores_of_chip("Apple M12 Pro") == 32);
  CHECK(ane_cores_of_chip("Intel(R) Core(TM) i9") == 0);
  // What this Mac reports: at least what its chip has.
  const auto hw = probe_hardware();
  CHECK(hw.ane_cores >= ane_cores_of_chip(hw.chip));
}

TEST(models, builtin_catalog_parses_and_links)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  CHECK(c->find("qwen3.5-9b") != nullptr);
  CHECK(c->find("z-image-turbo") != nullptr);
  auto t2i = c->serving(Capability::TextToImage);
  REQUIRE(!t2i.empty());
  for (std::size_t i = 1; i < t2i.size(); ++i) {
    CHECK(t2i[i - 1]->rank >= t2i[i]->rank);
  }
}

// A QUANTIZED VARIANT runs as its source: what it leaves out -- its
// capabilities, engine, prompting, family, the memory it needs -- is
// that one's; a variant of a model the catalog lacks is withheld.
TEST(models, a_quantized_variant_runs_as_its_source)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* src = c->find("moss-tts-v1.5");
  const auto* q = c->find("moss-tts-v1.5-w8g64");
  REQUIRE(src && q);
  CHECK(q->quantize_from == "moss-tts-v1.5");
  CHECK(q->quantize_bits == 8 && q->quantize_group == 64);
  CHECK(q->has(Capability::TextToSpeech));
  CHECK(q->family == "moss-tts" && q->role == "audio");
  CHECK(q->engine == src->engine && q->prompting == src->prompting);
  CHECK(q->min_ram_gb == src->min_ram_gb);
  CHECK(q->requires_models == src->requires_models);
  CHECK(q->hf_path == "local/MOSS-TTS-v1.5-8bit");
  CHECK(q->rank > src->rank);  // Auto's pick when both are here
  // Speech is a family's feature of its own.
  const auto& fams = c->families();
  const auto f = std::ranges::find(fams, std::string("moss-tts"),
                                   &Family::id);
  REQUIRE(f != fams.end());
  CHECK(std::ranges::find(f->features, std::string("speech-gen")) !=
        f->features.end());
  Json doc = {{"models", Json::array({{{"id", "a"}, {"hf_path", "o/a"},
                                       {"quantize", {{"from", "nope"}}}}})}};
  CHECK(!Catalog::parse(doc).ok());
  Json bits = {{"models", Json::array(
                   {{{"id", "s"}, {"hf_path", "o/s"}},
                    {{"id", "a"}, {"hf_path", "o/a"},
                     {"quantize", {{"from", "s"}, {"bits", 3}}}}})}};
  CHECK(!Catalog::parse(bits).ok());
}

TEST(models, catalog_rejects_dangling_references)
{
  Json doc = {{"models", Json::array({{{"id", "a"}, {"hf_path", "o/a"},
                                       {"preview_with", "nope"}}})}};
  CHECK(!Catalog::parse(doc).ok());
  Json bad_cap = {{"models", Json::array({{{"id", "a"}, {"hf_path", "o/a"},
                                           {"capabilities",
                                            Json::array({"fly"})}}})}};
  CHECK(!Catalog::parse(bad_cap).ok());
}

TEST(models, assistant_follows_memory_tier)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto root = test::temp_dir("models");
  ModelStore empty({root});
  // Nothing installed: the tier decides -- the 27B from 32 GB.
  auto* a16 = pick_assistant(*c, empty, box(16));
  auto* a24 = pick_assistant(*c, empty, box(24));
  auto* a32 = pick_assistant(*c, empty, box(32));
  REQUIRE(a16 && a24 && a32);
  CHECK(a16->id == "qwen3.5-9b");
  CHECK(a24->id == "qwen3.5-9b");
  CHECK(a32->id == "qwen3.8-27b");
  // Its weights must stay resident: a GPU that keeps less than them
  // (a 24 GB M5 Pro keeps 17.8 GB) gets the 9B, whatever the RAM.
  HardwareInfo tight = box(32);
  tight.gpu_working_set_bytes = std::uint64_t{18} << 30;
  CHECK(pick_assistant(*c, empty, tight)->id == "qwen3.5-9b");
  tight.gpu_working_set_bytes = std::uint64_t{24} << 30;
  CHECK(pick_assistant(*c, empty, tight)->id == "qwen3.8-27b");
  // On 32 GB with only the 9B installed, use what is there.
  fake_install(root, *c->find("qwen3.5-9b"));
  ModelStore with9b({root});
  CHECK(pick_assistant(*c, with9b, box(32))->id == "qwen3.5-9b");
  // The uniform 4-bit 27B runs on 24 GB, at a third the 9B's speed there:
  // installed, it is still chosen only by name.
  fake_install(root, *c->find("qwen3.8-27b-4bit"));
  ModelStore both({root});
  HardwareInfo pro = box(24);
  pro.gpu_working_set_bytes = 19'069'468'672;  // a 24 GB M5 Pro's 17.8 GiB
  CHECK(pick_assistant(*c, both, pro)->id == "qwen3.5-9b");
}

TEST(models, an_abliterated_helper_is_chosen_by_name_alone)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* fn = c->find("qwen3.8-flash-next");
  REQUIRE(fn);
  CHECK(fn->by_name);
  // 128.6 GB on disk, 6.8 held at least: a 64 GB Mac whose GPU keeps 48
  // runs it -- its experts from a cache -- a 32 GB one does not.
  HardwareInfo m64 = box(64);
  m64.gpu_working_set_bytes = std::uint64_t{48} << 30;
  CHECK(fits_as_assistant(*fn, m64));
  HardwareInfo m32 = box(32);
  m32.gpu_working_set_bytes = std::uint64_t{24} << 30;
  CHECK(!fits_as_assistant(*fn, m32));
  // The only helper installed, on a 256 GB Mac: still never Auto's.
  auto root = test::temp_dir("models-by-name");
  fake_install(root, *fn);
  ModelStore store({root});
  HardwareInfo ultra = box(256);
  ultra.gpu_working_set_bytes = std::uint64_t{192} << 30;
  const ModelEntry* a = pick_assistant(*c, store, ultra);
  REQUIRE(a);
  CHECK(a->id != fn->id);
  CHECK(a->id == "qwen3.8-27b");
}

TEST(models, capability_resolution)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto root = test::temp_dir("models");
  fake_install(root, *c->find("z-image-turbo"));
  ModelStore store({root});
  auto all = [](Capability) { return true; };
  auto caps = resolve_capabilities(*c, store, box(16), all);
  auto get = [&](Capability k) -> const CapabilityStatus* {
    for (const auto& s : caps) {
      if (s.capability == k) {
        return &s;
      }
    }
    return nullptr;
  };
  auto* t2i = get(Capability::TextToImage);
  REQUIRE(t2i);
  CHECK(t2i->availability == Availability::Ready);
  CHECK(t2i->chosen == "z-image-turbo");
  // MiniMax H3 streams on 16 GB: offered there (not installed here)...
  auto* t2v = get(Capability::TextToVideo);
  REQUIRE(t2v);
  CHECK(t2v->availability == Availability::NeedsDownload);
  // ...and nothing serves a smaller box.
  for (const auto& s : resolve_capabilities(*c, store, box(8), all)) {
    if (s.capability == Capability::TextToVideo) {
      CHECK(s.availability == Availability::NeedsMoreRam);
    }
  }
  auto* pe = get(Capability::PromptEnhance);
  REQUIRE(pe);
  CHECK(pe->availability == Availability::NeedsDownload);
  auto no_engine = resolve_capabilities(*c, store, box(16), nullptr);
  CHECK(no_engine[0].availability == Availability::NoEngine);
  // Installed models do not make an op the engine lacks "ready".
  auto t2i_only = [](Capability k) { return k == Capability::TextToImage; };
  auto partial = resolve_capabilities(*c, store, box(16), t2i_only);
  for (const auto& s : partial) {
    if (s.capability == Capability::PromptEnhance) {
      CHECK(s.availability == Availability::NotWired);
    }
  }
}

TEST(models, partial_download_is_not_installed)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto root = test::temp_dir("models");
  const auto* e = c->find("taef1");
  auto dir = root / e->hf_path;
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "model.safetensors.part") << "x";
  ModelStore store({root});
  CHECK(store.info(*e).state == InstallState::Partial);
}

// Auto's order is catalog data: per modality and op, in priority order,
// every id a real entry.
TEST(models, auto_order_is_catalog_data)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  CHECK((c->auto_order("image", "generate") ==
         std::vector<std::string>{"krea2-turbo", "qwen-image-2.1-turbo",
                                  "qwen-image-2.1", "z-image-turbo",
                                  "flux3-klein", "flux2-klein-9b",
                                  "moss-image-sft", "moss-image-base",
                                  "minimax-h3-image", "p-h3-image",
                                  "ideogram46-dev"}));
  CHECK((c->auto_order("image", "edit") ==
         std::vector<std::string>{"qwen-image-2.1", "qwen-image-2.1-turbo",
                                  "flux3-klein", "flux2-klein-9b",
                                  "fibo2-edit-turbo", "minimax-h3-image",
                                  "p-h3-image", "ideogram46-dev"}));
  // A clip from words: FL2VA, the trained route; else Ref2VA from the
  // prompt alone (vpipe's prompt-only request); MAGI-2-preview last, far
  // slower.
  CHECK((c->auto_order("video", "generate") ==
         std::vector<std::string>{"minimax-h3-fl2va", "minimax-h3-ref2va",
                                  "magi2-preview"}));
  CHECK((c->auto_order("video", "edit") ==
         std::vector<std::string>{"minimax-h3-ref2va"}));
  // Songs first -- ACE Music (fast, its licence commercial), YuE2, then
  // MiniMax-Music3 (far slower) -- speech when nothing sings; and, with
  // a voice in the row (a sound's `edit`), speech alone: Drama 3 (the
  // release, then its int4), then MOSS-TTS, the 8-bit pack first.
  CHECK((c->auto_order("audio", "generate") ==
         std::vector<std::string>{"ace-music-v1-flash", "yue2-3b",
                                  "minimax-music3", "drama-3",
                                  "drama-3-int4", "moss-tts-v1.5-w8g64",
                                  "moss-tts-v1.5"}));
  CHECK((c->auto_order("audio", "edit") ==
         std::vector<std::string>{"drama-3", "drama-3-int4",
                                  "moss-tts-v1.5-w8g64", "moss-tts-v1.5"}));
  Json doc = {{"models", Json::array({{{"id", "a"}, {"hf_path", "o/a"}}})},
              {"auto", {{"image", {{"generate", {"a", "nope"}}}}}}};
  CHECK(!Catalog::parse(doc).ok());
}

// Ref2VA's Turbo LoRA (lightx2v, 8 steps) was distilled at video shift
// 6: it brings that shift, and gives back the model's 12 when it is
// turned off -- unless a shift is said.
TEST(models, ref2va_turbo_brings_its_shift)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* r = c->find("minimax-h3-ref2va");
  REQUIRE(r);
  CHECK(r->has(Capability::ReferenceToVideo));
  TuningContext t;
  const auto dir = test::temp_dir("tuning-ref2va");
  t.turbo_installed = true;
  t.turbo_path = (dir / "ref2va-8step.safetensors").string();
  std::ofstream(t.turbo_path) << "x";
  // Med's table names the 8-step adapter: installed, it runs.
  t.loras["minimax-h3-ref2va-turbo-8step"] = {"Ref2VA 8-step", t.turbo_path};
  Json v = resolve_tuning(*r, t, "balanced", false);
  CHECK(v["steps"] == 8);
  CHECK(v["video_shift"] == 6);
  CHECK(v["audio_shift"] == 3);
  Json off = v["loras"];
  off[0]["on"] = false;
  Json w = resolve_tuning(*r, t, "balanced", false, {{"loras", off}});
  CHECK(w["steps"] == 12);
  CHECK(w["video_shift"] == 12);
  Json said = resolve_tuning(*r, t, "balanced", false,
                             {{"loras", off}, {"video_shift", 9}});
  CHECK(said["video_shift"] == 9);
  // Without the adapter: the model's own.
  CHECK(resolve_tuning(*r, TuningContext{}, "balanced",
                       false)["video_shift"] == 12);
}

// Prompted in English only: Krea 2 and FLUX.2 klein -- the assistant
// translates for them; the rest read Chinese too.
TEST(models, english_only_models)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto lang = [&](const char* id) {
    const ModelEntry* m = c->find(id);
    return m ? jget<std::string>(m->prompting, "language", "") : "?";
  };
  CHECK(lang("krea2-turbo") == "english");
  CHECK(lang("flux2-klein-9b") == "english");
  for (const char* id : {"qwen-image-2.1", "minimax-h3-fl2va",
                         "minimax-h3-ref2va", "yue2-3b", "z-image-turbo"}) {
    CHECK(lang(id).empty());
  }
}

// A song's generator (YuE2): the flow matching's steps by preference
// (32 released: 16 / 32 / 48), the tiers its stage has, another decoder
// in place of its own -- and no LoRAs, no DiT, no shift.
// Favor for SPEECH (MOSS-TTS): Fast and Med hold its weights at 8 bits
// and run the int8 GEMMs (on matrix cores); Fine neither. No steps, no
// LoRA, no checkpoints of one's own -- its codec is its own.
TEST(models, tuning_for_speech)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  for (const char* id : {"moss-tts-v1.5", "moss-tts-v1.5-w8g64"}) {
    const ModelEntry* m = c->find(id);
    REQUIRE(m);
    TuningContext m5;
    m5.matrix_cores = true;
    for (const char* fast : {"speed", "balanced"}) {
      const Json v = resolve_tuning(*m, m5, fast, false, Json::object());
      CHECK(v["w8_weights"] == true && v["i8_gemm"] == true);
    }
    const Json fine = resolve_tuning(*m, m5, "quality", false,
                                     Json::object());
    CHECK(fine["w8_weights"] == false && fine["i8_gemm"] == false);
    // Without matrix cores, no int8 GEMMs at all.
    const Json m4 = resolve_tuning(*m, TuningContext{}, "speed", false,
                                   Json::object());
    CHECK(m4["i8_gemm"] == false && m4["w8_weights"] == true);
    const Json opts = tuning_options(*m, m5, "speed", false);
    std::vector<std::string> on;
    for (const auto& o : opts["options"]) {
      if (jget(o, "available", false)) {
        on.push_back(o["key"].get<std::string>());
      }
    }
    CHECK((on == std::vector<std::string>{"i8_gemm", "w8_weights"}));
    CHECK(!opts["values"].contains("steps"));
  }
}

// An UPSCALER offers its arithmetic alone -- it restores in its own one
// step: no steps, no LoRA list, no checkpoints, no shift. FlashVSR takes
// no Sol (its attention is routed by its own weights); VOSR does. Med's
// defaults: int8 GEMMs where the GPU has matrix cores.
TEST(models, tuning_for_an_upscaler)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  for (const char* id : {"flashvsr", "flashvsr-plus-turbo",
                         "flashvsr-plus-base", "vosr"}) {
    const ModelEntry* m = c->find(id);
    REQUIRE(m);
    const Json opts = tuning_options(*m, m5, "balanced", false);
    std::vector<std::string> keys;
    for (const auto& o : opts["options"]) {
      if (jget(o, "available", false)) {
        keys.push_back(o["key"].get<std::string>());
      }
    }
    const bool vosr = std::string_view(id) == "vosr";
    // FlashVSR's colour fix (its encoder's, declared in the catalog): on
    // for every release -- FlashVSR+'s own default is off. VOSR's is a
    // CHOICE on its config stage, the release's wavelet by default,
    // beside its tiles (vpipe 3f640a2c).
    CHECK((keys == (vosr ? std::vector<std::string>{"sol_attn",
                                                    "sol_threshold",
                                                    "sol_tau", "sage_attn",
                                                    "i8_gemm", "color_fix",
                                                    "tiles", "tile_overlap"}
                         : std::vector<std::string>{"sage_attn", "i8_gemm",
                                                    "color_fix"})));
    if (!vosr) {
      CHECK(opts["values"]["color_fix"] == true);
    } else {
      CHECK(opts["values"]["color_fix"] == "wavelet");
      CHECK(opts["values"]["tiles"] == "trained");
      CHECK(opts["values"]["tile_overlap"] == 32);
      for (const auto& o : opts["options"]) {
        if (o["key"] == "color_fix") {
          CHECK(o["type"] == "choice");
          CHECK(o["choices"] == Json::array({"wavelet", "adain", "none"}));
        }
      }
      // A choice it does not offer is not taken: the default stands.
      const Json odd = resolve_tuning(*m, m5, "balanced", false,
                                      {{"color_fix", "sepia"}});
      CHECK(odd["color_fix"] == "wavelet");
    }
    for (const char* none : {"steps", "loras", "dits", "vaes", "shift"}) {
      CHECK(!opts["values"].contains(none));
    }
    CHECK(opts["values"]["i8_gemm"] == true);
    CHECK(opts["values"]["sage_attn"] == false);
    // Before M5: no int8 path, so neither int8 tier.
    const Json m4 = resolve_tuning(*m, TuningContext{}, "balanced", false,
                                   {{"i8_gemm", true}, {"sage_attn", true}});
    CHECK(m4["i8_gemm"] == false && m4["sage_attn"] == false);
  }
}

// Custom's quick pick of a model's ACCELERATION LoRAs: its few-step
// adapters as its catalog names them -- the `turbo` block's and every
// preset's candidates, each at its own steps and shifts, fewest steps
// first -- not HyperFlow's or TaoMate's adapter (switches of their own),
// and only the partition's own.
TEST(models, a_models_acceleration_loras_are_listed)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto fast_of = [&](const char* id) {
    TuningContext ctx;
    ctx.matrix_cores = true;
    ctx.loras["minimax-h3-turbo-8step"] = {"FL2VA 8", "/m/fl8.safetensors",
                                           "8-step Turbo LoRA, FL2VA"};
    Json f;
    const Json t = tuning_options(*c->find(id), ctx, "balanced", false);
    for (const auto& o : t["options"]) {
      if (o["key"] == "loras") {
        f = o["fast"];
      }
    }
    return f;
  };
  const Json fl = fast_of("minimax-h3-fl2va");
  REQUIRE(fl.is_array() && fl.size() == 3);
  CHECK(fl[0]["id"] == "minimax-h3-turbo-4step" && fl[0]["steps"] == 4);
  CHECK(fl[0]["config"]["video_shift"] == 6.0);
  CHECK(fl[1]["id"] == "minimax-h3-turbo" && fl[1]["steps"] == 6);
  CHECK(fl[2]["id"] == "minimax-h3-turbo-8step" && fl[2]["steps"] == 8);
  // Capabilities' name and its file when installed; "" when not.
  CHECK(fl[2]["name"] == "8-step Turbo LoRA, FL2VA");
  CHECK(fl[2]["path"] == "/m/fl8.safetensors");
  CHECK(fl[0]["path"] == "");
  const Json ref = fast_of("minimax-h3-ref2va");
  REQUIRE(ref.size() == 2);
  CHECK(ref[0]["id"] == "minimax-h3-ref2va-turbo-4step");
  CHECK(ref[1]["id"] == "minimax-h3-ref2va-turbo-8step");
  for (const Json* f : {&fl, &ref}) {
    for (const auto& x : *f) {
      CHECK(x["id"] != "minimax-h3-hyperflow");
      CHECK(x["id"] != "minimax-h3-turbo-3step");
    }
  }
  CHECK(fast_of("qwen-image-2.1").size() == 1);
  CHECK(fast_of("krea2-turbo").empty());
}

// A clip CONTINUED (TuningContext::continuation): Ref2VA's Fast and Med
// run HyperFlow, not lightx2v's few-step LoRAs -- whose continuations
// drift sideways -- at its own 8 steps and the model's shifts; HyperFlow
// not here, the model alone at its own steps. Nothing is asked to be
// downloaded. Not continued, the presets are as they were.
TEST(models, a_continuation_has_presets_of_its_own)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("minimax-h3-ref2va");
  REQUIRE(m);
  TuningContext ctx;
  ctx.matrix_cores = true;
  ctx.hyperflow_installed = true;
  ctx.loras["minimax-h3-ref2va-turbo-8step"] = {"8-step", "/m/r8.safetensors",
                                                ""};
  ctx.loras["minimax-h3-ref2va-turbo-4step"] = {"4-step", "/m/r4.safetensors",
                                                ""};
  auto on = [](const Json& v) {
    int n = 0;
    for (const auto& l : v["loras"]) {
      n += l["on"].get<bool>() ? 1 : 0;
    }
    return n;
  };
  Json v = resolve_tuning(*m, ctx, "balanced", false);
  CHECK(v["hyperflow"] == false && on(v) == 1);
  CHECK(v["video_shift"] == 6);
  ctx.continuation = true;
  for (const char* pref : {"speed", "balanced"}) {
    v = resolve_tuning(*m, ctx, pref, false);
    CHECK(v["hyperflow"] == true);
    CHECK(on(v) == 0);
    CHECK(v["steps"] == 8);
    CHECK(v["video_shift"] == 12);
    CHECK(missing_loras(*m, ctx, pref).empty());
    // Fast keeps its Sol (measured: no drift), Med runs without.
    CHECK(v["sol_attn"] == (std::string_view(pref) == "speed"));
  }
  // Fine as ever: the model alone.
  v = resolve_tuning(*m, ctx, "quality", false);
  CHECK(v["hyperflow"] == false && on(v) == 0 && v["steps"] == 25);
  // HyperFlow not here: the model alone at its own steps.
  ctx.hyperflow_installed = false;
  v = resolve_tuning(*m, ctx, "balanced", false);
  CHECK(v["hyperflow"] == false && on(v) == 0);
  CHECK(v["steps"] == 12 && v["video_shift"] == 12);
  // A picture model has no continuation of its own: its presets hold.
  const ModelEntry* fl = c->find("minimax-h3-fl2va");
  TuningContext plain;
  plain.continuation = true;
  CHECK(resolve_tuning(*fl, plain, "balanced", false) ==
        resolve_tuning(*fl, TuningContext{}, "balanced", false));
}

TEST(models, tuning_for_a_song)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* y = c->find("yue2-3b");
  REQUIRE(y);
  CHECK(y->has(Capability::TextToAudio));
  CHECK(y->role == "audio");
  CHECK(c->find("yue2-vae"));
  TuningContext m5;
  m5.matrix_cores = true;
  CHECK(preset_steps(*y, "speed", false, false) == 16);
  CHECK(preset_steps(*y, "balanced", false, false) == 32);
  CHECK(preset_steps(*y, "quality", false, false) == 48);
  Json v = resolve_tuning(*y, m5, "balanced", false,
                          {{"sol_attn", true}, {"sage_attn", true},
                           {"ane_qkv", true}});
  CHECK(v["steps"] == 32);
  CHECK(v["sol_attn"] == true && v["sage_attn"] == true);
  CHECK(v["ane_qkv"] == false);  // not for this model
  CHECK(!v.contains("loras") && !v.contains("dits") && !v.contains("shift"));
  CHECK(v.contains("vaes"));
  Json opts = tuning_options(*y, m5, "speed", false);
  std::vector<std::string> keys;
  for (const auto& o : opts["options"]) {
    keys.push_back(o["key"].get<std::string>());
  }
  CHECK(std::ranges::find(keys, "loras") == keys.end());
  CHECK(std::ranges::find(keys, "vaes") != keys.end());
  CHECK(opts["values"]["steps"] == 16);
  // The family lists what it makes, and Auto tries it.
  bool listed = false;
  for (const auto& f : c->families()) {
    if (f.id == "yue2") {
      listed = f.features == std::vector<std::string>{"audio-gen"} &&
               f.members.size() == 3;
    }
  }
  CHECK(listed);
  CHECK(feature_capabilities("audio-gen") ==
        std::vector<Capability>{Capability::TextToAudio});
}

// MiniMax-Music3: a song from a description (in lines) and lyrics -- both
// needed -- no score planned, decoded by its own folder's vocoder. Its
// flow matching runs the model's 30 steps at every preference: Fast holds
// it as int8 Per Token, Med as int8 Fast (on matrix cores), Fine 16-bit.
// No LoRAs, no checkpoints of one's own.
TEST(models, minimax_music3_sings_a_caption_to_lyrics)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("minimax-music3");
  REQUIRE(m);
  CHECK(m->role == "audio" && m->has(Capability::TextToAudio));
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget<std::string>(vp, "decoder", "") == m->id);
  const Json sb = jget(vp, "song", Json::object());
  CHECK(jget<std::string>(sb, "style", "") == "caption");
  CHECK(jget(sb, "lyrics_required", false) && !jget(sb, "score", true));
  CHECK(jget(vp, "sample_rate", 0) == 44100);
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(preset_steps(*m, p, false, false) == 30);
  }
  TuningContext m5;
  m5.matrix_cores = true;
  Json fast = resolve_tuning(*m, m5, "speed", false);
  CHECK(fast["i8_gemm"] == true && fast["i8_gemm_tier"] == "token");
  Json med = resolve_tuning(*m, m5, "balanced", false);
  CHECK(med["i8_gemm"] == true && med["i8_gemm_tier"] == "fast");
  CHECK(resolve_tuning(*m, m5, "quality", false)["i8_gemm"] == false);
  // Before M5: no int8 at all.
  CHECK(resolve_tuning(*m, TuningContext{}, "speed", false)["i8_gemm"] ==
        false);
  CHECK(!fast.contains("loras") && !fast.contains("dits"));
  std::vector<std::string> keys;
  const Json opts = tuning_options(*m, m5, "speed", false);
  for (const auto& o : opts["options"]) {
    keys.push_back(o["key"].get<std::string>());
  }
  CHECK(std::ranges::find(keys, "i8_gemm_tier") != keys.end());
  CHECK(std::ranges::find(keys, "loras") == keys.end());
  // Auto's second song model, its family listed.
  bool listed = false;
  for (const auto& f : c->families()) {
    listed = listed || (f.id == "minimax-music3" &&
                        f.features == std::vector<std::string>{"audio-gen"});
  }
  CHECK(listed);
}

// ACE MUSIC V1 FLASH: a song from a description in sentences (needed)
// and lyrics or none, a score planned or not (no melody-only plan),
// decoded by its own folder. Auto's first song model. Its DiT's 15 steps
// at every preference, int8 Per Token on matrix cores at Fast and Med;
// its own options -- the language model's precision (Fast 4-bit, Med the
// release's own pick, Fine bf16) and the lyrics' language -- go on its
// model-config stage. Its family names the attribution its license asks.
TEST(models, ace_music_writes_a_song_from_a_description)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("ace-music-v1-flash");
  REQUIRE(m);
  CHECK(m->role == "audio" && m->has(Capability::TextToAudio));
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget<std::string>(vp, "decoder", "") == m->id);
  const Json sb = jget(vp, "song", Json::object());
  CHECK(jget<std::string>(sb, "style", "") == "caption");
  CHECK(!jget(sb, "lyrics_required", true) && jget(sb, "score", false));
  CHECK(jget(sb, "style_required", false));
  CHECK(jget(sb, "score_plans", Json()) == Json::array({"full", "off"}));
  CHECK(jget<std::string>(sb, "config_stage", "") ==
        "ace-music-model-config");
  CHECK(jget(vp, "sample_rate", 0) == 48000);
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(preset_steps(*m, p, false, false) == 15);
  }
  TuningContext m5;
  m5.matrix_cores = true;
  Json fast = resolve_tuning(*m, m5, "speed", false);
  CHECK(fast["i8_gemm"] == true && fast["i8_gemm_tier"] == "token");
  CHECK(fast["lm_weights"] == "bits4");
  Json med = resolve_tuning(*m, m5, "balanced", false);
  CHECK(med["lm_weights"] == "auto");
  Json fine = resolve_tuning(*m, m5, "quality", false);
  CHECK(fine["i8_gemm"] == false && fine["lm_weights"] == "bf16");
  CHECK(fine["language"] == "auto");
  std::vector<std::string> keys;
  const Json opts = tuning_options(*m, m5, "speed", false);
  for (const auto& o : opts["options"]) {
    keys.push_back(o["key"].get<std::string>());
  }
  for (const char* k : {"lm_weights", "language", "i8_gemm_tier",
                        "sage_attn"}) {
    CHECK(std::ranges::find(keys, k) != keys.end());
  }
  CHECK(std::ranges::find(keys, "loras") == keys.end());
  CHECK(c->auto_order("audio", "generate").front() == m->id);
  bool credited = false;
  for (const auto& f : c->families()) {
    credited = credited || (f.id == "ace-music" &&
                            f.credit_name == "ACE Music" &&
                            f.credit_url == "https://acemusic.ai");
  }
  CHECK(credited);
}

// MOSS-SOUNDEFFECT v2.0: a sound effect, not a song (catalog song.kind
// "effect") -- its caption the whole prompt, no lyrics or score, the
// Length row's seconds (Auto its 10), at most 30. 100 Euler steps at
// every preference, its DiT int8 on matrix cores at Fast (Per Token) and
// Med (Fast); Custom's Guidance (cfg_scale) on generate-audio. Chosen by
// name: not in Auto's song list.
TEST(models, moss_soundeffect_is_a_sound_of_a_length)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("moss-soundeffect-v2");
  REQUIRE(m);
  CHECK(m->role == "audio" && m->has(Capability::TextToAudio));
  CHECK(!m->has(Capability::TextToSpeech));
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget<std::string>(vp, "decoder", "") == m->id);
  const Json sb = jget(vp, "song", Json::object());
  CHECK(jget<std::string>(sb, "kind", "") == "effect");
  CHECK(!jget(sb, "score", true) && jget(sb, "style_required", false));
  CHECK(jget(sb, "default_seconds", 0) == 10);
  CHECK(jget(vp, "max_seconds", 0) == 30);
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(preset_steps(*m, p, false, false) == 100);
  }
  TuningContext m5;
  m5.matrix_cores = true;
  Json fast = resolve_tuning(*m, m5, "speed", false);
  CHECK(fast["i8_gemm"] == true && fast["i8_gemm_tier"] == "token");
  Json med = resolve_tuning(*m, m5, "balanced", false);
  CHECK(med["i8_gemm_tier"] == "fast");
  CHECK(resolve_tuning(*m, m5, "quality", false)["i8_gemm"] == false);
  CHECK(fast["cfg_scale"] == 4.0);
  const auto& songs = c->auto_order("audio", "generate");
  CHECK(std::ranges::find(songs, m->id) == songs.end());
}

// One repo, two models: MiniMax-H3's partitions are installed apart.
TEST(models, a_subdir_is_its_own_install)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* fl = c->find("minimax-h3-fl2va");
  const auto* ref = c->find("minimax-h3-ref2va");
  REQUIRE(fl && ref);
  CHECK(fl->hf_path == ref->hf_path);
  auto root = test::temp_dir("models-subdir");
  fake_install(root, *fl);
  ModelStore store({root});
  CHECK(store.info(*fl).state == InstallState::Installed);
  CHECK(store.info(*ref).state != InstallState::Installed);
  CHECK(store.info(*fl).dir == root / fl->hf_path / "FL2VA");
}

// A one-file model whose file needs another beside it (catalog `beside`):
// Pika H3 Flex's adapter without its manifest -- a copy made before a
// member's copies brought sidecars -- ran as a plain LoRA, and a split
// clip's ranks sampled apart (tiles, a garbled sound). Without it the
// model is a download not finished, never installed.
TEST(models, a_file_without_what_it_needs_beside_it_is_partial)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  for (const char* id :
       {"minimax-h3-pika-flex", "minimax-h3-ref2va-pika-flex"}) {
    const auto* e = c->find(id);
    REQUIRE(e != nullptr);
    REQUIRE(e->beside.size() == 1);
    CHECK(e->beside[0] == "manifest.json");
    auto root = test::temp_dir("models-beside");
    const auto f = root / e->hf_path / e->file;
    std::filesystem::create_directories(f.parent_path());
    std::ofstream(f) << "x";
    {
      ModelStore store({root});
      CHECK(store.info(*e).state == InstallState::Partial);
    }
    std::ofstream(f.parent_path() / "manifest.json") << "{}";
    ModelStore store({root});
    CHECK(store.info(*e).state == InstallState::Installed);
    CHECK(store.info(*e).path() == f);
  }
}

// One folder, several single-file models: madebyollin's taehv holds the
// MiniMax H3 TAE beside Wan's. Each is installed by its own FILE, and
// that file -- not the folder, which names both -- is what the engine is
// given. The H3 Turbo LoRA is the same shape, and the model it runs with
// names it (an unknown adapter is refused).
TEST(models, a_file_is_its_own_install)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* h3 = c->find("taeh3");
  const auto* wan = c->find("taew2_1");
  REQUIRE(h3 && wan);
  CHECK(h3->hf_path == wan->hf_path);
  auto root = test::temp_dir("models-file");
  const auto dir = root / h3->hf_path;
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "taew2_1.safetensors") << "x";
  {
    ModelStore store({root});
    CHECK(store.info(*h3).state == InstallState::Missing);
    CHECK(store.info(*wan).state == InstallState::Installed);
    CHECK(store.info(*wan).path() == dir / "taew2_1.safetensors");
  }
  std::ofstream(dir / "taeh3.safetensors.part") << "x";
  {
    ModelStore store({root});
    CHECK(store.info(*h3).state == InstallState::Partial);
  }
  std::ofstream(dir / "taeh3.safetensors") << "x";
  ModelStore store({root});
  CHECK(store.info(*h3).state == InstallState::Installed);
  CHECK(store.info(*h3).path() == dir / "taeh3.safetensors");
  CHECK(!h3->fetch_variant.empty());

  const auto* fl = c->find("minimax-h3-fl2va");
  REQUIRE(fl);
  CHECK(c->find(jget<std::string>(
            jget(jget(fl->engine, "vpipe", Json::object()), "turbo",
                 Json::object()),
            "lora", "")) != nullptr);
  const Json turbo = {{"vpipe", {{"turbo", {{"lora", "nope"}}}}}};
  Json bad = {{"models", Json::array({{{"id", "v"}, {"hf_path", "o/v"},
                                       {"engine", turbo}}})}};
  CHECK(!Catalog::parse(bad).ok());
}

// Favor's options (models/tuning.h): what a preset settles, what this
// Mac and install can have, and the rules Custom's values are held to.
TEST(models, tuning_settles_presets_and_custom)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* h3 = c->find("minimax-h3-fl2va");
  REQUIRE(h3);
  TuningContext all;
  all.turbo_installed = all.hyperflow_installed = all.vdn_installed = true;
  all.matrix_cores = true;
  const auto dir = test::temp_dir("tuning");
  all.turbo_path = (dir / "turbo.safetensors").string();
  std::ofstream(all.turbo_path) << "x";
  const std::string eight = (dir / "fl2va-8step.safetensors").string();
  std::ofstream(eight) << "x";
  all.loras["minimax-h3-turbo-8step"] = {"FL2VA 8-step", eight};

  // Med (balanced): its table's 8-step Turbo LoRA -- first in the list,
  // on, its 8 steps at its video shift 6 -- Sol-Attn at tau 0, Sage and
  // int8 GEMMs; no MotionCache.
  Json v = resolve_tuning(*h3, all, "balanced", false);
  CHECK(v["steps"] == 8);
  REQUIRE(v["loras"].size() == 1);
  CHECK(v["loras"][0]["on"] == true);
  CHECK(v["loras"][0]["path"].get<std::string>().ends_with(
      "fl2va-8step.safetensors"));
  CHECK(v["i8_gemm"] == true && v["sage_attn"] == true);
  CHECK(v["sol_attn"] == true && v["sol_tau"] == 0.0);
  CHECK(v["motion_cache"] == false);
  CHECK(v["video_shift"] == 6 && v["audio_shift"] == 3);
  CHECK(!v.contains("shift"));

  // Turbo off -- unchecked, taken out, or an older "turbo": false -- with
  // no steps said: the model's own balanced count at its own shift; back
  // on, its 8.
  Json off = v["loras"];
  off[0]["on"] = false;
  const Json w = resolve_tuning(*h3, all, "balanced", false,
                                {{"loras", off}});
  CHECK(w["steps"] == 12 && w["video_shift"] == 12);
  CHECK(resolve_tuning(*h3, all, "balanced", false,
                       {{"loras", Json::array()}})["steps"] == 12);
  CHECK(resolve_tuning(*h3, all, "balanced", false,
                       {{"turbo", false}})["steps"] == 12);
  CHECK(resolve_tuning(*h3, all, "balanced", false,
                       {{"loras", Json::array()},
                        {"turbo", "minimax-h3-turbo-8step"}})["steps"] == 8);
  // HyperFlow takes a slot, not with Turbo, and runs its own 8; VDN
  // replaces Sol.
  v = resolve_tuning(*h3, all, "speed", false,
                     {{"hyperflow", true}, {"vdn", true},
                      {"sol_attn", true}, {"steps", 3}});
  CHECK(v["hyperflow"] == true && v["loras"][0]["on"] == false);
  CHECK(v["steps"] == 8);
  CHECK(v["vdn"] == true && v["sol_attn"] == false);
  // Held to the ranges; a value of the wrong kind is not taken.
  v = resolve_tuning(*h3, all, "balanced", false,
                     {{"steps", 500}, {"sol_tau", -2.0},
                      {"sage_attn", "yes"}});
  CHECK(v["steps"] == 100);
  CHECK(v["sol_tau"] == 0.0);
  CHECK(v["sage_attn"] == true);   // not taken: the preset's

  // What this Mac and install cannot have stays at the preset, and says
  // why.
  TuningContext bare;  // no adapters, no matrix cores
  v = resolve_tuning(*h3, bare, "balanced", false,
                     {{"hyperflow", true}, {"sage_attn", true}});
  CHECK(v["hyperflow"] == false && v["sage_attn"] == false);
  CHECK(v["loras"].empty() && v["steps"] == 12);
  CHECK(v["i8_gemm"] == false);
  const Json opts = tuning_options(*h3, bare, "balanced", false);
  auto opt = [&](const char* k) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == k) {
        return o;
      }
    }
    return Json();
  };
  CHECK(opt("hyperflow")["available"] == false);
  CHECK(opt("hyperflow")["why"] == "not-installed");
  CHECK(opt("sage_attn")["why"] == "needs-matrix-cores");
  CHECK(opt("hyperflow")["fixes"]["steps"] == 8);
  CHECK(opt("loras")["steps_on"] == 6 && opt("loras")["steps_off"] == 12);
  CHECK(opt("loras")["slots"] == kLoraSlots);
  CHECK(opt("sol_tau")["needs"] == "sol_attn");
  // The Neural Engine: offered to every family, off; its q|k|v projection
  // only with its feed-forward.
  CHECK(opt("ane_ffn")["available"] == true);
  CHECK(opt("ane_qkv")["needs"] == "ane_ffn");
  v = resolve_tuning(*h3, all, "balanced", false, {{"ane_qkv", true}});
  CHECK(v["ane_ffn"] == false && v["ane_qkv"] == false);
  v = resolve_tuning(*h3, all, "balanced", false,
                     {{"ane_ffn", true}, {"ane_qkv", true}});
  CHECK(v["ane_ffn"] == true && v["ane_qkv"] == true);
  // Before M5 (no matrix cores), with a Neural Engine and at most 20 GPU
  // cores, Fast and Med lend the ANE the feed-forward: a picture model
  // its q|k|v projection too, MiniMax H3 only with 24 GB; Fine never.
  TuningContext m4 = bare;
  m4.ane_cores = 16;
  m4.gpu_cores = 10;
  m4.ram_gb = 16;
  v = resolve_tuning(*h3, m4, "speed", false);
  CHECK(v["ane_ffn"] == true && v["ane_qkv"] == false);
  m4.ram_gb = 24;
  v = resolve_tuning(*h3, m4, "balanced", false);
  CHECK(v["ane_ffn"] == true && v["ane_qkv"] == true);
  v = resolve_tuning(*h3, m4, "quality", false);
  CHECK(v["ane_ffn"] == false && v["ane_qkv"] == false);
  m4.ram_gb = 16;
  const ModelEntry* krea2 = c->find("krea2-turbo");
  const ModelEntry* yue2 = c->find("yue2-3b");
  REQUIRE(krea2 && yue2);
  for (const char* pref : {"speed", "balanced"}) {
    v = resolve_tuning(*krea2, m4, pref, false);
    CHECK(v["ane_ffn"] == true && v["ane_qkv"] == true);
  }
  v = resolve_tuning(*yue2, m4, "speed", false);  // a feed-forward only
  CHECK(v["ane_ffn"] == true && v["ane_qkv"] == false);
  // Custom can still take it off -- the q|k|v projection with it.
  v = resolve_tuning(*krea2, m4, "speed", false, {{"ane_ffn", false}});
  CHECK(v["ane_ffn"] == false && v["ane_qkv"] == false);
  // More GPU cores, no Neural Engine, or matrix cores (M5): the GPU's.
  TuningContext pro = m4;
  pro.gpu_cores = 30;
  TuningContext no_ane = m4;
  no_ane.ane_cores = 0;
  TuningContext m5 = m4;
  m5.matrix_cores = true;
  for (const TuningContext* t : {&pro, &no_ane, &m5}) {
    v = resolve_tuning(*krea2, *t, "speed", false);
    CHECK(v["ane_ffn"] == false && v["ane_qkv"] == false);
  }

  // Pictures: no MotionCache, no adapter to turn on; Sol only where
  // vpipe applies it; a shift only where there is a scheduler.
  const auto image = [&](const char* id) {
    const ModelEntry* m = c->find(id);
    CHECK(m != nullptr);
    return m ? tuning_options(*m, all, "balanced", false) : Json::object();
  };
  const Json krea = image("krea2-turbo");
  CHECK(!krea["values"].contains("motion_cache"));
  CHECK(krea["values"]["shift"] == 0.3);
  CHECK(krea["values"]["loras"].empty());
  bool sol = false, shift = true;
  // Bound first: a range-for over part of a temporary dangles.
  const Json qwen = image("qwen-image-2.1");
  const Json flux = image("flux2-klein-9b");
  for (const auto& o : qwen["options"]) {
    if (o["key"] == "sol_attn") {
      sol = o["available"].get<bool>();
    }
  }
  for (const auto& o : flux["options"]) {
    if (o["key"] == "shift") {
      shift = o["available"].get<bool>();
    }
  }
  CHECK(!sol);
  CHECK(!shift);
}

// FAVOR's presets as the catalog's tables say (DESIGN §10a): int8 GEMMs on
// Fast and Med wherever the GPU has matrix cores; Krea 2's attention per
// preset -- Fast's Sol only where there are none -- and Fine's 12 plain
// steps; MiniMax H3's adapters by preset -- the first installed
// candidate, else none, NEEDED -- its int8 P*V and tiers, Fine's
// MotionCache; Qwen-Image 2.1's Turbo LoRA on Fast with Sage and the
// int8s, 25 and 40 steps without.
TEST(models, favor_presets_follow_the_catalog)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto dir = test::temp_dir("favor");
  const auto file = [&](const char* name) {
    const auto p = (dir / name).string();
    std::ofstream(p) << "x";
    return p;
  };
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;   // no matrix cores
  const auto v = [&](const char* id, const TuningContext& ctx,
                     const char* p) {
    return resolve_tuning(*c->find(id), ctx, p, false);
  };
  // Every model with int8 GEMMs: Fast and Med take them on an M5, none
  // without matrix cores.
  for (const char* id : {"z-image-turbo", "flux2-klein-9b", "yue2-3b"}) {
    CHECK(v(id, m5, "speed")["i8_gemm"] == true);
    CHECK(v(id, m5, "balanced")["i8_gemm"] == true);
    CHECK(v(id, m4, "speed")["i8_gemm"] == false);
  }
  // Krea 2 Turbo: Fast 6 steps, Sage with its int8 P*V, int8 Per Token
  // -- no Sol on an M5.
  Json k = v("krea2-turbo", m5, "speed");
  CHECK(k["steps"] == 6 && k["sol_attn"] == false);
  CHECK(k["sage_attn"] == true && k["sage_pv8"] == true);
  CHECK(k["i8_gemm"] == true && k["i8_gemm_tier"] == "token");
  k = v("krea2-turbo", m5, "balanced");
  CHECK(k["sol_attn"] == false && k["sage_attn"] == true);
  CHECK(k["i8_gemm"] == true);
  k = v("krea2-turbo", m5, "quality");
  CHECK(k["steps"] == 12);
  CHECK(k["sol_attn"] == false && k["sage_attn"] == false);
  CHECK(k["i8_gemm"] == false);
  // ... and on a Mac without matrix cores, Sage and int8 stay off: Fast
  // its 6 steps with Sol in their place (its `without_matrix_cores`).
  k = v("krea2-turbo", m4, "speed");
  CHECK(k["steps"] == 6);
  CHECK(k["sol_attn"] == true && k["sol_tau"] == 0.0);
  CHECK(k["sage_attn"] == false && k["sage_pv8"] == false);
  CHECK(k["i8_gemm"] == false && k["i8_gemm_tier"] == "accurate");
  k = v("krea2-turbo", m4, "balanced");
  CHECK(k["steps"] == 8 && k["sol_attn"] == false);

  // MiniMax H3 FL2VA: Fast is its 4-step adapter on every Mac, whatever
  // its memory -- TaoMate's METHOD only when Custom asks for it.
  const ModelEntry& fl = *c->find("minimax-h3-fl2va");
  TuningContext h = m5;
  h.ram_gb = 24;
  CHECK(missing_loras(fl, h, "speed").size() == 1);   // the 4-step
  CHECK(missing_loras(fl, h, "quality").empty());     // Fine needs none
  h.loras["minimax-h3-turbo-4step"] = {"4-step", file("four.safetensors")};
  h.taomate_installed = true;
  h.loras["minimax-h3-turbo-3step"] = {"TaoMate", file("tao.safetensors")};
  CHECK(missing_loras(fl, h, "speed").empty());
  Json f;
  for (std::uint32_t gb : {16u, 24u, 64u}) {
    h.ram_gb = gb;
    f = resolve_tuning(fl, h, "speed", false);
    CHECK(f["steps"] == 4 && f["video_shift"] == 6);
    CHECK(f["loras"][0]["path"].get<std::string>().ends_with(
        "four.safetensors"));
    CHECK(f["loras"][0]["on"] == true);
    CHECK(f["sol_attn"] == true && f["sol_tau"] == 1.0);
    CHECK(f["sage_attn"] == true && f["i8_gemm"] == true);
    // ...Sage's int8 P*V, on the prompt's and soundtrack's rows too, and
    // int8 Per Token.
    CHECK(f["sage_pv8"] == true && f["sage_pv8_all_rows"] == true);
    CHECK(f["i8_gemm_tier"] == "token");
    CHECK(f["ane_ffn"] == false && f["taomate"] == false);
  }
  {
    // Med: Sage without its int8 P*V (an artifact over a long clip,
    // 2026-10-23), int8 Accurate.
    TuningContext h8 = h;
    h8.loras["minimax-h3-turbo-8step"] = {"8-step",
                                          file("eight.safetensors")};
    const Json m = resolve_tuning(fl, h8, "balanced", false);
    CHECK(m["sage_attn"] == true && m["sage_pv8"] == false);
    CHECK(m["sage_pv8_all_rows"] == false);
    CHECK(m["i8_gemm"] == true && m["i8_gemm_tier"] == "accurate");
  }
  // TaoMate when asked, in its own schedule, the Turbo LoRA and what it
  // replaces off...
  f = resolve_tuning(fl, h, "speed", false,
                     {{"taomate", true}, {"hyperflow", true}});
  CHECK(f["taomate"] == true && f["hyperflow"] == false);
  CHECK(f["steps"] == 3 && f["video_shift"] == 12 && f["audio_shift"] == 3);
  CHECK(f["loras"][0]["on"] == false);
  CHECK(f["taomate_lora"] == false);
  // ...or its adapter as a plain LoRA: still 3 steps at TaoMate's shifts
  // (a video shift asked for otherwise does not hold), the Turbo LoRA off;
  // never without TaoMate itself.
  f = resolve_tuning(fl, h, "speed", false,
                     {{"taomate", true}, {"taomate_lora", true},
                      {"video_shift", 6}});
  CHECK(f["taomate"] == true && f["taomate_lora"] == true);
  CHECK(f["steps"] == 3 && f["video_shift"] == 12 && f["audio_shift"] == 3);
  CHECK(f["loras"][0]["on"] == false);
  f = resolve_tuning(fl, h, "speed", false, {{"taomate_lora", true}});
  CHECK(f["taomate"] == false && f["taomate_lora"] == false);
  CHECK(f["steps"] == 4 && f["video_shift"] == 6);
  {
    bool listed = false;
    const Json fo = tuning_options(fl, h, "speed", false);
    for (const auto& o : fo["options"]) {
      if (o["key"] == "taomate_lora") {
        listed = true;
        CHECK(jget<std::string>(o, "needs", "") == "taomate");
      }
    }
    CHECK(listed);
  }
  // Not for a clip continued THROUGH its tail (FL2VA's guide, DESIGN
  // §4e): vpipe drops the guide beside TaoMate, so it is not offered --
  // nor its adapter alone -- whatever Custom says.
  {
    TuningContext hc = h;
    hc.continuation = true;
    const Json cf = resolve_tuning(fl, hc, "speed", false,
                                   {{"taomate", true},
                                    {"taomate_lora", true}});
    CHECK(cf["taomate"] == false && cf["taomate_lora"] == false);
    CHECK(cf["steps"] == 4 && cf["loras"][0]["on"] == true);
    int said = 0;
    const Json opts = tuning_options(fl, hc, "speed", false);
    for (const auto& o : opts["options"]) {
      if (o["key"] == "taomate" || o["key"] == "taomate_lora") {
        CHECK(!jget(o, "available", true));
        CHECK(jget<std::string>(o, "why", "") == "continues-through");
        ++said;
      }
    }
    CHECK(said == 2);
  }
  // ...where it needs no Turbo LoRA, even with none here; without it, Fast
  // needs its 4-step -- not 8 plain steps at TaoMate's shifts.
  h.loras.erase("minimax-h3-turbo-4step");
  CHECK(missing_loras(fl, h, "speed", {{"taomate", true}}).empty());
  CHECK(missing_loras(fl, h, "speed").size() == 1);
  CHECK(missing_loras(fl, h, "speed", {{"taomate", false}}).size() == 1);
  // HyperFlow asked for takes the Turbo LoRA's slot: none to download --
  // where HyperFlow is here.
  CHECK(missing_loras(fl, h, "speed", {{"hyperflow", true}}).size() == 1);
  h.hyperflow_installed = true;
  CHECK(missing_loras(fl, h, "speed", {{"hyperflow", true}}).empty());
  h.hyperflow_installed = false;
  // Before M5 (no matrix cores) with a Neural Engine: Fast the same 4-step
  // LoRA and Sol, the ANE's feed-forward in place of int8 GEMMs (and Sage)
  // -- as Med lends it, its q|k|v projection too from 24 GB.
  TuningContext a = m4;
  a.ane_cores = 16;
  a.gpu_cores = 10;
  a.ram_gb = 24;
  a.loras["minimax-h3-turbo-4step"] = {"4-step", file("four.safetensors")};
  a.loras["minimax-h3-turbo-8step"] = {"8-step", file("eight.safetensors")};
  f = resolve_tuning(fl, a, "speed", false);
  CHECK(f["steps"] == 4 && f["video_shift"] == 6);
  CHECK(f["loras"][0]["on"] == true);
  CHECK(f["sol_attn"] == true && f["sol_tau"] == 1.0);
  CHECK(f["sage_attn"] == false && f["i8_gemm"] == false);
  CHECK(f["sage_pv8"] == false && f["sage_pv8_all_rows"] == false);
  CHECK(f["i8_gemm_tier"] == "accurate");
  CHECK(f["ane_ffn"] == true && f["ane_qkv"] == true);
  const Json med = resolve_tuning(fl, a, "balanced", false);
  CHECK(med["ane_ffn"] == f["ane_ffn"] && med["ane_qkv"] == f["ane_qkv"]);
  CHECK(med["i8_gemm"] == false);
  // Fine: no adapter, Sage, int8, MotionCache; no Sol.
  h.turbo_installed = true;
  h.turbo_path = file("six.safetensors");
  f = resolve_tuning(fl, h, "quality", false);
  CHECK(f["steps"] == 25);
  CHECK(f["loras"].size() == 1 && f["loras"][0]["on"] == false);
  CHECK(f["sage_attn"] == true && f["i8_gemm"] == true);
  CHECK(f["motion_cache"] == true && f["sol_attn"] == false);
  // Ref2VA: its own 4-step on Fast (the model's shifts).
  const ModelEntry& rf = *c->find("minimax-h3-ref2va");
  TuningContext r = m5;
  r.loras["minimax-h3-ref2va-turbo-4step"] = {"4-step",
                                              file("r4.safetensors")};
  f = resolve_tuning(rf, r, "speed", false);
  CHECK(f["steps"] == 4 && f["video_shift"] == 12);
  CHECK(f["sage_pv8"] == true && f["sage_pv8_all_rows"] == true);
  CHECK(f["i8_gemm_tier"] == "token");
  CHECK(missing_loras(rf, r, "balanced").size() == 1);
  f = resolve_tuning(rf, r, "balanced", false);
  CHECK(f["sage_pv8"] == false && f["sage_pv8_all_rows"] == false);
  CHECK(f["i8_gemm_tier"] == "accurate");

  // Qwen-Image 2.1: Fast needs its Turbo LoRA; Med 25, Fine 40, plain.
  const ModelEntry& q = *c->find("qwen-image-2.1");
  CHECK(missing_loras(q, m5, "speed").size() == 1);
  Json qv = resolve_tuning(q, m5, "balanced", false);
  CHECK(qv["steps"] == 25 && qv["i8_gemm"] == true);
  qv = resolve_tuning(q, m5, "quality", true);   // an edit too
  CHECK(qv["steps"] == 40 && qv["i8_gemm"] == true);
  TuningContext qt = m5;
  qt.loras["qwen-image-21-turbo"] = {"Qwen turbo", file("q.safetensors")};
  qv = resolve_tuning(q, qt, "speed", false);
  CHECK(qv["steps"] == 6 && qv["loras"][0]["on"] == true);
  // ...with Sage, int8 Per Token and the VAE's int8 at Fast.
  CHECK(qv["sage_attn"] == true && qv["sage_pv8"] == false);
  CHECK(qv["i8_gemm"] == true && qv["i8_gemm_tier"] == "token");
  CHECK(qv["vae_i8_gemm"] == true && qv["vae_i8_gemm_tier"] == "fast");
  qv = resolve_tuning(q, qt, "balanced", false);
  CHECK(qv["sage_attn"] == false && qv["vae_i8_gemm"] == false);
  // What the panel and the app are told.
  const Json opts = tuning_options(q, qt, "speed", false);
  CHECK(opts["turbo"]["name"] == "Qwen turbo");
  CHECK(opts["missing"].empty());

  // Qwen-Image 2.1 Turbo: a checkpoint distilled to a schedule of its own
  // -- its 8 steps whatever is preferred, edits too, and no LoRA to need.
  // Favor moves its arithmetic (int8 GEMMs on Fast and Med, none on
  // Fine); Custom offers no steps.
  const ModelEntry& t8 = *c->find("qwen-image-2.1-turbo");
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(missing_loras(t8, m5, p).empty());
    CHECK(preset_steps(t8, p, false, false) == 8);
    CHECK(preset_steps(t8, p, true, false) == 8);
  }
  Json tv = resolve_tuning(t8, m5, "speed", false);
  CHECK(tv["i8_gemm"] == true && tv["i8_gemm_tier"] == "token");
  CHECK(tv["sage_attn"] == true);
  CHECK(tv["vae_i8_gemm"] == true && tv["vae_i8_gemm_tier"] == "fast");
  // Before M5 none of them: Sage and the int8s need matrix cores.
  tv = resolve_tuning(t8, m4, "speed", false);
  CHECK(tv["sage_attn"] == false && tv["i8_gemm"] == false);
  CHECK(tv["i8_gemm_tier"] == "accurate" && tv["vae_i8_gemm"] == false);
  CHECK(tv["vae_i8_gemm_tier"] == "accurate");
  tv = resolve_tuning(t8, m5, "balanced", true);
  CHECK(tv["i8_gemm"] == true);
  tv = resolve_tuning(t8, m5, "quality", false);
  CHECK(tv["i8_gemm"] == false);
  bool offers_steps = false;
  const Json t8opts = tuning_options(t8, m5, "balanced", false);
  for (const auto& o : t8opts["options"]) {
    offers_steps = offers_steps || o["key"] == "steps";
  }
  CHECK(!offers_steps);
}

// The int8 GEMMs' TIER (vpipe's i8_gemm_tier): a choice, offered only
// where the catalog names it -- the DiTs vpipe implements the tiers for,
// Qwen-Image 2.1 (and its Turbo), MiniMax H3, Krea 2, FLUX.2 klein and
// Z-Image; not FLUX.3 Klein's -- refining int8 GEMM, accurate unless
// asked; a value it does not list is not taken, a Mac without matrix
// cores keeps it at accurate, and so does the Neural Engine's
// feed-forward (vpipe runs the tiers off its route). A preset's table
// may name one: Fast runs Per Token (Qwen-Image 2.1 and its Turbo,
// MiniMax H3, Krea 2), Krea 2's Med too.
// A clip past its trained size is regenerated by the model's REFINER
// (DESIGN §4q): where it runs here (TuningContext::refiner), its options
// are offered in the model's Custom after "regenerate_" -- preset at the
// refiner's own values (Settings › Upscaling's), what refers to another
// referring to it so -- and its Fast Decoder only with its download.
// Pika H3 Flex (DESIGN §4c, vpipe 24246ed1): a switch of its own for
// either partition, listed above TaoMate's -- off in every preset; on,
// its adapter in the Turbo LoRA's slot at its six steps and shifts 12 /
// 3, HyperFlow, TaoMate and MotionCache off. It needs no Turbo LoRA.
TEST(models, pika_h3_flex_runs_its_six_steps)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto dir = test::temp_dir("pika");
  const auto file = [&](const char* name) {
    const auto p = (dir / name).string();
    std::ofstream(p) << "x";
    return p;
  };
  const ModelEntry& fl = *c->find("minimax-h3-fl2va");
  const ModelEntry& ref = *c->find("minimax-h3-ref2va");
  CHECK(jget<std::string>(jget(jget(fl.engine, "vpipe", Json::object()),
                               "pika_flex", Json::object()),
                          "lora", "") == "minimax-h3-pika-flex");
  CHECK(c->find("minimax-h3-ref2va-pika-flex") != nullptr);
  TuningContext h;
  h.matrix_cores = true;
  h.ram_gb = 64;
  h.loras["minimax-h3-turbo-4step"] = {"4-step", file("four.safetensors")};
  h.taomate_installed = true;
  h.hyperflow_installed = true;
  const auto keys = [&](const ModelEntry& m, const TuningContext& ctx) {
    std::vector<std::string> out;
    const Json t = tuning_options(m, ctx, "speed", false);
    for (const auto& o : t["options"]) {
      out.push_back(o["key"].get<std::string>());
    }
    return out;
  };
  // Listed, not installed: offered off, with why.
  {
    const Json t = tuning_options(fl, h, "speed", false);
    for (const auto& o : t["options"]) {
      if (o["key"] == "pika_flex") {
        CHECK(o["available"] == false && o["why"] == "not-installed");
        CHECK(o["fixes"]["steps"] == 6);
      }
    }
    CHECK(t["values"]["pika_flex"] == false);
  }
  // Above TaoMate (after HyperFlow), on either partition.
  const auto order = keys(fl, h);
  const auto at = [&](const char* k) {
    return std::ranges::find(order, k) - order.begin();
  };
  CHECK(at("hyperflow") < at("pika_flex"));
  CHECK(at("pika_flex") < at("taomate"));
  const auto rorder = keys(ref, h);
  CHECK(std::ranges::find(rorder, "pika_flex") != rorder.end());
  // Installed, no preset turns it on.
  h.pika_installed = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(resolve_tuning(fl, h, p, false)["pika_flex"] == false);
  }
  // On: six steps at 12 / 3 whatever was asked, the Turbo LoRA off, and
  // what it excludes.
  Json f = resolve_tuning(fl, h, "speed", false,
                          {{"pika_flex", true}, {"hyperflow", true},
                           {"taomate", true}, {"motion_cache", true},
                           {"steps", 20}, {"video_shift", 6}});
  CHECK(f["pika_flex"] == true);
  CHECK(f["hyperflow"] == false && f["taomate"] == false);
  CHECK(f["motion_cache"] == false);
  CHECK(f["steps"] == 6 && f["video_shift"] == 12 && f["audio_shift"] == 3);
  CHECK(f["loras"][0]["on"] == false);
  // ...where TaoMate on keeps it off.
  f = resolve_tuning(fl, h, "speed", false, {{"taomate", true}});
  CHECK(f["taomate"] == true && f["pika_flex"] == false);
  // It needs no Turbo LoRA, even with none here.
  h.loras.erase("minimax-h3-turbo-4step");
  CHECK(missing_loras(fl, h, "speed", {{"pika_flex", true}}).empty());
  CHECK(missing_loras(fl, h, "speed").size() == 1);
  // Ref2VA's, the same rules.
  f = resolve_tuning(ref, h, "balanced", false, {{"pika_flex", true}});
  CHECK(f["pika_flex"] == true && f["steps"] == 6);
}

// AnyFlow 2.0 (NVlabs; dc-ai/AnyFlow2-LoRA-Collections): Custom's
// switch on either partition, an adapter whose inference.yml beside it
// states its grid -- four Euler steps at shifts 12 / 3 -- offered once
// downloaded, no preset turning it on. On: its four steps, the Turbo LoRA
// off, the other samplers of their own, MotionCache and VDN excluded, and
// no Turbo LoRA to download; partial without its inference.yml.
TEST(models, anyflow2_runs_its_four_steps)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto dir = test::temp_dir("anyflow2");
  const auto file = [&](const char* name) {
    const auto p = (dir / name).string();
    std::ofstream(p) << "x";
    return p;
  };
  const ModelEntry& fl = *c->find("minimax-h3-fl2va");
  const ModelEntry& ref = *c->find("minimax-h3-ref2va");
  const auto lora_of = [](const ModelEntry& m) {
    return jget<std::string>(jget(jget(m.engine, "vpipe", Json::object()),
                                  "anyflow2", Json::object()),
                             "lora", "");
  };
  CHECK(lora_of(fl) == "minimax-h3-anyflow2");
  CHECK(lora_of(ref) == "minimax-h3-ref2va-anyflow2");
  TuningContext h;
  h.matrix_cores = true;
  h.ram_gb = 64;
  h.loras["minimax-h3-turbo-4step"] = {"4-step", file("four.safetensors")};
  h.taomate_installed = true;
  h.hyperflow_installed = true;
  h.pika_installed = true;
  {
    const Json t = tuning_options(fl, h, "speed", false);
    bool seen = false;
    for (const auto& o : t["options"]) {
      if (o["key"] == "anyflow2") {
        seen = true;
        CHECK(o["available"] == false && o["why"] == "not-installed");
        CHECK(o["fixes"]["steps"] == 4);
      }
    }
    CHECK(seen && t["values"]["anyflow2"] == false);
  }
  h.anyflow2_installed = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(resolve_tuning(fl, h, p, false)["anyflow2"] == false);
  }
  Json f = resolve_tuning(fl, h, "quality", false,
                          {{"anyflow2", true}, {"hyperflow", true},
                           {"taomate", true},
                           {"motion_cache", true}, {"vdn", true},
                           {"steps", 20}, {"video_shift", 6}});
  CHECK(f["anyflow2"] == true);
  CHECK(f["hyperflow"] == false && f["pika_flex"] == false &&
        f["taomate"] == false && f["motion_cache"] == false &&
        f["vdn"] == false);
  CHECK(f["steps"] == 4 && f["video_shift"] == 12 && f["audio_shift"] == 3);
  for (const auto& l : f["loras"]) {
    CHECK(l["on"] == false);
  }
  // At Fast, the preset's Turbo LoRA turned off in its place.
  f = resolve_tuning(fl, h, "speed", false, {{"anyflow2", true}});
  CHECK(f["anyflow2"] == true && f["steps"] == 4);
  CHECK(!f["loras"].empty() && f["loras"][0]["on"] == false);
  // Pika on keeps it off.
  f = resolve_tuning(fl, h, "speed", false, {{"pika_flex", true}});
  CHECK(f["pika_flex"] == true && f["anyflow2"] == false);
  h.loras.erase("minimax-h3-turbo-4step");
  CHECK(missing_loras(fl, h, "speed", {{"anyflow2", true}}).empty());
  f = resolve_tuning(ref, h, "speed", false, {{"anyflow2", true}});
  CHECK(f["anyflow2"] == true && f["steps"] == 4);
  // Its inference.yml beside it, or the download is not finished.
  for (const char* id : {"minimax-h3-anyflow2", "minimax-h3-ref2va-anyflow2"}) {
    const auto* e = c->find(id);
    REQUIRE(e != nullptr);
    REQUIRE(e->beside.size() == 1);
    CHECK(e->beside[0] == "inference.yml");
    auto root = test::temp_dir("anyflow2-beside");
    const auto pt = root / e->hf_path / e->file;
    std::filesystem::create_directories(pt.parent_path());
    std::ofstream(pt) << "x";
    {
      ModelStore store({root});
      CHECK(store.info(*e).state == InstallState::Partial);
    }
    std::ofstream(pt.parent_path() / "inference.yml") << "name: x\n";
    ModelStore store({root});
    CHECK(store.info(*e).state == InstallState::Installed);
    CHECK(store.info(*e).path() == pt);
  }
}

// TWO PASSES (MiniMax H3's FL2VA and Ref2VA): a switch no preset turns
// on; the first way of enlarging that is here by default; a second pass's
// sigmas start below 1 and set its steps and noise; a Turbo LoRA moved to
// the second pass leaves the draft the model's own steps.
TEST(models, two_passes_have_a_second_pass_of_their_own)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& m = *c->find("minimax-h3-ref2va");
  TuningContext h;
  h.matrix_cores = true;
  h.ram_gb = 64;
  h.two_pass = true;
  h.hyperflow_installed = true;
  Json on = {{"two_pass", true}};
  CHECK(resolve_tuning(m, h, "speed", false, on)["two_pass"] == false);
  h.two_pass_upscalers = {"ultrasharp"};
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(resolve_tuning(m, h, p, false)["two_pass"] == false);
  }
  Json f = resolve_tuning(m, h, "quality", false, on);
  CHECK(f["two_pass"] == true && f["two_pass_upscaler"] == "ultrasharp");
  CHECK(f["two_pass_steps"] == 3 && f["two_pass_noise"] == 0.64 &&
        f["two_pass_scale"] == 0.8);
  h.two_pass_upscalers.insert("latent");
  CHECK(resolve_tuning(m, h, "quality", false, on)["two_pass_upscaler"] ==
        "latent");
  // HyperFlow's adapter runs in both, its grid saying where the second
  // starts; a method whose grid the engine cannot carry on gives way.
  on["hyperflow"] = true;
  Json t = tuning_options(m, h, "quality", false, on);
  f = t["values"];
  CHECK(f["two_pass"] == true && f["hyperflow"] == true);
  CHECK(t["set_by"]["two_pass_noise"] == "hyperflow");
  on.erase("hyperflow");
  on["pika_flex"] = true;
  h.pika_installed = true;
  CHECK(resolve_tuning(m, h, "quality", false, on)["pika_flex"] == false);
  h.two_pass_grids = true;
  CHECK(resolve_tuning(m, h, "quality", false, on)["pika_flex"] == true);
  on.erase("pika_flex");
  on["two_pass_sigmas"] = "[0.7, 0.4, 0]";
  on["video_sigmas"] = "0.7, 0.4, 0";  // a whole denoise starts at 1
  f = resolve_tuning(m, h, "quality", false, on);
  CHECK(f["two_pass_sigmas"] == "0.7,0.4,0" && f["two_pass_steps"] == 2 &&
        f["two_pass_noise"] == 0.7);
  CHECK(f["video_sigmas"] == "");
  h.continuation = true;
  CHECK(resolve_tuning(m, h, "quality", false, on)["two_pass"] == false);
  h.continuation = false;
  const std::filesystem::path dir = test::temp_dir("two-pass-turbo");
  const std::filesystem::path file = dir / "turbo.safetensors";
  std::ofstream(file) << "w";
  h.loras["minimax-h3-ref2va-turbo-4step"] = {"4-step", file.string()};
  f = resolve_tuning(m, h, "speed", false, {{"two_pass", true}});
  REQUIRE(f["loras"].size() >= 1);
  CHECK(f["loras"][0]["on"] == true && f["steps"] == 4);
  // In both passes: 0.6 of its strength in the second.
  CHECK(std::abs(jget(f["loras"][0], "second_scale", 0.0) - 0.6) < 1e-9);
  CHECK(!resolve_tuning(m, h, "speed", false)["loras"][0].contains(
      "second_scale"));
  Json ls = f["loras"];
  ls[0]["pass"] = 2;
  f = resolve_tuning(m, h, "speed", false,
                     {{"two_pass", true}, {"loras", ls}});
  CHECK(f["loras"][0]["on"] == true && f["loras"][0]["pass"] == 2);
  CHECK(f["steps"].get<int>() > 4);
  CHECK(!f["loras"][0].contains("second_scale"));
}

// TWO PASSES BY A REFINER: past the trained size, one here, on by itself
// from a 768 draft; off said of it holds, and a whole save from a smaller
// clip -- or from before there was a choice -- says nothing; a refiner
// not here, and either beside HyperFlow H3 Flash, is the model's own.
TEST(models, two_passes_are_a_refiners_past_the_trained_size)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& m = *c->find("minimax-h3-fl2va");
  TuningContext h;
  h.matrix_cores = true;
  h.ram_gb = 64;
  h.two_pass = h.two_pass_grids = true;
  h.two_pass_upscalers = {"latent"};
  h.refiner = c->find("open-h3-regenerate-2k");
  h.two_pass_refiners = {"regenerate"};
  h.flash_installed = h.pi_dit_installed = true;
  h.pi_adapters = {"4-dwd", "4"};
  const auto at = [&](const Json& over) {
    return resolve_tuning(m, h, "balanced", false, over);
  };
  Json f = at(Json::object());
  CHECK(f["two_pass"] == false && f["two_pass_by"] == "own");
  const Json small = f;
  h.past = true;
  f = at(Json::object());
  CHECK(f["two_pass"] == true && f["two_pass_by"] == "regenerate");
  CHECK(f["two_pass_size_by"] == "edge" && f["two_pass_edge"] == 768);
  CHECK(!own_two_pass(f));
  // Saved whole at a smaller size; an older save; off, said.
  CHECK(at(small) == f);
  CHECK(at({{"two_pass", false}, {"two_pass_scale", 0.6}}) == f);
  CHECK(at({{"two_pass", false}})["two_pass"] == false);
  Json off = f;
  off["two_pass"] = false;
  CHECK(at(off)["two_pass"] == false);
  CHECK(at(f) == f);
  // The model's own there, as asked; on alone says it too.
  CHECK(own_two_pass(at({{"two_pass", true}})));
  CHECK(own_two_pass(at({{"two_pass_by", "own"}})));
  CHECK(at({{"two_pass_by", "regenerate-ic"}})["two_pass_by"] ==
        "regenerate");
  // What makes a clip in one pass there still does.
  CHECK(at({{"pi_h3", true}})["two_pass"] == false);
  CHECK(at({{"pi_h3", true}, {"pi_h3_vae", true}})["two_pass"] == true);
  f = at({{"hyperflow_flash", true}});
  CHECK(f["two_pass"] == false);
  f = at({{"hyperflow_flash", true}, {"two_pass", true},
          {"two_pass_by", "regenerate"}});
  CHECK(own_two_pass(f) && f["hyperflow_flash"] == true);
  // The draft's size, either way said.
  CHECK(draft_size(at(Json::object()), 2560, 1440, 32) ==
        std::pair(1376, 768));
  CHECK(draft_size({{"two_pass_size_by", "ratio"}, {"two_pass_scale", 0.5}},
                   1440, 2560, 32) == std::pair(736, 1280));
  CHECK(draft_size({{"two_pass_size_by", "edge"}, {"two_pass_edge", 768}},
                   1280, 704, 32) == std::pair(1280, 704));
}

// DWD UltraFrame (Ref2VA's, vpipe 483e1b2a): Custom's switch, offered
// with its adapter, a pruned DiT and its upscaler here -- not on FL2VA,
// not for a continuation, no preset turning it on. On: the mode's steps
// (Fast 3, Cinema 4, Draft 2) at shifts 12 / 6, the Turbo LoRA off, the
// other samplers of their own and MotionCache excluded, and no LoRA to
// download.
TEST(models, ultraframe_is_refs_two_stage_switch)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& fl = *c->find("minimax-h3-fl2va");
  const ModelEntry& ref = *c->find("minimax-h3-ref2va");
  for (const char* id : {"minimax-h3-dwd-ultraframe",
                         "minimax-h3-ref2va-pruned-int8",
                         "minimax-h3-ref2va-pruned-bf16",
                         "minimax-h3-lms-upscaler"}) {
    CHECK(c->find(id) != nullptr);
  }
  TuningContext h;
  h.matrix_cores = true;
  h.ram_gb = 64;
  h.pika_installed = true;
  const auto offered = [&](const ModelEntry& m, const TuningContext& ctx,
                           const char* key) -> Json {
    const Json t = tuning_options(m, ctx, "speed", false);
    for (const auto& o : t["options"]) {
      if (o["key"] == key) return o;
    }
    return Json();
  };
  CHECK(offered(fl, h, "ultraframe").is_null());
  Json o = offered(ref, h, "ultraframe");
  REQUIRE(o.is_object());
  CHECK(o["available"] == false && o["why"] == "not-installed");
  h.ultraframe_installed = true;
  CHECK(offered(ref, h, "ultraframe")["available"] == true);
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(resolve_tuning(ref, h, p, false)["ultraframe"] == false);
  }
  Json f = resolve_tuning(ref, h, "speed", false,
                          {{"ultraframe", true}, {"pika_flex", true},
                           {"motion_cache", true}, {"steps", 20},
                           {"audio_shift", 3}});
  CHECK(f["ultraframe"] == true);
  CHECK(f["ultraframe_mode"] == "fast");
  // Its draft is its release's share -- an older save's two passes' share
  // is not it -- or the size said of it.
  CHECK(std::abs(f["two_pass_scale"].get<double>() - 0.5333333) < 1e-9);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"two_pass", false},
                      {"two_pass_scale", 0.8}});
  CHECK(std::abs(f["two_pass_scale"].get<double>() - 0.5333333) < 1e-9);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"two_pass", false},
                      {"two_pass_by", "own"}, {"two_pass_size_by", "edge"},
                      {"two_pass_edge", 640}});
  CHECK(f["two_pass_size_by"] == "edge" && f["two_pass_edge"] == 640);
  CHECK(f["pika_flex"] == false && f["motion_cache"] == false);
  CHECK(f["steps"] == 3 && f["video_shift"] == 12 && f["audio_shift"] == 6);
  for (const auto& l : f["loras"]) {
    CHECK(l["on"] == false);
  }
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"ultraframe_mode", "cinema"}});
  CHECK(f["ultraframe_mode"] == "cinema" && f["steps"] == 4);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"ultraframe_mode", "draft"}});
  CHECK(f["steps"] == 2);
  CHECK(missing_loras(ref, h, "speed", {{"ultraframe", true}}).empty());
  // What enlarges its draft: the latent upscaler, or a pixel upscaler
  // that is here -- one not here the latent's -- and the refine's noise
  // beside it: the mode's own, else as asked. The draft by the VAE is a
  // pixel upscaler's alone.
  f = resolve_tuning(ref, h, "speed", false, {{"ultraframe", true}});
  CHECK(f["ultraframe_upscaler"] == "latent" && f["ultraframe_noise"] == 0.72);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"ultraframe_mode", "draft"}});
  CHECK(f["ultraframe_noise"] == 0.9);
  const Json kand = {{"ultraframe", true},
                     {"ultraframe_upscaler", "kandinsky"}};
  f = resolve_tuning(ref, h, "speed", false, kand);
  CHECK(f["ultraframe_upscaler"] == "latent" && f["ultraframe_noise"] == 0.72);
  h.ultraframe_upscalers = {"kandinsky"};
  f = resolve_tuning(ref, h, "speed", false, kand);
  CHECK(f["ultraframe_upscaler"] == "kandinsky" &&
        f["ultraframe_noise"] == 0.72 && f["ultraframe_vae"] == false);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"ultraframe_vae", true},
                      {"ultraframe_upscaler", "kandinsky"}});
  CHECK(f["ultraframe_vae"] == true);
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true}, {"ultraframe_vae", true}});
  CHECK(!jget(f, "ultraframe_vae", false));
  f = resolve_tuning(ref, h, "speed", false,
                     {{"ultraframe", true},
                      {"ultraframe_upscaler", "kandinsky"},
                      {"ultraframe_noise", 0.7}});
  CHECK(f["ultraframe_noise"] == 0.7);
  // Not for a clip continued.
  h.continuation = true;
  CHECK(offered(ref, h, "ultraframe")["available"] == false);
  CHECK(resolve_tuning(ref, h, "speed", false,
                       {{"ultraframe", true}})["ultraframe"] == false);
}

// pi-H3 split over the int8 ConvRot pruned DiT: a rank cuts its codes
// on the Per Token tier alone, so the catalog names that tier by the DiT
// (`pi_h3.split_tier`) -- a DiT it names, and a tier H3 offers.
TEST(models, pi_h3_names_the_tier_its_int8_dit_splits_on)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& fl = *c->find("minimax-h3-fl2va");
  const Json pi = jget(jget(fl.engine, "vpipe", Json::object()), "pi_h3",
                       Json::object());
  const Json st = jget(pi, "split_tier", Json::object());
  REQUIRE(st.is_object() && !st.empty());
  for (const auto& [dit, tier] : st.items()) {
    CHECK(c->find(dit) != nullptr);
    CHECK(tier == "token");
  }
  CHECK(st.contains("minimax-h3-fl2va-pruned-int8"));
  CHECK(!st.contains("minimax-h3-fl2va-pruned-bf16"));
}

// HyperFlow H3 Flash split: its single files are int8 ConvRot too, read
// on a rank on a token tier alone -- each partition's `hyperflow_flash`
// names it beside the DiT it is.
TEST(models, hyperflow_flash_names_the_tier_it_splits_on)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  for (const char* id : {"minimax-h3-fl2va", "minimax-h3-ref2va"}) {
    const ModelEntry& m = *c->find(id);
    const Json fl = jget(jget(m.engine, "vpipe", Json::object()),
                         "hyperflow_flash", Json::object());
    CHECK(c->find(jget<std::string>(fl, "dit", "")) != nullptr);
    CHECK(jget<std::string>(fl, "split_tier", "") == "token");
  }
}

TEST(models, a_refiners_options_sit_in_its_models_custom)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& fl2va = *c->find("minimax-h3-fl2va");
  const ModelEntry* refiner = c->find("open-h3-regenerate-2k");
  REQUIRE(refiner != nullptr);
  TuningContext t;
  t.matrix_cores = true;
  auto find = [](const Json& all, const char* key) {
    for (const auto& o : all["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  // No refiner here: nothing of it.
  CHECK(find(tuning_options(fl2va, t, "balanced", false),
             "regenerate_i8_gemm").is_null());
  t.refiner = refiner;
  t.refiner_values = {{"i8_gemm", true}, {"i8_gemm_tier", "fast"}};
  const Json all = tuning_options(fl2va, t, "speed", false);
  const Json tier = find(all, "regenerate_i8_gemm_tier");
  REQUIRE(tier.is_object());
  CHECK(tier["type"] == "choice" && tier["needs"] == "regenerate_i8_gemm");
  CHECK(find(all, "regenerate_ane_ffn")["excludes"].is_null());
  CHECK(tier["withheld"] ==
        Json::object({{"regenerate_ane_ffn", Json::array({"fast"})}}));
  CHECK(find(all, "regenerate_ane_qkv")["needs"] == "regenerate_ane_ffn");
  CHECK(find(all, "regenerate_ane_int8")["needs"] == "regenerate_ane_ffn");
  CHECK(find(all, "regenerate_ane_int8")["follows"] ==
        "regenerate_i8_gemm_tier");
  CHECK(find(all, "regenerate_ane_int8_tier")["needs"] ==
        "regenerate_ane_int8");
  CHECK(find(all, "regenerate_steps").is_null());
  // Sol, Sage and its int8 P·V (vpipe's banded forward takes them),
  // each refining what it refines; off unless asked. Only what the
  // refiner takes: no MotionCache.
  CHECK(find(all, "regenerate_sol_tau")["needs"] == "regenerate_sol_attn");
  CHECK(find(all, "regenerate_sage_pv8")["needs"] ==
        "regenerate_sage_attn");
  CHECK(find(all, "regenerate_sage_pv8_all_rows").is_object());
  CHECK(find(all, "regenerate_sol_threshold")["needs"] ==
        "regenerate_sol_attn");
  CHECK(find(all, "regenerate_sol_tau")["schedule"] == true);
  CHECK(find(all, "regenerate_motion_cache").is_null());
  // Preset at the PREFERENCE's refine (FL2VA's `regenerate.presets`):
  // Fast Sol exact at 1.75 every step, Sage with its int8 P·V on the
  // video's rows alone, int8 Per Token -- the model's own Fast beside
  // it, its P·V on every row.
  const Json& fv = all["values"];
  CHECK(fv["regenerate_sol_attn"] == true);
  CHECK(fv["regenerate_sol_threshold"] == "exact");
  CHECK(fv["regenerate_sol_tau"] == 1.75);
  CHECK(fv["regenerate_sage_attn"] == true);
  CHECK(fv["regenerate_sage_pv8"] == true);
  CHECK(fv["regenerate_sage_pv8_all_rows"] == false);
  CHECK(fv["regenerate_i8_gemm"] == true);
  CHECK(fv["regenerate_i8_gemm_tier"] == "token");
  CHECK(fv["sage_pv8_all_rows"] == true);
  CHECK(fv["sol_threshold"] == "diag");
  // Med: 1.0, 1.0, 1.25 a step, int8 Fast, no int8 P·V; Fine: 0.75 each
  // step, int8 Accurate.
  const Json med = tuning_options(fl2va, t, "balanced", false)["values"];
  CHECK(med["regenerate_sol_threshold"] == "exact");
  CHECK(med["regenerate_sol_tau"] == "1,1,1.25");
  CHECK(med["regenerate_sage_attn"] == true);
  CHECK(med["regenerate_sage_pv8"] == false);
  CHECK(med["regenerate_i8_gemm_tier"] == "fast");
  const Json fine = tuning_options(fl2va, t, "quality", false)["values"];
  CHECK(fine["regenerate_sol_attn"] == true);
  CHECK(fine["regenerate_sol_tau"] == "0.75,0.75,0.75");
  CHECK(fine["regenerate_sage_attn"] == true);
  CHECK(fine["regenerate_i8_gemm"] == true);
  CHECK(fine["regenerate_i8_gemm_tier"] == "accurate");
  // What the tables leave out stays Settings' (the Fast Decoder below);
  // before an M5 Sage and int8 stay off, Sol exact as on one.
  TuningContext m4 = t;
  m4.matrix_cores = false;
  const Json old = tuning_options(fl2va, m4, "speed", false)["values"];
  CHECK(old["regenerate_sage_attn"] == false);
  CHECK(old["regenerate_i8_gemm"] == false);
  CHECK(old["regenerate_sol_threshold"] == "exact");
  CHECK(old["regenerate_sol_tau"] == 1.75);
  // Custom's own refine over the preset's.
  const Json mine = resolve_tuning(fl2va, t, "speed", false,
                                   {{"regenerate_sol_tau", "2, 1.5"},
                                    {"regenerate_sol_threshold", "diag"}});
  CHECK(mine["regenerate_sol_tau"] == "2,1.5");
  CHECK(mine["regenerate_sol_threshold"] == "diag");
  // Its Fast Decoder: not here, offered off; downloaded, taken.
  const Json fd = find(all, "regenerate_fast_decoder");
  CHECK(fd["available"] == false && fd["why"] == "not-installed");
  CHECK(resolve_tuning(fl2va, t, "speed", false,
                       {{"regenerate_fast_decoder", true}})
            ["regenerate_fast_decoder"] == false);
  t.fast_decoder_installed = true;
  CHECK(resolve_tuning(fl2va, t, "speed", false,
                       {{"regenerate_fast_decoder", true}})
            ["regenerate_fast_decoder"] == true);
  const Json sage = resolve_tuning(fl2va, t, "speed", false,
                                   {{"regenerate_sage_attn", true},
                                    {"regenerate_sage_pv8", true}});
  CHECK(sage["regenerate_sage_attn"] == true);
  CHECK(sage["regenerate_sage_pv8"] == true);
  // Custom's settled by the refine's own rules: beside the ANE's share
  // a per-token tier stays and the ANE's int8 runs it too; Fast goes
  // back to Accurate.
  Json v = resolve_tuning(fl2va, t, "speed", false,
                          {{"regenerate_ane_ffn", true},
                           {"regenerate_i8_gemm_tier", "token_plain"}});
  CHECK(v["regenerate_ane_ffn"] == true);
  CHECK(v["regenerate_i8_gemm_tier"] == "token_plain");
  CHECK(v["regenerate_ane_int8"] == true);
  CHECK(v["regenerate_ane_int8_tier"] == "token_plain");
  CHECK(v["ane_int8"] == false);  // the model's own, apart
  v = resolve_tuning(fl2va, t, "speed", false,
                     {{"regenerate_ane_ffn", true},
                      {"regenerate_i8_gemm_tier", "fast"}});
  CHECK(v["regenerate_i8_gemm_tier"] == "accurate");
  CHECK(v["regenerate_ane_int8"] == false);
  // The refiner's own list (Settings › Upscaling) has its Fast Decoder
  // as a switch of its own.
  CHECK(find(tuning_options(*refiner, t, "balanced", false),
             "fast_decoder")["available"] == true);
  // Where it starts: Keep the Draft at every preference -- the presets
  // move the arithmetic -- first in the refiner's list; NVIDIA's Recipe
  // asked for, in Custom or Settings, taken.
  const Json own = tuning_options(*refiner, t, "balanced", false);
  CHECK(own["options"][0]["key"] == "refine_start");
  CHECK(own["options"][0]["type"] == "choice");
  CHECK(own["options"][0]["choices"] ==
        Json::array({"draft", "release"}));
  CHECK(own["values"]["refine_start"] == "draft");
  for (const char* p : {"speed", "balanced", "quality"}) {
    CHECK(tuning_options(fl2va, t, p, false)["values"]
              ["regenerate_refine_start"] == "draft");
  }
  CHECK(resolve_tuning(fl2va, t, "quality", false,
                       {{"regenerate_refine_start", "release"}})
            ["regenerate_refine_start"] == "release");
  CHECK(resolve_tuning(fl2va, t, "quality", false,
                       {{"regenerate_refine_start", "nonsense"}})
            ["regenerate_refine_start"] == "draft");
  TuningContext kept = t;
  kept.refiner_values = {{"refine_start", "release"}};
  CHECK(tuning_options(fl2va, kept, "speed", false)["values"]
            ["regenerate_refine_start"] == "release");
  // VDN in Sol's place for the refine, and its reach: offered greyed
  // while the branch is not here, off at every preference; on, Sol goes
  // (the presets' Sol included), the reach the branch's own unless set.
  const Json rv = find(all, "regenerate_vdn");
  REQUIRE(rv.is_object());
  CHECK(rv["available"] == false && rv["why"] == "not-installed");
  CHECK(rv["excludes"] == Json::array({"regenerate_sol_attn",
                                       "regenerate_spark_attn"}));
  CHECK(find(all, "regenerate_vdn_range")["needs"] == "regenerate_vdn");
  CHECK(fv["regenerate_vdn"] == false);
  CHECK(fv["regenerate_vdn_range"] == 1);
  t.vdn_installed = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    const Json on = resolve_tuning(fl2va, t, p, false,
                                   {{"regenerate_vdn", true}});
    CHECK(on["regenerate_vdn"] == true);
    CHECK(on["regenerate_sol_attn"] == false);
    CHECK(on["regenerate_vdn_range"] == 1);
    // ...the draft's own attention as it was.
    CHECK(on["vdn"] == false);
  }
  const Json wide = resolve_tuning(fl2va, t, "speed", false,
                                   {{"regenerate_vdn", true},
                                    {"regenerate_vdn_range", 3}});
  CHECK(wide["regenerate_vdn_range"] == 3);
  CHECK(resolve_tuning(fl2va, t, "speed", false,
                       {{"regenerate_vdn", true},
                        {"regenerate_vdn_range", 40}})
            ["regenerate_vdn_range"] == 8);
  // The refiner's own list (Settings › Upscaling) offers them too.
  const Json up = tuning_options(*refiner, t, "balanced", false);
  CHECK(find(up, "vdn")["available"] == true);
  CHECK(find(up, "vdn_range")["needs"] == "vdn");
  // ...and the model's own Custom its draft's reach, beside its VDN.
  const Json dr = find(all, "vdn_range");
  CHECK(dr["type"] == "int" && dr["min"] == 0 && dr["max"] == 8);
  CHECK(resolve_tuning(fl2va, t, "speed", false,
                       {{"vdn", true}, {"vdn_range", 0}})["vdn_range"] ==
        0);
  // A reach a STEP (vpipe's vdn_range_steps), as Sol's threshold: whole
  // numbers held to 0 ... 8, written back the shortest way; one entry a
  // number; not numbers, the preset's.
  CHECK(dr["schedule"] == true);
  CHECK(find(all, "regenerate_vdn_range")["schedule"] == true);
  CHECK(find(up, "vdn_range")["schedule"] == true);
  const auto reach = [&](const char* key, Json v) {
    return resolve_tuning(fl2va, t, "speed", false,
                          {{"vdn", true}, {"regenerate_vdn", true},
                           {key, std::move(v)}})[key];
  };
  CHECK(reach("vdn_range", "2, 1,1") == "2,1,1");
  CHECK(reach("vdn_range", " 3 ") == 3);
  CHECK(reach("vdn_range", "1.6,12") == "2,8");
  CHECK(reach("vdn_range", "1,wide") == 1);
  CHECK(reach("regenerate_vdn_range", "3,1,1") == "3,1,1");
}

// Sol's FLAVOUR wherever Sol is offered; its threshold a value a STEP
// where the model's stage takes one (vpipe's sol_tau_steps: MiniMax H3),
// written back the shortest way, each held to the range.
// Custom's SAMPLER: the integrators the catalog lists for the family,
// after Auto (the model's own); none where vpipe's stage runs one of its
// own (FLUX.3, MOSS-Image, Fibo 2.0, MAGI-2). MiniMax H3 runs three, a
// flow-map adapter there Euler alone; a value withheld goes back to Auto.
TEST(models, a_sampler_is_chosen_where_the_family_runs_several)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext t;
  t.matrix_cores = true;
  t.hyperflow_installed = true;
  const auto option = [](const Json& all, const char* key) {
    for (const auto& o : all["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  for (const char* id : {"krea2-turbo", "qwen-image-2.1", "z-image-turbo",
                         "flux2-klein-9b"}) {
    const Json all = tuning_options(*c->find(id), t, "balanced", false);
    const Json s = option(all, "sampler");
    REQUIRE(s.is_object());
    CHECK(s["type"] == "choice");
    CHECK(s["choices"] == Json::array({"auto", "euler", "heun", "dpmpp_2m",
                                       "dpmpp_sde", "dmd"}));
    CHECK(all["values"]["sampler"] == "auto");
  }
  for (const char* id : {"flux3-klein", "moss-image-sft",
                         "fibo2-edit-turbo", "magi2-preview"}) {
    CHECK(option(tuning_options(*c->find(id), t, "balanced", false),
                 "sampler")
              .is_null());
  }
  const ModelEntry& h3 = *c->find("minimax-h3-fl2va");
  CHECK(option(tuning_options(h3, t, "balanced", false), "sampler")
            ["choices"] == Json::array({"auto", "euler", "dmd",
                                        "res_multistep"}));
  const auto run = [&](const ModelEntry& m, Json o) {
    return resolve_tuning(m, t, "balanced", false, o)["sampler"];
  };
  CHECK(run(*c->find("krea2-turbo"), {{"sampler", "dpmpp_2m"}}) ==
        "dpmpp_2m");
  CHECK(run(*c->find("krea2-turbo"), {{"sampler", "unipc"}}) == "auto");
  CHECK(run(h3, {{"sampler", "res_multistep"}}) == "res_multistep");
  CHECK(run(h3, {{"sampler", "heun"}}) == "auto");
  // Under HyperFlow's flow map: Euler stays, the rest go back to Auto.
  CHECK(run(h3, {{"hyperflow", true}, {"sampler", "euler"}}) == "euler");
  CHECK(run(h3, {{"hyperflow", true}, {"sampler", "dmd"}}) == "auto");
}

// A schedule AS RUN: a picture's one list, MiniMax H3's two, each
// settled "1,0.9,...,0" (a pasted ComfyUI SIGMAS read, a terminal 0
// added, one not a schedule dropped), the steps its count, the shift it
// replaces said to be set by it. TaoMate's method clears H3's.
TEST(models, a_schedule_as_run_sets_the_steps_and_takes_the_shifts_place)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext t;
  t.matrix_cores = true;
  t.taomate_installed = true;
  const auto keys = [](const Json& all) {
    std::vector<std::string> k;
    for (const auto& o : all["options"]) {
      if (o["type"] == "sigmas") {
        k.push_back(o["key"].get<std::string>());
      }
    }
    return k;
  };
  const ModelEntry& krea = *c->find("krea2-turbo");
  const ModelEntry& h3 = *c->find("minimax-h3-fl2va");
  CHECK(keys(tuning_options(krea, t, "balanced", false)) ==
        std::vector<std::string>{"sigmas"});
  const std::vector<std::string> two = {"two_pass_sigmas", "video_sigmas",
                                        "audio_sigmas"};
  CHECK(keys(tuning_options(h3, t, "balanced", false)) == two);
  CHECK(keys(tuning_options(*c->find("flux3-klein"), t, "balanced", false))
            .empty());

  Json all = tuning_options(krea, t, "balanced", false,
                            {{"sigmas", "[1.0, 0.75, 0.5, 0.25, 0.0]"}});
  CHECK(all["values"]["sigmas"] == "1,0.75,0.5,0.25,0");
  CHECK(all["values"]["steps"] == 4);
  CHECK(all["set_by"]["shift"] == "sigmas");
  CHECK(all["set_by"]["steps"] == "sigmas");
  // Not a schedule: none, the preset's steps.
  all = tuning_options(krea, t, "balanced", false,
                       {{"sigmas", "1, 0.5, 0.7"}});
  CHECK(all["values"]["sigmas"] == "");
  CHECK(!all["set_by"].contains("shift"));
  // Nor is a list that stops above 0 (a partial denoise in ComfyUI) or
  // one that starts below 1 (it needs a latent; these start from
  // noise): refused, never completed -- as vpipe refuses them.
  for (const char* bad : {"[1.0, 0.75, 0.5, 0.25]", "0.9, 0.5, 0"}) {
    all = tuning_options(krea, t, "balanced", false, {{"sigmas", bad}});
    CHECK(all["values"]["sigmas"] == "");
  }

  all = tuning_options(h3, t, "quality", false,
                       {{"video_sigmas", "1, 0.9, 0.6, 0.2, 0"},
                        {"audio_sigmas", "1, 0.8, 0.4, 0.1, 0"}});
  CHECK(all["values"]["video_sigmas"] == "1,0.9,0.6,0.2,0");
  CHECK(all["values"]["audio_sigmas"] == "1,0.8,0.4,0.1,0");
  CHECK(all["values"]["steps"] == 4);
  CHECK(all["set_by"]["video_shift"] == "video_sigmas");
  CHECK(all["set_by"]["audio_shift"] == "audio_sigmas");
  // The audio's alone: its count the steps, the video's shift its own.
  all = tuning_options(h3, t, "quality", false,
                       {{"audio_sigmas", "1, 0.5, 0"}});
  CHECK(all["values"]["steps"] == 2);
  CHECK(!all["set_by"].contains("video_shift"));
  CHECK(all["set_by"]["audio_shift"] == "audio_sigmas");
  // TaoMate's method runs its own grid: none.
  all = tuning_options(h3, t, "quality", false,
                       {{"taomate", true},
                        {"video_sigmas", "1, 0.5, 0"}});
  CHECK(all["values"]["video_sigmas"] == "");
}

TEST(models, sol_has_its_flavour_and_h3_a_threshold_a_step)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext t;
  t.matrix_cores = true;
  const auto option = [](const Json& all, const char* key) {
    for (const auto& o : all["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  const ModelEntry& h3 = *c->find("minimax-h3-fl2va");
  const ModelEntry& krea = *c->find("krea2-turbo");
  for (const ModelEntry* m : {&h3, &krea, c->find("vosr")}) {
    const Json all = tuning_options(*m, t, "balanced", false);
    const Json f = option(all, "sol_threshold");
    REQUIRE(f.is_object());
    CHECK(f["type"] == "choice" && f["needs"] == "sol_attn");
    CHECK(f["choices"] == Json::array({"diag", "exact"}));
    CHECK(all["values"]["sol_threshold"] == "diag");
  }
  // Not where Sol is not.
  CHECK(!option(tuning_options(*c->find("qwen-image-2.1"), t, "balanced",
                               false),
                "sol_threshold")["available"].get<bool>());
  CHECK(option(tuning_options(h3, t, "balanced", false),
               "sol_tau")["schedule"] == true);
  CHECK(!option(tuning_options(krea, t, "balanced", false),
                "sol_tau").contains("schedule"));
  const auto tau = [&](const ModelEntry& m, Json v) {
    return resolve_tuning(m, t, "balanced", false,
                          {{"sol_attn", true}, {"sol_tau", std::move(v)}})
        ["sol_tau"];
  };
  CHECK(tau(h3, "1.0, 1.5,1.75") == "1,1.5,1.75");
  CHECK(tau(h3, " 1.25 ") == 1.25);       // one: a number
  CHECK(tau(h3, "0.5,9") == "0.5,4");     // held to 0 ... 4
  CHECK(tau(h3, 2.0) == 2.0);
  // MAGI-2-preview: Sol on its preview DiT's attention, off in every
  // preset, its threshold a step too -- starting at 0 (about half its key
  // blocks exact; its attention already sees the whole clip, so it keeps
  // more than H3's 1.0 would), a list sent as vpipe's sol_tau_steps.
  {
    const ModelEntry& magi = *c->find("magi2-preview");
    for (const char* f : {"speed", "balanced", "quality"}) {
      const Json all = tuning_options(magi, t, f, false);
      CHECK(option(all, "sol_attn")["available"] == true);
      CHECK(all["values"]["sol_attn"] == false);
      CHECK(all["values"]["sol_tau"] == 0.0);
      CHECK(option(all, "sol_tau")["schedule"] == true);
    }
    CHECK(tau(magi, "0, 0.25,0.5") == "0,0.25,0.5");
  }
  // Not numbers, or a list where none is taken: the preset's.
  const Json preset = tuning_options(h3, t, "balanced", false)
                          ["values"]["sol_tau"];
  CHECK(tau(h3, "1,,2") == preset);
  CHECK(tau(h3, "1,fast") == preset);
  CHECK(tau(krea, "1,1.5") ==
        tuning_options(krea, t, "balanced", false)["values"]["sol_tau"]);
  CHECK(resolve_tuning(h3, t, "balanced", false,
                       {{"sol_threshold", "exact"}})["sol_threshold"] ==
        "exact");
  CHECK(resolve_tuning(h3, t, "balanced", false,
                       {{"sol_threshold", "full"}})["sol_threshold"] ==
        "diag");
}

TEST(models, spark_attn_is_sols_alternative_where_the_engine_runs_it)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext t;
  t.matrix_cores = true;
  const auto option = [](const Json& all, std::string_view key) {
    for (const auto& o : all["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  const ModelEntry& h3 = *c->find("minimax-h3-fl2va");
  // Every H3 mode's stage takes it; no other family's.
  for (const char* id : {"minimax-h3-fl2va", "minimax-h3-ref2va",
                         "minimax-h3-image", "p-h3-image",
                         "open-h3-regenerate-2k",
                         "open-h3-regenerate-2k-ic"}) {
    const Json all = tuning_options(*c->find(id), t, "balanced", false);
    const Json o = option(all, "spark_attn");
    REQUIRE(o.is_object());
    // An engine without it: offered, not to be had, the reason said.
    CHECK(o["available"] == false && o["why"] == "needs-engine");
    CHECK(all["values"]["spark_attn"] == false);
  }
  for (const char* id : {"krea2-turbo", "magi2-preview", "vosr"}) {
    CHECK(option(tuning_options(*c->find(id), t, "balanced", false),
                 "spark_attn").is_null());
  }
  // Asked for on an engine without it: not taken.
  CHECK(resolve_tuning(h3, t, "balanced", false,
                       {{"spark_attn", true}})["spark_attn"] == false);
  t.spark = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    const Json all = tuning_options(h3, t, p, false);
    CHECK(option(all, "spark_attn")["available"] == true);
    CHECK(option(all, "spark_attn")["excludes"] ==
          Json::array({"sol_attn"}));
    // Off in every preset, at the release's share and parts.
    CHECK(all["values"]["spark_attn"] == false);
    CHECK(all["values"]["spark_topk"] == 0.1);
    CHECK(all["values"]["spark_mode"] == "full");
  }
  const Json all = tuning_options(h3, t, "balanced", false);
  CHECK(option(all, "spark_topk")["needs"] == "spark_attn");
  CHECK(option(all, "spark_mode")["choices"] ==
        Json::array({"full", "reblock_only", "reweight_only",
                     "topk_only"}));
  // On: Sol goes, whatever the preset or the request said.
  Json v = resolve_tuning(h3, t, "speed", false,
                          {{"spark_attn", true}, {"spark_topk", 0.25},
                           {"spark_mode", "topk_only"}});
  CHECK(v["spark_attn"] == true && v["sol_attn"] == false);
  CHECK(v["spark_topk"] == 0.25 && v["spark_mode"] == "topk_only");
  v = resolve_tuning(h3, t, "balanced", false,
                     {{"sol_attn", true}, {"spark_attn", true}});
  CHECK(v["spark_attn"] == true && v["sol_attn"] == false);
  // Its share held to (0, 1]; a mode it does not list not taken.
  v = resolve_tuning(h3, t, "balanced", false,
                     {{"spark_attn", true}, {"spark_topk", 3.0},
                      {"spark_mode", "sparse"}});
  CHECK(v["spark_topk"] == 1.0 && v["spark_mode"] == "full");
  // VDN's branch replaces both.
  t.vdn_installed = true;
  v = resolve_tuning(h3, t, "balanced", false,
                     {{"vdn", true}, {"spark_attn", true}});
  CHECK(v["vdn"] == true && v["spark_attn"] == false);
  CHECK(option(all, "vdn")["excludes"] ==
        Json::array({"sol_attn", "spark_attn"}));
  // Past 768P the refine has its own, beside the draft's.
  t.refiner = c->find("open-h3-regenerate-2k");
  const Json past = tuning_options(h3, t, "balanced", false);
  const Json r = option(past, "regenerate_spark_attn");
  REQUIRE(r.is_object());
  CHECK(r["available"] == true &&
        r["excludes"] == Json::array({"regenerate_sol_attn"}));
  CHECK(option(past, "regenerate_spark_topk")["needs"] ==
        "regenerate_spark_attn");
}

TEST(models, the_int8_gemms_tier_is_a_choice)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;
  const auto tier_of = [](const Json& opts) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == "i8_gemm_tier") {
        return o;
      }
    }
    return Json();
  };
  for (const char* id : {"qwen-image-2.1", "qwen-image-2.1-turbo",
                         "minimax-h3-fl2va", "minimax-h3-ref2va",
                         "krea2-turbo", "flux2-klein-9b", "z-image-turbo"}) {
    const ModelEntry& m = *c->find(id);
    const Json o = tier_of(tuning_options(m, m5, "balanced", false));
    REQUIRE(o.is_object());
    CHECK(o["type"] == "choice" && o["available"] == true);
    CHECK(o["needs"] == "i8_gemm");
    CHECK((o["choices"] == Json::array({"accurate", "fast", "token",
                                        "token_plain"})));
    // Fast runs Per Token on all of them but FLUX.2 klein and Z-Image
    // (their tables); Krea 2's Med too (1.48x Accurate on the M5 Ultra,
    // the picture as close to bf16's); the rest Accurate.
    const std::string_view mid(id);
    const bool token = mid == "krea2-turbo";
    const bool fast_token = token || mid.starts_with("qwen-image") ||
                            mid.starts_with("minimax-h3");
    for (const char* p : {"speed", "balanced", "quality"}) {
      const std::string_view pref(p);
      const bool t = pref == "speed" ? fast_token
                                     : token && pref == "balanced";
      CHECK(resolve_tuning(m, m5, p, false)["i8_gemm_tier"] ==
            (t ? "token" : "accurate"));
      CHECK(resolve_tuning(m, m4, p, false)["i8_gemm_tier"] == "accurate");
    }
    Json v = resolve_tuning(m, m5, "balanced", false,
                            {{"i8_gemm_tier", "token"}});
    CHECK(v["i8_gemm"] == true && v["i8_gemm_tier"] == "token");
    v = resolve_tuning(m, m5, "balanced", false,
                       {{"i8_gemm_tier", "token_plain"}});
    CHECK(v["i8_gemm_tier"] == "token_plain");
    // A value it does not list is not taken: the preset's stands.
    const char* med = token ? "token" : "accurate";
    v = resolve_tuning(m, m5, "balanced", false,
                       {{"i8_gemm_tier", "fastest"}});
    CHECK(v["i8_gemm_tier"] == med);
    v = resolve_tuning(m, m5, "balanced", false, {{"i8_gemm_tier", 2}});
    CHECK(v["i8_gemm_tier"] == med);
    // Before M5: offered, not to be had.
    const Json o4 = tier_of(tuning_options(m, m4, "speed", false));
    CHECK(o4["available"] == false && o4["why"] == "needs-matrix-cores");
    v = resolve_tuning(m, m4, "speed", false, {{"i8_gemm_tier", "fast"}});
    CHECK(v["i8_gemm"] == false && v["i8_gemm_tier"] == "accurate");
    // The Neural Engine's feed-forward on: a per-token tier stays (the
    // ANE's int8 the same: the_anes_int8_follows_a_per_token_tier),
    // Fast goes back to accurate -- withheld, and said so.
    v = resolve_tuning(m, m5, "balanced", false,
                       {{"i8_gemm_tier", "token"}, {"ane_ffn", true}});
    CHECK(v["ane_ffn"] == true && v["i8_gemm_tier"] == "token");
    v = resolve_tuning(m, m5, "balanced", false,
                       {{"i8_gemm_tier", "fast"}, {"ane_ffn", true}});
    CHECK(v["ane_ffn"] == true && v["i8_gemm_tier"] == "accurate");
    CHECK(tier_of(tuning_options(m, m5, "balanced", false))["withheld"] ==
          Json::object({{"ane_ffn", Json::array({"fast"})}}));
  }
  // Families whose DiTs run the accurate tier alone are offered none.
  for (const char* id : {"flux3-klein", "yue2-3b", "flashvsr", "vosr",
                         "moss-tts-v1.5"}) {
    const ModelEntry& m = *c->find(id);
    CHECK(tier_of(tuning_options(m, m5, "balanced", false)).is_null());
    CHECK(!resolve_tuning(m, m5, "balanced", false,
                          {{"i8_gemm_tier", "token"}})
               .contains("i8_gemm_tier"));
  }
}

// The Neural Engine's int8 (vpipe's `ane_int8`, `ane_int8_tier`):
// offered with ANE FFN wherever the catalog names it, off in every
// preset. Where the GPU's int8 runs a per-token tier beside it, the
// ANE's is on at the same one -- said in "set_by" -- whatever was asked;
// Fast is withheld beside the ANE (Accurate). Elsewhere -- the GPU's
// int8 off or Accurate, a Mac without matrix cores, a DiT with no tier
// -- it is one's own.
TEST(models, the_anes_int8_follows_a_per_token_tier)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;
  m4.ane_cores = 16;
  m4.gpu_cores = 10;
  m4.ram_gb = 24;
  const auto find = [](const Json& all, const char* key) {
    for (const auto& o : all["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  for (const char* id :
       {"minimax-h3-fl2va", "minimax-h3-ref2va", "p-h3-image",
        "minimax-h3-image", "krea2-turbo", "qwen-image-2.1",
        "qwen-image-2.1-turbo",
        "flux2-klein-9b", "flux3-klein", "z-image-turbo", "moss-image-sft",
        "moss-image-base", "fibo2-edit-turbo"}) {
    const ModelEntry& m = *c->find(id);
    const Json all = tuning_options(m, m5, "speed", false);
    const Json i = find(all, "ane_int8");
    const Json t = find(all, "ane_int8_tier");
    REQUIRE(i.is_object() && t.is_object());
    CHECK(i["type"] == "bool" && i["needs"] == "ane_ffn");
    CHECK(t["type"] == "choice" && t["needs"] == "ane_int8");
    CHECK((t["choices"] == Json::array({"token", "token_plain"})));
    for (const char* p : {"speed", "balanced", "quality"}) {
      CHECK(resolve_tuning(m, m5, p, false)["ane_int8"] == false);
      CHECK(resolve_tuning(m, m4, p, false)["ane_int8"] == false);
    }
  }
  // Not where vpipe runs none (YuE2's flow-matching).
  CHECK(find(tuning_options(*c->find("yue2-3b"), m5, "speed", false),
             "ane_int8").is_null());

  const ModelEntry& h3 = *c->find("minimax-h3-fl2va");
  // Beside ANE FFN a per-token tier stays, the ANE's int8 the same.
  Json o = tuning_options(h3, m5, "balanced", false,
                          {{"i8_gemm", true}, {"i8_gemm_tier", "token_plain"},
                           {"ane_ffn", true}});
  CHECK(o["values"]["i8_gemm_tier"] == "token_plain");
  CHECK(o["values"]["ane_int8"] == true);
  CHECK(o["values"]["ane_int8_tier"] == "token_plain");
  CHECK(o["set_by"] == Json::object({{"ane_int8", "i8_gemm_tier"},
                                     {"ane_int8_tier", "i8_gemm_tier"}}));
  CHECK(find(o, "ane_int8")["follows"] == "i8_gemm_tier");
  // ...whatever was asked of it.
  Json v = resolve_tuning(h3, m5, "balanced", false,
                          {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                           {"ane_ffn", true}, {"ane_int8", false},
                           {"ane_int8_tier", "token_plain"}});
  CHECK(v["ane_int8"] == true && v["ane_int8_tier"] == "token");
  // Fast withheld: Accurate, nothing set, the ANE's int8 one's own.
  o = tuning_options(h3, m5, "balanced", false,
                     {{"i8_gemm", true}, {"i8_gemm_tier", "fast"},
                      {"ane_ffn", true}});
  CHECK(o["values"]["i8_gemm_tier"] == "accurate");
  CHECK(o["values"]["ane_int8"] == false);
  CHECK(o["set_by"].empty());
  v = resolve_tuning(h3, m5, "balanced", false,
                     {{"i8_gemm", true}, {"i8_gemm_tier", "accurate"},
                      {"ane_ffn", true}, {"ane_int8", true},
                      {"ane_int8_tier", "token_plain"}});
  CHECK(v["ane_int8"] == true && v["ane_int8_tier"] == "token_plain");
  // Without the ANE: Fast stays, nothing follows, its int8 off.
  o = tuning_options(h3, m5, "balanced", false,
                     {{"i8_gemm", true}, {"i8_gemm_tier", "token"},
                      {"ane_int8", true}});
  CHECK(o["values"]["i8_gemm_tier"] == "token");
  CHECK(o["values"]["ane_int8"] == false);
  CHECK(o["set_by"].empty());
  CHECK(resolve_tuning(h3, m5, "balanced", false,
                       {{"i8_gemm", true}, {"i8_gemm_tier", "fast"}})
            ["i8_gemm_tier"] == "fast");
  // The GPU's int8 off: its tier not in force.
  v = resolve_tuning(h3, m5, "balanced", false,
                     {{"i8_gemm", false}, {"i8_gemm_tier", "token"},
                      {"ane_ffn", true}});
  CHECK(v["ane_int8"] == false);
  // Before M5 -- no GPU int8, Fast lending the ANE -- one's own; a tier
  // it does not list not taken.
  v = resolve_tuning(h3, m4, "speed", false,
                     {{"ane_int8", true}, {"ane_int8_tier", "token_plain"}});
  CHECK(v["ane_ffn"] == true && v["ane_int8"] == true);
  CHECK(v["ane_int8_tier"] == "token_plain");
  v = resolve_tuning(h3, m4, "speed", false,
                     {{"ane_int8", true}, {"ane_int8_tier", "fast"}});
  CHECK(v["ane_int8_tier"] == "token");
  CHECK(tuning_options(h3, m4, "speed", false, {{"ane_int8", true}})
            ["set_by"].empty());
  // FLUX.3, whose DiT has no tier: one's own beside its GPU int8.
  const ModelEntry& f3 = *c->find("flux3-klein");
  o = tuning_options(f3, m5, "balanced", false,
                     {{"i8_gemm", true}, {"ane_ffn", true},
                      {"ane_int8", true}});
  CHECK(o["values"]["ane_int8"] == true && o["set_by"].empty());
  CHECK(!find(o, "ane_int8").contains("follows"));
}

// SageAttention's int8 P*V (vpipe's `sage_pv8`): MiniMax H3's and the
// picture models', a switch that needs SageAttention and the matrix
// cores, on where a preset's table says (Krea 2's, MOSS-Image's and
// H3's Fast -- not H3's Med since 2026-10-23: an artifact over a long
// clip); H3's prompt and soundtrack rows on it too (`sage_pv8_all_rows`)
// a switch of H3's alone, needing it -- on H3's Fast.
TEST(models, sage_pv8_needs_sage)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;
  const auto option_of = [](const Json& opts, const char* key) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  const auto pv8_of = [&](const Json& opts) {
    return option_of(opts, "sage_pv8");
  };
  for (const char* id : {"minimax-h3-fl2va", "minimax-h3-ref2va",
                         "qwen-image-2.1", "qwen-image-2.1-turbo",
                         "krea2-turbo", "flux2-klein-9b", "flux3-klein",
                         "z-image-turbo", "moss-image-sft",
                         "moss-image-base"}) {
    const bool h3 = std::string_view(id).starts_with("minimax-h3");
    const ModelEntry& m = *c->find(id);
    const Json o = pv8_of(tuning_options(m, m5, "quality", false));
    REQUIRE(o.is_object());
    CHECK(o["type"] == "bool" && o["available"] == true);
    CHECK(o["needs"] == "sage_attn");
    const std::string_view mid(id);
    const bool fast = h3 || mid == "krea2-turbo" ||
                      mid.starts_with("moss-image");
    for (const char* p : {"speed", "balanced", "quality"}) {
      const std::string_view pref(p);
      const Json v = resolve_tuning(m, m5, p, false);
      CHECK(v["sage_pv8"] == (pref == "speed" && fast));
      if (h3) {
        CHECK(v["sage_pv8_all_rows"] == (pref == "speed"));
      }
      // Never before M5.
      CHECK(resolve_tuning(m, m4, p, false)["sage_pv8"] == false);
    }
    // With SageAttention on, it is taken.
    Json v = resolve_tuning(m, m5, "quality", false,
                            {{"sage_attn", true}, {"sage_pv8", true}});
    CHECK(v["sage_attn"] == true && v["sage_pv8"] == true);
    // Without SageAttention it is off, whatever is asked.
    v = resolve_tuning(m, m5, "quality", false,
                       {{"sage_pv8", true}, {"sage_attn", false}});
    CHECK(v["sage_pv8"] == false);
    // The rows switch: H3's, needing the int8 P*V.
    const Json rows =
        option_of(tuning_options(m, m5, "quality", false),
                  "sage_pv8_all_rows");
    CHECK(rows.is_object() == h3);
    if (h3) {
      CHECK(rows["needs"] == "sage_pv8");
      v = resolve_tuning(m, m5, "quality", false,
                         {{"sage_pv8", true}, {"sage_pv8_all_rows", true}});
      CHECK(v["sage_pv8_all_rows"] == true);
      v = resolve_tuning(m, m5, "quality", false,
                         {{"sage_pv8_all_rows", true}});
      CHECK(v["sage_pv8_all_rows"] == false);
    }
    // Before M5: offered, not to be had.
    const Json o4 = pv8_of(tuning_options(m, m4, "quality", false));
    CHECK(o4["available"] == false && o4["why"] == "needs-matrix-cores");
    CHECK(resolve_tuning(m, m4, "quality", false,
                         {{"sage_pv8", true}})["sage_pv8"] == false);
  }
  for (const char* id : {"flashvsr", "vosr", "yue2-3b"}) {
    const ModelEntry& m = *c->find(id);
    CHECK(pv8_of(tuning_options(m, m5, "balanced", false)).is_null());
    CHECK(!resolve_tuning(m, m5, "balanced", false, {{"sage_pv8", true}})
               .contains("sage_pv8"));
  }
}

// The CODEC's int8 (vpipe's vae-decode / vae-encode `i8_gemm` and its
// tier): offered for the models whose catalog names it, on at Fast in
// Fast's table alone, its tier Accurate | Fast and only with it on.
TEST(models, the_codecs_int8_is_a_switch_and_a_tier)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;
  const auto opt = [](const Json& opts, const char* key) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  for (const char* id : {"qwen-image-2.1", "qwen-image-2.1-turbo"}) {
    const ModelEntry& m = *c->find(id);
    const Json listed = tuning_options(m, m5, "speed", false);
    const Json on = opt(listed, "vae_i8_gemm");
    const Json tier = opt(listed, "vae_i8_gemm_tier");
    REQUIRE(on.is_object() && tier.is_object());
    CHECK(on["type"] == "bool" && on["available"] == true);
    CHECK(tier["type"] == "choice" && tier["needs"] == "vae_i8_gemm");
    CHECK((tier["choices"] == Json::array({"accurate", "fast"})));
    for (const char* p : {"speed", "balanced", "quality"}) {
      const bool fast = std::string_view(p) == "speed";
      const Json v = resolve_tuning(m, m5, p, false);
      CHECK(v["vae_i8_gemm"] == fast);
      CHECK(v["vae_i8_gemm_tier"] == (fast ? "fast" : "accurate"));
      const Json w = resolve_tuning(m, m4, p, false);
      CHECK(w["vae_i8_gemm"] == false && w["vae_i8_gemm_tier"] == "accurate");
    }
    Json v = resolve_tuning(m, m5, "balanced", false,
                            {{"vae_i8_gemm", true},
                             {"vae_i8_gemm_tier", "fast"}});
    CHECK(v["vae_i8_gemm"] == true && v["vae_i8_gemm_tier"] == "fast");
    // The DiT's own tier is another key: untouched.
    CHECK(v["i8_gemm_tier"] == "accurate");
    // A tier the codec has no word for, back to accurate.
    v = resolve_tuning(m, m5, "balanced", false,
                       {{"vae_i8_gemm", true},
                        {"vae_i8_gemm_tier", "token"}});
    CHECK(v["vae_i8_gemm_tier"] == "accurate");
    // Before M5: offered, not to be had.
    CHECK(opt(tuning_options(m, m4, "speed", false),
              "vae_i8_gemm")["why"] == "needs-matrix-cores");
    v = resolve_tuning(m, m4, "speed", false, {{"vae_i8_gemm", true}});
    CHECK(v["vae_i8_gemm"] == false);
  }
  // FLUX.2's 2D VAE -- FLUX.2 klein's, FLUX.3's, Z-Image's, MOSS-Image's,
  // Fibo 2.0's -- takes it too (vpipe eeec3c5c): offered, Fast at Fast on
  // an M5, nothing before one.
  for (const char* id : {"flux2-klein-9b", "flux3-klein", "z-image-turbo",
                         "moss-image-sft", "moss-image-base",
                         "fibo2-edit-turbo"}) {
    const ModelEntry& m = *c->find(id);
    const bool edit = std::string_view(id) == "fibo2-edit-turbo";
    const Json listed = tuning_options(m, m5, "speed", edit);
    CHECK(opt(listed, "vae_i8_gemm")["available"] == true);
    CHECK(opt(listed, "vae_i8_gemm_tier")["needs"] == "vae_i8_gemm");
    for (const char* p : {"speed", "balanced", "quality"}) {
      const bool fast = std::string_view(p) == "speed";
      const Json v = resolve_tuning(m, m5, p, edit);
      CHECK(v["vae_i8_gemm"] == fast);
      CHECK(v["vae_i8_gemm_tier"] == (fast ? "fast" : "accurate"));
      CHECK(resolve_tuning(m, m4, p, edit)["vae_i8_gemm"] == false);
    }
  }
  // A codec without vpipe's int8 is offered none.
  for (const char* id : {"krea2-turbo", "minimax-h3-fl2va"}) {
    const ModelEntry& m = *c->find(id);
    CHECK(opt(tuning_options(m, m5, "balanced", false),
              "vae_i8_gemm").is_null());
    CHECK(!resolve_tuning(m, m5, "balanced", false, {{"vae_i8_gemm", true}})
               .contains("vae_i8_gemm"));
  }
}

// Fibo 2.0 Edit Turbo (vpipe 17c53d63): an edit model alone -- gated,
// non-commercial, a family of its own -- in its own 4 steps at every
// preference, the int8 tiers on Fast and Med on an M5, nothing of the
// matrix cores before one (the ANE lent there, as to every picture DiT).
TEST(models, fibo2_edits_in_four_steps)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("fibo2-edit-turbo");
  REQUIRE(m);
  CHECK(m->family == "fibo2");
  CHECK(m->has(Capability::ImageEdit));
  CHECK(!m->has(Capability::TextToImage));
  CHECK(m->hf_path == "briaai/Fibo-2.0-edit-turbo");
  CHECK(m->gated);
  CHECK(m->license == "cc-by-nc-4.0");
  CHECK(m->min_ram_gb == 16);
  TuningContext m5;
  m5.matrix_cores = true;
  TuningContext m4;
  for (const char* p : {"speed", "balanced", "quality"}) {
    const Json v = resolve_tuning(*m, m5, p, true);
    CHECK(v["steps"] == 4);
    CHECK(v["i8_gemm"] == (std::string_view(p) != "quality"));
    CHECK(v["sage_attn"] == (std::string_view(p) != "quality"));
  }
  const Json fast = resolve_tuning(*m, m5, "speed", true);
  CHECK(fast["i8_gemm_tier"] == "token" && fast["sage_pv8"] == true);
  const Json before = resolve_tuning(*m, m4, "speed", true);
  CHECK(before["i8_gemm"] == false && before["sage_attn"] == false);
  bool found = false;
  for (const auto& f : c->families()) {
    if (f.id == "fibo2") {
      found = f.members.size() == 1 &&
              f.members[0].model == "fibo2-edit-turbo";
    }
  }
  CHECK(found);
}

// P-H3-Image (PrunaAI, DESIGN §4r): pictures and edits on MiniMax H3
// FL2VA's DiT under its adapter -- both required, the adapter always in
// the first slot (seven left for Custom's) -- its own 8 steps at every
// preference (no steps offered, no shift: vpipe runs its grid), up to
// eight pictures named as H3 names them; in MiniMax H3's family.
TEST(models, p_h3_image_is_fl2va_under_its_adapter)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("p-h3-image");
  REQUIRE(m);
  CHECK(m->family == "p-h3-image" && m->role == "image");
  CHECK(m->has(Capability::TextToImage) && m->has(Capability::ImageEdit));
  CHECK(m->hf_path == "PrunaAI/P-H3-Image");
  CHECK(m->fetch_variant == "PrunaAI/P-H3-Image-no-dit");
  CHECK((m->requires_models ==
         std::vector<std::string>{"minimax-h3-fl2va", "p-h3-image-lora"}));
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget<std::string>(vp, "dit_from", "") == "minimax-h3-fl2va");
  CHECK(jget<std::string>(vp, "adapter", "") == "p-h3-image-lora");
  CHECK(jget(jget(vp, "edit", Json::object()), "max_references", 0) == 8);
  CHECK(jget<std::string>(m->prompting, "reference_tag", "") ==
        "<Picture {n}>");
  const ModelEntry* a = c->find("p-h3-image-lora");
  REQUIRE(a);
  CHECK(a->role == "lora" && a->family == "p-h3-image");
  CHECK(a->fetch_variant == "PrunaAI/P-H3-Image-lora");
  TuningContext m5;
  m5.matrix_cores = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    for (bool edit : {false, true}) {
      const Json v = resolve_tuning(*m, m5, p, edit);
      CHECK(preset_steps(*m, p, edit, false) == 8);
      CHECK(jget(v, "i8_gemm", false) == (std::string_view(p) != "quality"));
      CHECK(jget(v, "sage_attn", false) ==
            (std::string_view(p) != "quality"));
    }
  }
  const Json fast = resolve_tuning(*m, m5, "speed", false);
  CHECK(jget<std::string>(fast, "i8_gemm_tier", "") == "token");
  CHECK(jget(fast, "sage_pv8", false));
  const Json opts = tuning_options(*m, m5, "balanced", false);
  auto opt = [&](const char* k) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == k) {
        return o;
      }
    }
    return Json();
  };
  CHECK(opt("steps").is_null());
  CHECK(!jget(opt("shift"), "available", true));
  CHECK(opt("video_shift").is_null());
  CHECK(jget(opt("loras"), "slots", 0) == kLoraSlots - 1);
  CHECK(opt("dits").is_object() && opt("vaes").is_object());
  bool listed = false;
  for (const auto& f : c->families()) {
    if (f.id != "minimax-h3") {
      continue;
    }
    for (const auto& mem : f.members) {
      listed = listed || mem.model == "p-h3-image";
    }
  }
  CHECK(listed);
}

// MiniMax-H3-Image (MiniMaxAI, DESIGN §4x): pictures and edits of up to
// sixteen pictures on its own audio-less H3 DiT, 6 steps at every
// preference, up to 8192 a side, conditioned by MiniMax-H3's text encoder
// -- a download of its own since H3 is in parts, found too in a partition
// downloaded whole (ModelStore's `inside`): ready with it, the first of
// `encoder_from` here its encoder. Custom offers its canvas rule
// (Generate At) and H3's arithmetic.
TEST(models, minimax_h3_image_conditions_on_any_h3_encoder)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("minimax-h3-image");
  REQUIRE(m);
  CHECK(m->family == "minimax-h3" && m->role == "image");
  CHECK(m->has(Capability::TextToImage) && m->has(Capability::ImageEdit));
  CHECK(m->hf_path == "MiniMaxAI/MiniMax-H3-Image");
  CHECK((m->requires_models ==
         std::vector<std::string>{"minimax-h3-text-encoder"}));
  CHECK(m->requires_one_of.empty());
  CHECK(max_edge(*m) == 8192);
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget<std::string>(vp, "shape", "") == "h3-image");
  CHECK(jget<std::string>(vp, "dit_from", "").empty());
  CHECK((jget(vp, "encoder_from", std::vector<std::string>{}) ==
         std::vector<std::string>{"minimax-h3-text-encoder",
                                  "minimax-h3-fl2va", "minimax-h3-ref2va"}));
  const Json ed = jget(vp, "edit", Json::object());
  CHECK(jget(ed, "max_references", 0) == 16);
  CHECK(jget(ed, "encoder_seed", false));
  CHECK(jget<std::string>(m->prompting, "reference_tag", "") ==
        "<Picture {n}>");
  const ModelEntry* te = c->find("minimax-h3-text-encoder");
  REQUIRE(te);
  CHECK(te->hf_path == "MiniMaxAI/MiniMax-H3" && te->subdir == "text_encoder");
  CHECK(te->fetch_variant == "MiniMaxAI/MiniMax-H3-text-encoder");

  // Ready with the encoder; without it, not.
  CHECK(needs_met(*c, *m, [&](const ModelEntry& e) {
    return e.id == "minimax-h3-text-encoder";
  }));
  CHECK(!needs_met(*c, *m, [](const ModelEntry&) { return false; }));
  // `requires` stays every one of them (P-H3-Image's two).
  const ModelEntry* ph3 = c->find("p-h3-image");
  CHECK(!needs_met(*c, *ph3, [](const ModelEntry& e) {
    return e.id == "minimax-h3-fl2va";
  }));

  TuningContext m5;
  m5.matrix_cores = true;
  for (const char* p : {"speed", "balanced", "quality"}) {
    for (bool edit : {false, true}) {
      CHECK(preset_steps(*m, p, edit, false) == 6);
    }
  }
  const Json opts = tuning_options(*m, m5, "balanced", false);
  auto opt = [&](const char* k) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == k) {
        return o;
      }
    }
    return Json();
  };
  CHECK(opt("steps").is_null());
  CHECK(opt("video_shift").is_null());
  REQUIRE(opt("generate_at").is_object());
  CHECK(opt("generate_at")["type"] == "choice");
  CHECK(jget<std::string>(opts["values"], "generate_at", "") == "release");
  for (const char* k : {"sage_attn", "sage_pv8", "i8_gemm", "i8_gemm_tier",
                        "ane_ffn", "ane_int8", "sol_attn"}) {
    CHECK(opt(k).is_object());
  }
  CHECK(jget(opt("loras"), "slots", 0) == kLoraSlots);
  bool listed = false;
  for (const auto& f : c->families()) {
    for (const auto& mem : f.members) {
      listed = listed || (f.id == "minimax-h3" &&
                          mem.model == "minimax-h3-image");
    }
  }
  CHECK(listed);
}

// The LoRA list: eight on at most, the first in list order (vpipe's
// slots; seven with HyperFlow); strengths held to -2..2, a negative one
// kept (the adapter subtracted); a file that is
// gone kept, off. An older "turbo" file goes first, in the catalog's
// place.
// A DIAL (MiniMax H3's steering): told by its one tensor; offered on
// H3's models alone; settled -- its strength held to -3..3, a clip's
// schedule sorted and held to the square, a picture's a constant -- and
// its file's own words carried.
TEST(models, dials_are_told_offered_and_settled)
{
  const auto dir = test::temp_dir("dials");
  write_safetensors(dir / "glow.safetensors",
                    {{"diffusion_model.token_refiner.dials_shift", {64}}});
  write_safetensors(dir / "pre.safetensors",
                    {{"diffusion_model.condition_proj.diff_b", {64}}});
  write_safetensors(dir / "two.safetensors",
                    {{"diffusion_model.token_refiner.dials_shift", {64}},
                     {"other", {64}}});
  CHECK(checkpoint_kind(dir / "glow.safetensors") == "dial");
  CHECK(checkpoint_kind(dir / "pre.safetensors") == "dial");
  CHECK(checkpoint_kind(dir / "two.safetensors") != "dial");

  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* clip = c->find("minimax-h3-fl2va");
  const ModelEntry* still = c->find("minimax-h3-image");
  const ModelEntry* krea = c->find("krea2-turbo");
  REQUIRE(clip && still && krea);
  TuningContext ctx;
  const std::string glow = (dir / "glow.safetensors").string();
  const Json over = {{"dials", Json::array({
      {{"path", glow}, {"strength", 5.0},
       {"points", Json::array({Json::array({1.2, 4.0}),
                               Json::array({0.0, -0.5}),
                               Json::array({0.5, 1.5})})}},
      {{"path", (dir / "gone.safetensors").string()}, {"strength", 1.0}},
  })}};
  const Json v = resolve_tuning(*clip, ctx, "balanced", false, over);
  const Json ds = jget(v, "dials", Json::array());
  REQUIRE(ds.size() == 2);
  CHECK(ds[0]["strength"].get<double>() == 3.0);
  const Json pts = ds[0]["points"];
  REQUIRE(pts.size() == 3);
  CHECK(pts[0][0].get<double>() == 0.0 && pts[0][1].get<double>() == -0.5);
  CHECK(pts[2][0].get<double>() == 1.0 && pts[2][1].get<double>() == 3.0);
  CHECK(jget(ds[0], "on", false));
  CHECK(jget<std::string>(jget(ds[0], "about", Json::object()), "name",
                          "") == "glow");
  // A file not there: off, wanted.
  CHECK(!jget(ds[1], "on", true) && jget(ds[1], "wanted", false));
  // A picture: constants alone.
  const Json sv = resolve_tuning(*still, ctx, "balanced", false, over);
  CHECK(!jget(sv, "dials", Json::array())[0].contains("points"));
  // Not H3: no Dials offered.
  bool offered = false;
  for (const auto& o : tuning_options(*krea, ctx, "balanced", false)
           ["options"]) {
    offered = offered || o["key"] == "dials";
  }
  CHECK(!offered);
}

// Every family with run-time LoRAs takes vpipe's eight, not H3 alone:
// Krea 2 was reported to take one (2026-12-14).
TEST(models, a_picture_model_takes_eight_loras)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto dir = test::temp_dir("loras-pictures");
  Json list = Json::array();
  for (int i = 0; i < 9; ++i) {
    const auto p = dir / std::format("l{}.safetensors", i);
    std::ofstream(p) << "x";
    list.push_back({{"path", p.string()}, {"scale", 0.5}, {"on", true}});
  }
  for (const char* id : {"krea2-turbo", "qwen-image-2.1", "flux2-klein-9b",
                         "z-image-turbo"}) {
    const ModelEntry* e = c->find(id);
    REQUIRE(e);
    for (const char* pref : {"speed", "balanced", "quality"}) {
      Json v = resolve_tuning(*e, TuningContext{}, pref, false,
                              {{"loras", list}});
      int on = 0;
      for (const auto& l : v["loras"]) {
        on += jget(l, "on", false) ? 1 : 0;
      }
      if (on != kLoraSlots) {
        std::fprintf(stderr, "%s %s: %d on\n", id, pref, on);
      }
      CHECK(on == kLoraSlots);
    }
  }
}

TEST(models, tuning_loras)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* h3 = c->find("minimax-h3-fl2va");
  REQUIRE(h3);
  const auto dir = test::temp_dir("loras");
  const auto touch = [&](const char* name) {
    const auto p = dir / name;
    std::ofstream(p) << "x";
    return p.string();
  };
  TuningContext ctx;
  ctx.turbo_installed = ctx.hyperflow_installed = true;
  ctx.turbo_name = "MiniMax H3 Turbo";
  ctx.turbo_path = touch("turbo.safetensors");
  const std::string a = touch("a.safetensors");
  const std::string b = touch("b.safetensors");
  Json list = Json::array({
      {{"path", a}, {"scale", 0.8}, {"on", true}},
      {{"path", b}, {"on", true}, {"scale", 5.0}},
  });
  // Seven more, all asked on: nine in all. The first subtracted, past
  // the least strength; the second subtracted.
  for (int i = 0; i < 7; ++i) {
    Json e = {{"path", touch(std::format("s{}.safetensors", i).c_str())},
              {"on", true}};
    if (i < 2) {
      e["scale"] = i == 0 ? -5.0 : -0.65;
    }
    list.push_back(std::move(e));
  }
  list.push_back({{"path", (dir / "gone.safetensors").string()},
                  {"on", true}});
  Json over = {{"loras", list}};
  Json v = resolve_tuning(*h3, ctx, "balanced", false, over);
  CHECK(v["steps"] == 12);                 // no Turbo LoRA in the list
  Json l = v["loras"];
  REQUIRE(l.size() == 10);
  CHECK(l[0]["on"] == true && l[0]["scale"] == 0.8);
  CHECK(l[1]["on"] == true && l[1]["scale"] == 2.0);  // held to -2..2
  CHECK(l[2]["on"] == true && l[2]["scale"] == -2.0);
  CHECK(l[3]["on"] == true && l[3]["scale"] == -0.65);
  auto on = [](const Json& x) {
    int n = 0;
    for (const auto& e : x) {
      n += e["on"].get<bool>() ? 1 : 0;
    }
    return n;
  };
  CHECK(on(l) == kLoraSlots);              // eight slots: the first eight
  CHECK(l[7]["on"] == true && l[8]["on"] == false);
  CHECK(l[9]["missing"] == true && l[9]["on"] == false);
  // It was on: WANTED, said left out -- and on again once its file is
  // back, settled values given back as they are.
  CHECK(jget(l[9], "wanted", false));
  CHECK(!l[8].contains("wanted"));
  {
    const auto gone = left_out(v);
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].ends_with("gone.safetensors"));
  }
  {
    Json back = {{"loras", Json::array({l[9]})}};
    CHECK(jget(resolve_tuning(*h3, ctx, "balanced", false, back)["loras"]
                   [0], "wanted", false));
    std::ofstream(dir / "gone.safetensors") << "x";
    const Json there = resolve_tuning(*h3, ctx, "balanced", false, back);
    CHECK(there["loras"][0]["on"] == true);
    CHECK(!there["loras"][0].contains("wanted"));
    CHECK(left_out(there).empty());
    std::filesystem::remove(dir / "gone.safetensors");
  }
  // HyperFlow takes one of the eight.
  over["hyperflow"] = true;
  l = resolve_tuning(*h3, ctx, "balanced", false, over)["loras"];
  CHECK(on(l) == kLoraSlots - 1);
  CHECK(l[6]["on"] == true && l[7]["on"] == false);
  // The Turbo LoRA is listed by its name.
  const Json opts = tuning_options(*h3, ctx, "balanced", false);
  for (const auto& o : opts["options"]) {
    if (o["key"] == "loras") {
      CHECK(o["names"].size() == 1);
      CHECK(o["names"].begin().value() == "MiniMax H3 Turbo");
    }
  }
  // An older "turbo" file: first, on, in the catalog's place, with the
  // few-step counts; one that is gone is listed, and changes nothing.
  v = resolve_tuning(*h3, ctx, "balanced", false, {{"turbo", a}});
  REQUIRE(v["loras"].size() == 2);
  CHECK(v["loras"][0]["path"].get<std::string>().ends_with(
      "a.safetensors"));
  CHECK(v["loras"][0]["on"] == true && v["loras"][1]["on"] == false);
  CHECK(v["steps"] == 6);
  v = resolve_tuning(*h3, ctx, "balanced", false,
                     {{"turbo", "/elsewhere/x.safetensors"}});
  REQUIRE(v["loras"].size() == 2);
  CHECK(v["loras"][0]["missing"] == true && v["loras"][1]["on"] == true);
  CHECK(v["steps"] == 6);
}

// What a dropped weight file is, read from it: low-rank pairs are a LoRA,
// encoder / decoder tensors a VAE, anything else a DiT; a folder by its
// config.
TEST(models, checkpoint_kind_reads_the_weights)
{
  const auto dir = test::temp_dir("weights");
  const auto write = [&](const char* name, const Json& header) {
    const auto p = dir / name;
    const std::string h = header.dump();
    std::ofstream f(p, std::ios::binary);
    const std::uint64_t n = h.size();
    f.write(reinterpret_cast<const char*>(&n), 8);
    f << h;
    return p;
  };
  const Json t = {{"dtype", "BF16"}, {"shape", {1}},
                  {"data_offsets", {0, 2}}};
  CHECK(checkpoint_kind(write("a.safetensors",
                              {{"blocks.0.attn.lora_A.weight", t},
                               {"blocks.0.attn.lora_B.weight", t}})) ==
        "lora");
  CHECK(checkpoint_kind(write("v.safetensors",
                              {{"decoder.conv_in.weight", t},
                               {"encoder.conv_in.weight", t}})) == "vae");
  CHECK(checkpoint_kind(write("d.safetensors",
                              {{"blocks.0.attn.qkv.weight", t},
                               {"blocks.0.mlp.fc1.weight", t}})) == "dit");
  // A Comfy-Org component names itself.
  CHECK(checkpoint_kind(write("c.safetensors",
                              {{"__metadata__", {{"minimax_h3_video_vae",
                                                  "{}"}}},
                               {"blocks.0.weight", t}})) == "vae");
  // A folder by its config.
  const auto vae = dir / "vae";
  std::filesystem::create_directories(vae);
  std::ofstream(vae / "config.json")
      << R"({"_class_name": "AutoencoderKLQwenImage"})";
  CHECK(checkpoint_kind(vae) == "vae");
  CHECK(checkpoint_kind(dir / "nothing.safetensors").empty());
  std::ofstream(dir / "notes.txt") << "hi";
  CHECK(checkpoint_kind(dir / "notes.txt").empty());
}

// Community DiT / VAE checkpoints: the one on (one per part) runs; a
// missing one stays listed, off.
TEST(models, tuning_checkpoints)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* krea = c->find("krea2-turbo");
  REQUIRE(krea);
  const auto dir = test::temp_dir("ckpts");
  std::ofstream(dir / "a.safetensors") << "x";
  std::ofstream(dir / "b.safetensors") << "x";
  const Json v = resolve_tuning(*krea, TuningContext{}, "balanced", false, {
    {"dits", Json::array({{{"path", (dir / "a.safetensors").string()},
                           {"on", true}},
                          {{"path", (dir / "b.safetensors").string()},
                           {"on", true}}})},
    {"vaes", Json::array({{{"path", (dir / "gone").string()},
                           {"on", true}}})},
  });
  REQUIRE(v["dits"].size() == 2);
  CHECK(v["dits"][0]["on"] == true && v["dits"][1]["on"] == false);
  CHECK(v["vaes"][0]["missing"] == true && v["vaes"][0]["on"] == false);
  CHECK(jget(v["vaes"][0], "wanted", false));
  REQUIRE(left_out(v).size() == 1);
  CHECK(left_out(v)[0].ends_with("gone"));
  // One that was off is missing, not wanted: nothing left out.
  const Json off = resolve_tuning(*krea, TuningContext{}, "balanced", false,
      {{"vaes", Json::array({{{"path", (dir / "gone").string()},
                              {"on", false}}})}});
  CHECK(!off["vaes"][0].contains("wanted"));
  CHECK(left_out(off).empty());
}

// Settings > Capabilities: every catalog model in one family, each
// feature made of known capabilities; and a model LINKED to a file or
// folder anywhere is there, ahead of the roots, until unlinked -- kept
// across a restart.
TEST(models, families_and_links)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  std::set<std::string> placed;
  for (const auto& f : c->families()) {
    for (const auto& ft : f.features) {
      CHECK(!feature_capabilities(ft).empty());
    }
    for (const auto& m : f.members) {
      CHECK(placed.insert(m.model).second);
      CHECK(!m.label.empty());
    }
  }
  // Every model has its row -- but one that runs on another's files
  // (`files_of`: the RefMod maker, Ref2VA's), which has nothing of its
  // own to download or link -- and a VERSION of a line (lightx2v's Turbo
  // LoRAs), shown on its line's row, chosen there.
  for (const auto& m : c->models()) {
    CHECK(placed.count(m.id) ==
          (m.files_of.empty() && m.version_of.empty() ? 1u : 0u));
    if (!m.version_of.empty()) {
      CHECK(placed.count(m.version_of) == 1u);
    }
  }
  const ModelEntry* lora = c->find("minimax-h3-turbo-8step");
  const ModelEntry* folder = c->find("minimax-h3-vdn");
  REQUIRE(lora && folder);

  const auto dir = test::temp_dir("links");
  const auto links = dir / "model-links.json";
  std::filesystem::create_directories(dir / "root");
  std::filesystem::create_directories(dir / "comfy" / "loras");
  std::filesystem::create_directories(dir / "vdn" / "weights");
  std::ofstream(dir / "comfy" / "loras" / "small.safetensors") << "x";
  std::ofstream(dir / "comfy" / "loras" / "big.safetensors") << "xxxxxxxx";
  std::ofstream(dir / "vdn" / "weights" / "a.safetensors") << "x";
  {
    ModelStore store({dir / "root"}, links);
    CHECK(store.info(*lora).state == InstallState::Missing);
    // A LoRA's folder: its largest .safetensors.
    REQUIRE_OK(store.link(*lora, dir / "comfy" / "loras"));
    const auto i = store.info(*lora);
    CHECK(i.state == InstallState::Installed && i.linked);
    CHECK(i.path().filename() == "big.safetensors");
    // A folder model's folder; nothing there is refused.
    REQUIRE_OK(store.link(*folder, dir / "vdn"));
    CHECK(store.info(*folder).state == InstallState::Installed);
    CHECK(!store.link(*folder, dir / "root").ok());
    CHECK(!store.link(*lora, dir / "nowhere").ok());
  }
  {
    // Kept: a new store reads them back.
    ModelStore store({dir / "root"}, links);
    CHECK(store.info(*lora).linked);
    store.unlink(lora->id);
    CHECK(store.info(*lora).state == InstallState::Missing);
    CHECK(store.link_of(folder->id) == std::filesystem::absolute(dir / "vdn"));
  }
}

// Unified memory's bandwidth, by the chip (Apple's figures): what a video
// summary's frame interval is chosen by (DESIGN §4i).
TEST(models, memory_bandwidth_by_chip)
{
  using models::memory_bandwidth_of_chip;
  CHECK(memory_bandwidth_of_chip("Apple M5", 10) == 153);
  CHECK(memory_bandwidth_of_chip("Apple M5 Pro", 20) == 307);
  CHECK(memory_bandwidth_of_chip("Apple M3 Pro", 18) == 150);
  CHECK(memory_bandwidth_of_chip("Apple M2 Pro", 19) == 200);
  CHECK(memory_bandwidth_of_chip("Apple M4 Max", 32) == 410);
  CHECK(memory_bandwidth_of_chip("Apple M4 Max", 40) == 546);
  CHECK(memory_bandwidth_of_chip("Apple M1 Ultra", 64) == 800);
  CHECK(memory_bandwidth_of_chip("Apple M1", 8) == 68);
  // A later generation, as M5's of its tier.
  CHECK(memory_bandwidth_of_chip("Apple M7 Pro", 24) == 307);
  CHECK(memory_bandwidth_of_chip("Intel(R) Core(TM) i9", 0) == 0);
}

// A folder offered for a model -- a link -- CHECKED (DESIGN §8b): the
// model found in or around it, the right one, whole. What a person picks
// by mistake -- the parent, a part, another model, the other partition,
// a copy cut short, a shard missing -- is found and said.
// DRAW THINGS CHECKPOINTS offered for a model are checked as its PARTS
// (models/drawthings.h): Qwen-Image 2.1's and MiniMax H3's DiTs, their
// Qwen3-VL text encoders (8B, 32B: told by width) and their VAEs, told as
// vpipe tells them -- another model's part, a store of nothing vpipe
// reads, one cut short, rotated 8-bit weights, a file named as another
// release refused -- the Turbo's DiT is told by its name alone, the
// base's tensors; a model takes only the parts its catalog names
// (Ref2VA's DiT is its own); a PyTorch .ckpt is not one; Draw Things'
// Models folder looked through for every part, a part with several files
// (an f16 beside an 8-bit) named for one to be chosen, the others
// linked. Custom's panel files a DiT as one. The store keeps the parts
// across a reload.
TEST(models, a_draw_things_model_is_checked)
{
  namespace fs = std::filesystem;
  using test::DrawThingsFixture;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* qi = c->find("qwen-image-2.1");
  const auto* qt = c->find("qwen-image-2.1-turbo");
  const auto* fl = c->find("minimax-h3-fl2va");
  const auto* rf = c->find("minimax-h3-ref2va");
  const auto* krea = c->find("krea2-turbo");
  REQUIRE(qi && qt && fl && rf && krea);
  const auto root = test::temp_dir("models-drawthings");
  const fs::path dt = root / "Models";
  fs::create_directories(dt);
  const fs::path dit = dt / "qwen_image_2.1_i8x.ckpt";
  const fs::path enc = dt / "qwen_3_vl_8b_instruct_i8x.ckpt";
  const fs::path vae = dt / "qwen_image_2.1_vae_f16.ckpt";
  const fs::path h3v = dt / "minimax_h3_vae_f16.ckpt";
  const fs::path junk = dt / "sd_v1.5_f16.ckpt";
  const fs::path tdit = dt / "qwen_image_2.1_turbo_i8x.ckpt";
  REQUIRE(DrawThingsFixture::qwen_image_21().write(tdit));
  REQUIRE(DrawThingsFixture::qwen_image_21().write(dit));
  REQUIRE(DrawThingsFixture::qwen3_vl(4096).write(enc));
  REQUIRE(DrawThingsFixture::qwen_image_21_vae().write(vae));
  REQUIRE(DrawThingsFixture::minimax_h3_vae().write(h3v));
  REQUIRE(DrawThingsFixture::unknown().write(junk));
  const fs::path big = root / "qwen_3_vl_32b_i8x.ckpt";
  REQUIRE(DrawThingsFixture::qwen3_vl(5120).write(big));

  // What each store is.
  DrawThingsStore s = read_drawthings(dit);
  CHECK(s.store && s.error.empty() && s.part == "dit");
  CHECK(s.family == "qwen-image-21");
  CHECK(s.tensors == 4 && s.eight_bit == 4 && !s.cut_short());
  s = read_drawthings(enc);
  CHECK(s.part == "encoder" && s.family == "qwen3-vl" && s.width == 4096);
  CHECK(read_drawthings(big).width == 5120);
  s = read_drawthings(vae);
  CHECK(s.part == "vae" && s.family == "qwen-image-21-vae");
  s = read_drawthings(h3v);
  CHECK(s.part == "vae" && s.family == "minimax-h3-vae");
  s = read_drawthings(junk);
  CHECK(s.store && s.part.empty());

  // Each part, for the model it is.
  ModelCheck ok = check_model(*qi, dit, &*c);
  CHECK(ok.usable && ok.confirmed && ok.path == dit);
  CHECK((ok.parts == std::map<std::string, fs::path>{{"dit", dit}}));
  CHECK(note_keys(ok).front() == "core.check_drawthings_dit");
  CHECK(has_key(ok, "core.check_drawthings_eight_bit"));
  CHECK(has_key(ok, "core.check_drawthings_configs"));
  CHECK(ok.to_json()["parts"]["dit"] == dit.string());
  const ModelCheck e8 = check_model(*qi, enc, &*c);
  CHECK(e8.usable && e8.parts.at("encoder") == enc);
  CHECK(note_keys(e8).front() == "core.check_drawthings_encoder");
  CHECK(!has_key(e8, "core.check_drawthings_eight_bit"));
  const ModelCheck v = check_model(*qi, vae, &*c);
  CHECK(v.usable && v.parts.at("vae") == vae);
  CHECK(has_key(v, "core.check_drawthings_texture_fix"));
  CHECK(check_model(*fl, big, &*c).usable);
  CHECK(check_model(*fl, h3v, &*c).parts.at("vae") == h3v);
  // The Turbo takes the shared encoder and VAE, and its own DiT -- by its
  // name, the tensors being the base's; Ref2VA no DiT.
  CHECK(check_model(*qt, enc, &*c).usable);
  CHECK(check_model(*qt, vae, &*c).usable);
  const ModelCheck td = check_model(*qt, tdit, &*c);
  CHECK(td.usable && td.parts.at("dit") == tdit);
  CHECK(note_keys(check_model(*qt, dit, &*c)).front() ==
        "core.check_drawthings_unnamed");
  CHECK(note_keys(check_model(*qi, tdit, &*c)).front() ==
        "core.check_drawthings_release");
  CHECK(check_model(*rf, big, &*c).usable);
  CHECK(check_model(*rf, h3v, &*c).usable);
  // Another model's part: by what it is.
  const ModelCheck w = check_model(*fl, enc, &*c);
  CHECK(note_keys(w).front() == "core.check_drawthings_wrong");
  CHECK(w.notes.front().message["args"]["found"] ==
        "Qwen3-VL 8B text encoder");
  CHECK(note_keys(check_model(*qi, big, &*c)).front() ==
        "core.check_drawthings_wrong");
  CHECK(note_keys(check_model(*qi, h3v, &*c)).front() ==
        "core.check_drawthings_wrong");
  CHECK(note_keys(check_model(*fl, dit, &*c)).front() ==
        "core.check_drawthings_wrong");
  CHECK(note_keys(check_model(*krea, dit, &*c)).front() ==
        "core.check_drawthings_not_for_model");
  CHECK(note_keys(check_model(*qi, junk, &*c)).front() ==
        "core.check_drawthings_other");
  // H3's: FL2VA's DiT, not a file named as Ref2VA's.
  const fs::path fd = root / "minimax_h3_fl2va_i8x.ckpt";
  const fs::path rd = root / "minimax_h3_ref2va_i8x.ckpt";
  REQUIRE(DrawThingsFixture::minimax_h3().write(fd));
  REQUIRE(DrawThingsFixture::minimax_h3().write(rd));
  CHECK(check_model(*fl, fd, &*c).usable);
  CHECK(note_keys(check_model(*fl, rd, &*c)).front() ==
        "core.check_drawthings_release");
  // Cut short; rotated 8-bit weights; the raw codec, no 8-bit note.
  auto cut = DrawThingsFixture::qwen_image_21();
  cut.short_by = 100;
  const fs::path cq = root / "cut.ckpt";
  REQUIRE(cut.write(cq));
  CHECK(read_drawthings(cq).cut_short());
  CHECK(note_keys(check_model(*qi, cq, &*c)).front() ==
        "core.check_cut_short");
  auto rot = DrawThingsFixture::qwen_image_21();
  rot.rotated = true;
  const fs::path rq = root / "rotated.ckpt";
  REQUIRE(rot.write(rq));
  CHECK(note_keys(check_model(*qi, rq, &*c)).front() ==
        "core.check_drawthings_rotated");
  auto raw = DrawThingsFixture::qwen_image_21();
  raw.codec = DrawThingsFixture::kRaw;
  const fs::path wq = root / "raw.ckpt";
  REQUIRE(raw.write(wq));
  const ModelCheck rawc = check_model(*qi, wq, &*c);
  CHECK(rawc.usable && !has_key(rawc, "core.check_drawthings_eight_bit"));
  // A PyTorch .ckpt (a zip): not a store, not a model's part.
  const fs::path pt = root / "LQ_proj_in.ckpt";
  std::ofstream(pt, std::ios::binary) << "PK\x03\x04 not sqlite";
  CHECK(!looks_like_drawthings(pt));
  const ModelCheck ptc = check_model(*qi, pt, &*c);
  CHECK(!ptc.usable && ptc.parts.empty());

  // Draw Things' Models chosen: every Qwen-Image part in it, found.
  ModelCheck in = check_model(*qi, dt, &*c);
  CHECK(in.usable && in.path == dt && in.moved == "down");
  CHECK((in.parts == std::map<std::string, fs::path>{
                         {"dit", dit}, {"encoder", enc}, {"vae", vae}}));
  CHECK(!has_key(in, "core.check_found_inside"));  // each part says it
  CHECK(in.notes.size() == 6);
  // ...H3 FL2VA's, its VAEs alone: that file.
  ModelCheck hv = check_model(*fl, dt, &*c);
  CHECK(hv.usable && hv.path == h3v);
  CHECK(has_key(hv, "core.check_found_inside"));
  CHECK((hv.parts == std::map<std::string, fs::path>{{"vae", h3v}}));
  // ...the Turbo's: its own DiT beside the shared two.
  ModelCheck tin = check_model(*qt, dt, &*c);
  CHECK(tin.usable && tin.parts.size() == 3);
  CHECK(tin.parts.at("dit") == tdit);
  // ...two DiTs (an f16 beside the 8-bit): which, asked -- the encoder
  // and VAE linked.
  const fs::path f16 = dt / "qwen_image_2.1_f16.ckpt";
  REQUIRE(DrawThingsFixture::qwen_image_21().write(f16));
  ModelCheck two = check_model(*qi, dt, &*c);
  CHECK(two.usable);
  CHECK((two.parts == std::map<std::string, fs::path>{
                          {"encoder", enc}, {"vae", vae}}));
  CHECK(note_keys(two).front() == "core.check_drawthings_ambiguous");
  CHECK(two.notes.front().level == ModelCheck::Level::Warning);
  // ...nothing but the two: refused, which asked.
  const fs::path only = root / "Two";
  fs::create_directories(only);
  fs::copy_file(dit, only / dit.filename());
  fs::copy_file(f16, only / f16.filename());
  ModelCheck none2 = check_model(*qi, only, &*c);
  CHECK(!none2.usable && none2.parts.empty());
  CHECK(note_keys(none2).front() == "core.check_drawthings_ambiguous");
  // A folder of neither: the download's own refusal.
  fs::create_directories(root / "empty");
  const ModelCheck none = check_model(*qi, root / "empty", &*c);
  CHECK(!none.usable && none.parts.empty());

  // Custom's panel: a DiT is one; an encoder or a VAE is not a weight
  // it takes.
  CHECK(checkpoint_kind(dit) == "dit");
  CHECK(checkpoint_kind(enc).empty());
  CHECK(checkpoint_kind(vae).empty());
  CHECK(checkpoint_kind(pt).empty());
  const Json k = classify_checkpoint(dit, Json::array());
  CHECK(k["kind"] == "dit" && k["family"] == "qwen-image-21");

  // The store keeps the parts linked apart, beside a model's link,
  // across a reload; a reader of strings alone keeps its links.
  const fs::path links = root / "model-links.json";
  {
    ModelStore store({root / "store"}, links);
    REQUIRE_OK(store.link_part(*qi, "dit", dit));
    REQUIRE_OK(store.link_part(*qi, "encoder", enc));
    REQUIRE_OK(store.link_part(*qi, "vae", vae));
    CHECK(store.part_links_of(qi->id).size() == 3);
    const InstallInfo i = store.info(*qi);
    CHECK(i.part("dit") == dit && i.part("encoder") == enc);
    CHECK(i.parts.at("vae").present);
    CHECK(i.state == InstallState::Missing);
    CHECK(!store.link_part(*qi, "dit", root / "gone.ckpt").ok());
  }
  {
    ModelStore store({root / "store"}, links);
    CHECK(store.part_links_of(qi->id).at("vae") == vae);
    fs::remove(vae);
    store.rescan();
    const InstallInfo i = store.info(*qi);
    CHECK(!i.parts.at("vae").present && i.part("vae").empty());
    CHECK(i.part("dit") == dit);
    store.unlink_parts(qi->id);
    CHECK(store.part_links_of(qi->id).empty());
    CHECK(store.info(*qi).parts.empty());
  }
}

// FISH AUDIO DRAMA 3: a family of its own, its two checkpoints -- the
// FP8 release and its int4 -- each a speech model of 16 speakers that
// takes no length, told apart by how their weights are stored.
// DFlash 2's drafters for Qwen3.8 27B and for Flash-Next are one class,
// told apart by their width -- each model names its own, and a link of
// one for the other is refused.
TEST(models, the_dflash_drafters_are_told_apart_by_their_width)
{
  namespace fs = std::filesystem;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* d27 = c->find("qwen3.8-27b-dflash2");
  const auto* dfn = c->find("qwen3.8-flash-next-dflash2");
  const auto* next = c->find("qwen3.8-flash-next");
  REQUIRE(d27 && dfn && next);
  CHECK(dfn->role == "drafter" && dfn->hf_path ==
                                      "incoai/Qwen3.8-Flash-Next-DFlash2");
  CHECK(jget<std::string>(jget(next->engine, "vpipe", Json::object()),
                          "dflash_drafter", "") == dfn->id);
  CHECK(jget(jget(jget(dfn->engine, "vpipe", Json::object()), "held_gb",
                  Json::object()), "8", 0.0) == 0.6);
  const auto root = test::temp_dir("models-dflash");
  auto fake = [&](const fs::path& dir, int width) {
    fs::create_directories(dir);
    std::ofstream(dir / "config.json")
        << R"({"architectures": ["DFlash2DraftModel"], "model_type": )"
           R"("qwen3", "dflash_config": {"block_size": 8}, )"
           R"("hidden_size": )" << width << "}";
    write_safetensors(dir / "model.safetensors", {{"fc.weight", {4, 4}}});
  };
  const fs::path a = root / "incoai" / "Qwen3.8-Flash-Next-DFlash2";
  const fs::path b = root / "incoai" / "Qwen3.8-27B-DFlash2";
  fake(a, 2560);
  fake(b, 5120);
  CHECK(check_model(*dfn, a, &*c).confirmed);
  CHECK(check_model(*d27, b, &*c).confirmed);
  const ModelCheck wrong = check_model(*d27, a, &*c);
  CHECK(!wrong.usable);
  CHECK(note_keys(wrong).front() == "core.check_wrong_model");
  CHECK(!check_model(*dfn, b, &*c).usable);
}

TEST(models, drama3_s_two_checkpoints_are_told_apart)
{
  namespace fs = std::filesystem;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto& fams = c->families();
  const auto fam = std::ranges::find(fams, std::string("drama3"),
                                     &Family::id);
  REQUIRE(fam != fams.end());
  CHECK(fam->features == std::vector<std::string>{"speech-gen"});
  REQUIRE(fam->members.size() == 2);
  const auto* fp8 = c->find("drama-3");
  const auto* int4 = c->find("drama-3-int4");
  REQUIRE(fp8 && int4);
  for (const auto* m : {fp8, int4}) {
    CHECK(m->has(Capability::TextToSpeech));
    Json j;
    to_json(j, *m);
    CHECK(jget(j, "speakers", 0) == 16);
    CHECK(!jget(j, "speech_length", true));
  }
  Json moss;
  to_json(moss, *c->find("moss-tts-v1.5"));
  CHECK(jget(moss, "speakers", 0) == 1 && jget(moss, "speech_length", false));
  // Auto speaks in a voice with Drama 3 first, the release ahead.
  CHECK(fp8->min_ram_gb > int4->min_ram_gb);

  const auto root = test::temp_dir("models-drama3");
  auto fake = [&](const fs::path& dir, const char* method) {
    fs::create_directories(dir);
    std::ofstream(dir / "config.json")
        << R"({"model_type": "fish_omni", "quantization_config": )"
           R"({"quant_method": ")" << method << R"("}})";
    write_safetensors(dir / "model-00001-of-00001.safetensors",
                      {{"lm.weight", {4, 4}}});
  };
  const fs::path a = root / "fishaudio" / "drama-3-int4";
  fake(a, "drama3-int4");
  CHECK(check_model(*int4, a, &*c).usable);
  const ModelCheck wrong = check_model(*fp8, a, &*c);
  CHECK(!wrong.usable);
  CHECK(note_keys(wrong).front() == "core.check_wrong_model");
  const fs::path b = root / "fishaudio" / "drama-3";
  fake(b, "bsgemm-moe");
  CHECK(check_model(*fp8, b, &*c).usable);
  CHECK(!check_model(*int4, b, &*c).usable);
}

TEST(models, a_linked_folder_is_checked)
{
  namespace fs = std::filesystem;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* krea = c->find("krea2-turbo");
  REQUIRE(krea);
  const auto root = test::temp_dir("models-check");
  const fs::path pipe = root / "krea" / "Krea-2-Turbo";
  fake_pipeline(pipe);

  ModelCheck ok = check_model(*krea, pipe, &*c);
  CHECK(ok.usable && ok.confirmed);
  CHECK(ok.path == pipe);
  CHECK(ok.identity == "Krea2Pipeline");
  CHECK(ok.weight_files == 4);
  CHECK(ok.moved.empty());
  CHECK(note_keys(ok).front() == "core.check_confirmed");
  CHECK(ok.to_json()["notes"][0]["level"] == "info");

  // Its parent chosen, or a part of it, or one of its files: the
  // pipeline.
  ModelCheck down = check_model(*krea, root, &*c);
  CHECK(down.usable && down.path == pipe && down.moved == "down");
  CHECK(has_key(down, "core.check_found_inside"));
  ModelCheck up = check_model(*krea, pipe / "transformer", &*c);
  CHECK(up.usable && up.path == pipe && up.moved == "up");
  CHECK(has_key(up, "core.check_found_above"));
  CHECK(check_model(*krea, pipe / "transformer" /
                               "dit-00001-of-00002.safetensors", &*c)
            .path == pipe);

  // Another model: refused, named.
  const fs::path klein = root / "bfl" / "FLUX.2-klein-9B";
  fake_pipeline(klein, "Flux2KleinPipeline", "Flux2Transformer2DModel");
  ModelCheck wrong = check_model(*krea, klein, &*c);
  CHECK(!wrong.usable);
  CHECK(note_keys(wrong).front() == "core.check_wrong_model");
  CHECK(jget<std::string>(wrong.error()["args"], "found", "") ==
        "Flux2KleinPipeline");
  // Two copies inside: which one is the person's to say -- unless one is
  // named as the repo is.
  const fs::path both = root / "both";
  fake_pipeline(both / "a");
  fake_pipeline(both / "b");
  CHECK(note_keys(check_model(*krea, both, &*c)).front() ==
        "core.check_several");
  fake_pipeline(both / "Krea-2-Turbo");
  CHECK(check_model(*krea, both, &*c).path == both / "Krea-2-Turbo");
  // Nothing of it anywhere in it.
  const fs::path empty = root / "empty";
  fs::create_directories(empty / "x");
  CHECK(note_keys(check_model(*krea, empty, &*c)).front() ==
        "core.check_not_there");

  // Not whole: a part cut short, a shard missing, a tensor of the index
  // in none, a component missing, a download unfinished.
  const fs::path broken = root / "broken" / "Krea-2-Turbo";
  fake_pipeline(broken);
  write_safetensors(broken / "vae" / "diffusion_pytorch_model.safetensors",
                    {{"decoder.conv_in.weight", {16, 16, 3, 3}}}, 100);
  fs::remove(broken / "transformer" / "dit-00002-of-00002.safetensors");
  write_safetensors(broken / "transformer" /
                        "dit-00001-of-00002.safetensors",
                    {{"blocks.0.attn.to_q.weight", {256, 256}}});
  fs::remove_all(broken / "text_encoder");
  std::ofstream(broken / "transformer" / "dit-3.safetensors.part") << "x";
  ModelCheck bad = check_model(*krea, broken, &*c);
  CHECK(!bad.usable);
  for (const char* k : {"core.check_cut_short", "core.check_parts_missing",
                        "core.check_tensors_missing",
                        "core.check_component_missing",
                        "core.check_unfinished"}) {
    CHECK(has_key(bad, k));
  }
  // A Comfy-Org repack: not as its download is, run as it is.
  const fs::path repack = root / "repack";
  write_safetensors(repack / "diffusion_models" / "krea2.safetensors",
                    {{"x.weight", {64, 64}}});
  ModelCheck rp = check_model(*krea, repack, &*c);
  CHECK(rp.usable && !rp.confirmed);
  CHECK(note_keys(rp).front() == "core.check_unconfirmed");

  // One repo, two models: FL2VA is not its Ref2VA; the repo chosen, its
  // own folder in it.
  const auto* fl = c->find("minimax-h3-fl2va");
  REQUIRE(fl);
  const fs::path h3 = root / "MiniMax-H3";
  fake_pipeline(h3 / "FL2VA", "MiniMaxH3Pipeline", "MiniMaxH3DiTModel");
  fake_pipeline(h3 / "Ref2VA", "MiniMaxH3Pipeline", "MiniMaxH3DiTModel");
  CHECK(note_keys(check_model(*fl, h3 / "Ref2VA", &*c)).front() ==
        "core.check_wrong_part");
  ModelCheck repo = check_model(*fl, h3, &*c);
  CHECK(repo.usable && repo.path == h3 / "FL2VA");

  // A LoRA: a file whose tensors are a LoRA's -- or the largest in a
  // folder of them; a TAE's are not.
  const auto* lora = c->find("minimax-h3-turbo-4step");
  REQUIRE(lora);
  const fs::path loras = root / "loras";
  write_safetensors(loras / "turbo.safetensors",
                    {{"blocks.0.attn.to_q.lora_A.weight", {8, 64}},
                     {"blocks.0.attn.to_q.lora_B.weight", {64, 8}}});
  write_safetensors(loras / "small.safetensors",
                    {{"x.lora_A.weight", {2, 2}}});
  ModelCheck lc = check_model(*lora, loras, &*c);
  CHECK(lc.usable && lc.confirmed);
  CHECK(lc.path == loras / "turbo.safetensors");
  write_safetensors(root / "tae.safetensors",
                    {{"decoder.1.weight", {8, 8}}});
  CHECK(note_keys(check_model(*lora, root / "tae.safetensors", &*c))
            .front() == "core.check_wrong_tensors");
}

// A COMPRESSED copy (DESIGN §8b): what each width would take, from the
// headers -- a part's matrices at bits/8 + 4/64 bytes a weight, its norms
// and embeddings as they are, the rest hard-linked -- and the store
// finding the copy, marked, before the roots.
TEST(models, a_compressed_copy_is_estimated_and_found)
{
  namespace fs = std::filesystem;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* krea = c->find("krea2-turbo");
  REQUIRE(krea);
  REQUIRE(krea->compress.size() == 2);
  CHECK(krea->compress[0].target == "dit");
  CHECK(krea->compress[1].target == "text_encoder");
  const auto* klein = c->find("flux2-klein-9b");
  REQUIRE(klein && klein->compress.size() == 2);
  CHECK(jget(klein->compress[0].options_4bit, "awq", false));
  // Only the models whose engine runs the copy.
  CHECK(c->find("yue2-3b")->compress.empty());

  const auto root = test::temp_dir("models-compress");
  const fs::path dir = root / krea->hf_path;
  fake_pipeline(dir);
  CHECK(compress_part_folder(dir, "dit") == "transformer");
  CHECK(compress_part_folder(dir, "text_encoder") == "text_encoder");
  const auto e8 = estimate_compressed(dir, krea->compress, 8);
  const auto e4 = estimate_compressed(dir, krea->compress, 4);
  CHECK(e8.original > 0);
  CHECK(e4.total < e8.total && e8.total < e8.original);
  // The DiT's two 256 x 256 at 8 bits; its norm, the encoder's
  // embeddings as they are; its 128 x 64 at 8 bits.
  const std::uint64_t q8 = 2 * 256 * 256 * 17 / 16 + 256 * 2 +
                           512 * 64 * 2 + 128 * 64 * 17 / 16;
  const std::uint64_t meta = e8.written - q8;
  CHECK(meta < 2000);  // the two configs and the index, as they are

  // The store: a copy marked for it, before the roots; one marked for
  // another model, or not marked, is nothing.
  ModelStore store({root});
  CHECK(store.info(*krea).compressed_bits == 0);
  const fs::path copy = store.compressed_dir(krea->id, 4);
  CHECK(copy == root / "compressed" / "krea2-turbo-4bit");
  fake_pipeline(copy);
  store.rescan();
  CHECK(store.info(*krea).dir == dir);
  std::ofstream(copy / ModelStore::kCompressedMarker)
      << Json{{"model", "qwen-image-2.1"}, {"bits", 4}}.dump();
  store.rescan();
  CHECK(store.info(*krea).dir == dir);
  std::ofstream(copy / ModelStore::kCompressedMarker)
      << Json{{"model", krea->id}, {"bits", 4}}.dump();
  store.rescan();
  const auto info = store.info(*krea);
  CHECK(info.compressed_bits == 4);
  CHECK(info.dir == copy);
  CHECK(info.state == InstallState::Installed);

  // MAGI-2-preview (vpipe's MAGI-2 packs): 8 bits alone, its preview DiT,
  // its refiner and its encoder a pass each -- the preview's routed
  // experts, 3-D stacks, packed too -- and a pack split only where both
  // Macs' vpipe lists "magi2-packs".
  CHECK(krea->compress_bits == std::vector<int>({8, 4}));
  const auto* magi = c->find("magi2-preview");
  REQUIRE(magi && magi->compress.size() == 3);
  CHECK(magi->compress_bits == std::vector<int>({8}));
  CHECK(magi->compress[0].target == "preview" && magi->compress[0].stacks);
  CHECK(magi->compress[1].target == "refiner" && !magi->compress[1].stacks);
  CHECK(magi->compress[2].target == "text_encoder");
  CHECK(jget<std::string>(jget(jget(magi->engine, "vpipe", Json::object()),
                               "tensor_parallel", Json::object()),
                          "packs", "") == "magi2-packs");
  const fs::path mroot = root / magi->hf_path;
  write_safetensors(mroot / "preview" / "model.safetensors",
                    {{"blocks.0.mlp.W_up", {4, 256, 64}},
                     {"blocks.0.attn.linear_qkv.weight", {256, 64}}});
  write_safetensors(mroot / "refiner" / "model.safetensors",
                    {{"blocks.0.mlp.W_up", {4, 256, 64}}});
  CHECK(compress_part_folder(mroot, "preview") == "preview");
  const auto m8 = estimate_compressed(mroot, magi->compress, 8);
  // The preview's stack and matrix at 8 bits; the refiner's 3-D tensor,
  // its part packing no stacks, as it is.
  const std::uint64_t pq8 = (4 * 256 * 64 + 256 * 64) * 17 / 16;
  const std::uint64_t rest = 4 * 256 * 64 * 2;
  CHECK(m8.written >= pq8 + rest && m8.written < pq8 + rest + 2000);
  // Widths outside 8 / 4, or none, are not taken.
  for (const Json& bits : {Json::array({2}), Json::array()}) {
    Json w = {{"models", Json::array(
                             {{{"id", "v"}, {"hf_path", "o/v"},
                               {"compress", {{"bits", bits},
                                             {"parts", Json::array(
                                   {{{"target", "dit"}}})}}}}})}};
    CHECK(!Catalog::parse(w).ok());
  }

  // A compress block on a single-file model, or a part with no target,
  // is not taken.
  Json one = {{"models", Json::array(
                             {{{"id", "v"}, {"hf_path", "o/v"},
                               {"file", "v.safetensors"},
                               {"compress", {{"parts", Json::array(
                                   {{{"target", "dit"}}})}}}}})}};
  CHECK(!Catalog::parse(one).ok());
  Json bare = {{"models", Json::array(
                              {{{"id", "v"}, {"hf_path", "o/v"},
                                {"compress", {{"parts", Json::array(
                                    {Json::object()})}}}}})}};
  CHECK(!Catalog::parse(bare).ok());
}

// MOSS-IMAGE's Custom (vpipe 3b34e70a): its steps by preset -- the
// reference's 50 at Fine, 30 and 20 below, each two forwards under CFG --
// its guidance, an option of its own on the config stage, and its shift,
// which its config stage takes (`config_shift`, 5) rather than a
// scheduler; Base and SFT alike, and in Capabilities' tree.
TEST(models, moss_image_offers_its_steps_guidance_and_shift)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  TuningContext m5;
  m5.matrix_cores = true;
  const auto opt = [](const Json& opts, const char* key) {
    for (const auto& o : opts["options"]) {
      if (o["key"] == key) {
        return o;
      }
    }
    return Json();
  };
  for (const char* id : {"moss-image-sft", "moss-image-base"}) {
    const ModelEntry* m = c->find(id);
    REQUIRE(m);
    CHECK(m->family == "moss-image");
    CHECK(m->has(Capability::TextToImage));
    CHECK(!m->has(Capability::ImageEdit));
    CHECK(m->hf_path.starts_with("OpenMOSS-Team/MOSS-Image-"));
    // Streamed, as the other DiTs: no larger Mac asked for.
    CHECK(m->min_ram_gb == 16);
    const Json listed = tuning_options(*m, m5, "balanced", false);
    const Json shift = opt(listed, "shift");
    REQUIRE(shift.is_object());
    CHECK(shift["available"] == true);
    const Json g = opt(listed, "guidance_scale");
    REQUIRE(g.is_object());
    CHECK(g["type"] == "real");
    CHECK(jget(g, "declared", false));
    CHECK(opt(listed, "i8_gemm_tier").is_object());
    // Its VAE is FLUX.2's small decoder: the codec's int8 too (eeec3c5c).
    CHECK(opt(listed, "vae_i8_gemm").is_object());
    const Json fine = resolve_tuning(*m, m5, "quality", false);
    const Json med = resolve_tuning(*m, m5, "balanced", false);
    const Json fast = resolve_tuning(*m, m5, "speed", false);
    CHECK(fine["steps"] == 50 && med["steps"] == 30 && fast["steps"] == 18);
    CHECK(fine["shift"] == 5.0);
    CHECK(med["guidance_scale"] == 3.0);
    CHECK(fine["i8_gemm"] == false && med["i8_gemm"] == true);
    // Fast on an M5: Sage with its int8 P*V, int8 Per Token, no Sol;
    // without matrix cores its 18 steps with Sol in their place.
    CHECK(fast["sol_attn"] == false && fast["sage_attn"] == true);
    CHECK(fast["sage_pv8"] == true && fast["i8_gemm"] == true);
    CHECK(fast["i8_gemm_tier"] == "token");
    const Json old = resolve_tuning(*m, TuningContext{}, "speed", false);
    CHECK(old["steps"] == 18 && old["sol_attn"] == true);
    CHECK(old["sol_tau"] == 0.0 && old["sage_attn"] == false);
    const Json moved = resolve_tuning(*m, m5, "balanced", false,
                                      {{"guidance_scale", 5.0},
                                       {"shift", 4.0}});
    CHECK(moved["guidance_scale"] == 5.0 && moved["shift"] == 4.0);
  }
  bool listed = false;
  for (const auto& f : c->families()) {
    listed = listed || f.id == "moss-image";
  }
  CHECK(listed);
}

TEST(models, a_helpers_context_is_its_own_as_memory_holds_it)
{
  namespace fs = std::filesystem;
  const auto root = test::temp_dir("models-context");
  // A model that also sees, a hybrid: its text_config's, its K/V the
  // full-attention layers' alone (Qwen3.8 27B: 16 of 64, 64 KB a token).
  const fs::path vl = root / "vl";
  fs::create_directories(vl);
  Json types = Json::array();
  for (int i = 0; i < 64; ++i) {
    types.push_back(i % 4 == 3 ? "full_attention" : "linear_attention");
  }
  std::ofstream(vl / "config.json") << Json{
      {"model_type", "qwen3_5"},
      {"text_config", {{"max_position_embeddings", 262144},
                       {"num_hidden_layers", 64},
                       {"layer_types", types},
                       {"num_attention_heads", 24},
                       {"num_key_value_heads", 4},
                       {"head_dim", 256}}}}.dump();
  const LanguageContext big = language_context(vl);
  CHECK(big.tokens == 262144);
  CHECK(big.kv_bytes == 65536);
  // By its interval (Qwen3.5 9B: 8 of 32); a dense one's every layer, its
  // head the hidden size's share.
  const fs::path lm = root / "lm";
  fs::create_directories(lm);
  std::ofstream(lm / "config.json") << Json{
      {"max_position_embeddings", 262144}, {"num_hidden_layers", 32},
      {"full_attention_interval", 4}, {"num_key_value_heads", 4},
      {"head_dim", 256}}.dump();
  CHECK(language_context(lm).kv_bytes == 32768);
  std::ofstream(lm / "config.json") << Json{
      {"max_position_embeddings", 32768}, {"num_hidden_layers", 28},
      {"num_attention_heads", 16}, {"num_key_value_heads", 8},
      {"hidden_size", 2048}}.dump();
  CHECK(language_context(lm).tokens == 32768);
  CHECK(language_context(lm).kv_bytes == 28u * 2 * 8 * 128 * 2);

  // All of it on a 256 GB Mac; on 24 GB what a quarter of the memory
  // the weights leave holds at the pool's peak; never under 32,768 (an
  // agent's head is ~15,000), never over the model's.
  constexpr std::uint64_t GB = 1ull << 30;
  const auto w27 = static_cast<std::uint64_t>(16.1e9);
  CHECK(helper_context(big, 256 * GB, w27) == 262144);
  CHECK(helper_context(big, 64 * GB, w27) == 100352);
  CHECK(helper_context(big, 24 * GB, w27) == 32768);
  CHECK(helper_context(big, 16 * GB, w27) == 32768);
  CHECK(helper_context(big, 0, w27) == 262144);
  CHECK(helper_context(language_context(lm), 256 * GB, 0) == 32768);

  // Saying none, unreadable, missing: 0 -- the engine's own then.
  const fs::path none = root / "none";
  fs::create_directories(none);
  std::ofstream(none / "config.json") << Json{{"model_type", "x"}}.dump();
  CHECK(language_context(none).tokens == 0);
  CHECK(helper_context(language_context(none), 24 * GB, 0) == 0);
  std::ofstream(none / "config.json") << "{not json";
  CHECK(language_context(none).tokens == 0);
  CHECK(language_context(root / "missing").tokens == 0);
}

// A helper shipped as a GGUF, no config.json beside it (Ternary-Bonsai 2's
// folder): its context and a token's K/V from the GGUF's header -- the
// model's file, not its vision projector -- read past arrays, strings and
// floats to the architecture's numbers.
TEST(models, a_gguf_helpers_context_is_its_headers)
{
  namespace fs = std::filesystem;
  const auto root = test::temp_dir("models-gguf");
  struct Out {
    std::string b;
    void u32(std::uint32_t v) { b.append(reinterpret_cast<char*>(&v), 4); }
    void u64(std::uint64_t v) { b.append(reinterpret_cast<char*>(&v), 8); }
    void str(const std::string& s) { u64(s.size()); b += s; }
    void key(const std::string& k, std::uint32_t type) { str(k); u32(type); }
  };
  auto write = [](const fs::path& f, const std::string& arch, bool full) {
    Out o;
    o.b = "GGUF";
    o.u32(3);
    o.u64(0);
    o.u64(full ? 14 : 2);
    o.key("general.architecture", 8);
    o.str(arch);
    o.key("general.sampling.temp", 6);
    o.u32(0x3f800000);
    if (full) {
      o.key("general.size_label", 8);
      o.str("27B");
      o.key("qwen35.block_count", 4);
      o.u32(64);
      o.key("qwen35.context_length", 4);
      o.u32(262144);
      o.key("qwen35.attention.head_count", 4);
      o.u32(24);
      // An array of numbers, and one of strings, before the rest.
      o.key("qwen35.rope.dimension_sections", 9);
      o.u32(5);
      o.u64(4);
      for (int i = 0; i < 4; ++i) { o.u32(11); }
      o.key("prism.hadamard.weight_names", 9);
      o.u32(8);
      o.u64(2);
      o.str("output.weight");
      o.str("blk.0.attn_qkv.weight");
      o.key("prism.hadamard.gdn_v_grouped", 7);
      o.b += '\x01';
      o.key("qwen35.attention.head_count_kv", 4);
      o.u32(4);
      o.key("qwen35.attention.key_length", 4);
      o.u32(256);
      o.key("qwen35.attention.value_length", 4);
      o.u32(256);
      o.key("qwen35.full_attention_interval", 4);
      o.u32(4);
      o.key("tokenizer.ggml.model", 8);
      o.str("gpt2");
      o.key("qwen35.context_length", 4);  // past the tokenizer: unread
      o.u32(7);
    }
    std::ofstream(f, std::ios::binary) << o.b;
  };
  const fs::path dir = root / "prism-ml" / "Ternary-Bonsai-2-27B-gguf";
  fs::create_directories(dir);
  // The projector sorts first; it is not the model.
  write(dir / "A-mmproj-BF16.gguf", "clip", false);
  write(dir / "Ternary-Bonsai-2-27B-PTQ1_0.gguf", "qwen35", true);
  const LanguageContext c = language_context(dir);
  CHECK(c.tokens == 262144);
  // 16 full-attention layers of 64, 4 K/V heads, 256 wide keys and
  // values, f16: 64 KB a token, as vpipe books Bonsai's K/V.
  CHECK(c.kv_bytes == 65536);
  CHECK(language_context(dir / "Ternary-Bonsai-2-27B-PTQ1_0.gguf").tokens ==
        262144);
  // Not a GGUF, nothing to read: none.
  const fs::path bad = root / "bad";
  fs::create_directories(bad);
  std::ofstream(bad / "model.gguf") << "GGML not quite";
  CHECK(language_context(bad).tokens == 0);
}

// Ternary-Bonsai 2 27B: a helper by name only (never Auto's), its PTQ1_0
// packing fetched from a repo of two, checked by its files, run at f16
// with no drafter, offered from 16 GB.
TEST(models, ternary_bonsai_is_a_helper_by_name)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* b = c->find("ternary-bonsai-2-27b");
  REQUIRE(b);
  CHECK(b->role == "assistant" && b->by_name);
  CHECK(b->has(Capability::PromptEnhance));
  CHECK(b->fetch_variant == "PTQ1_0");
  CHECK(b->license == "apache-2.0");
  const Json vp = jget(b->engine, "vpipe", Json::object());
  CHECK(jget(vp, "mtp", true) == false);
  CHECK(jget<std::string>(vp, "compute_dtype", "") == "f16");
  CHECK(jget<std::string>(vp, "mtp_drafter", "").empty() &&
        jget<std::string>(vp, "dflash_drafter", "").empty());
  HardwareInfo air = box(16);
  air.gpu_working_set_bytes = std::uint64_t{11} << 30;
  CHECK(fits_as_assistant(*b, air));
  // Installed alone on a 24 GB Mac: still not Auto's.
  auto root = test::temp_dir("models-bonsai");
  const auto dir = root / b->hf_path;
  std::filesystem::create_directories(dir);
  for (const char* f : {"Ternary-Bonsai-2-27B-PTQ1_0.gguf",
                        "Ternary-Bonsai-2-27B-mmproj-BF16.gguf"}) {
    std::ofstream(dir / f) << "GGUF";
  }
  ModelStore store({root});
  CHECK(store.info(*b).state == InstallState::Installed);
  const ModelEntry* a = pick_assistant(*c, store, box(24));
  CHECK(!a || a->id != b->id);
  // Listed among the helpers.
  bool listed = false;
  for (const auto& f : c->families()) {
    for (const auto& m : f.members) {
      listed = listed || (f.id == "helpers" && m.model == b->id);
    }
  }
  CHECK(listed);
}

// Inkling 2 Mini: a helper by name only, Unsloth's UD-Q4_K_M fetched with
// the BF16 projector and the Q8_0 DSpark drafter (vpipe's variant of
// three), installed when all three are, its GGUF the model's path; it
// sees, drafts with DSpark, runs at f16, from 32 GB.
TEST(models, inkling_2_mini_is_a_helper_by_name)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("inkling-2-mini-q4km");
  REQUIRE(m);
  CHECK(m->role == "assistant" && m->by_name);
  CHECK(m->has(Capability::PromptEnhance) && m->has(Capability::Caption));
  CHECK(m->fetch_variant ==
        "GGUF UD-Q4_K_M + mmproj BF16 + DSpark (unsloth)");
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget(vp, "mtp", false) == true);
  CHECK(jget<std::string>(vp, "compute_dtype", "") == "f16");
  CHECK(!fits_as_assistant(*m, box(24)));
  CHECK(fits_as_assistant(*m, box(32)) || fits_as_assistant(*m, box(64)));
  auto root = test::temp_dir("models-inkling");
  const auto dir = root / m->hf_path;
  std::filesystem::create_directories(dir);
  ModelStore store({root});
  std::ofstream(dir / "Inkling-2-Mini-UD-Q4_K_M.gguf") << "GGUF";
  std::ofstream(dir / "dspark-Inkling-2-Mini-Q8_0.gguf") << "GGUF";
  store.rescan();
  CHECK(store.info(*m).state != InstallState::Installed);
  std::ofstream(dir / "mmproj-BF16.gguf") << "GGUF";
  store.rescan();
  CHECK(store.info(*m).state == InstallState::Installed);
  CHECK(store.info(*m).path() == dir / "Inkling-2-Mini-UD-Q4_K_M.gguf");
  CHECK(!pick_assistant(*c, store, box(64)) ||
        pick_assistant(*c, store, box(64))->id != m->id);
  bool listed = false;
  for (const auto& f : c->families()) {
    for (const auto& x : f.members) {
      listed = listed || (f.id == "helpers" && x.model == m->id);
    }
  }
  CHECK(listed);
}

// Muse Glimmer 1.5 30B: AtomicChat's uncensored GGUF Q4_K_M, a helper by
// name only, fetched with the BF16 projector and the Q8_0 DFlash 2
// drafter beside it (vpipe 229a5a3c's variant of three), installed when
// all three are; it sees and watches clips -- each frame alone, a token a
// 28-pixel cell, 256 at most -- drafts, always reasons, from 32 GB.
TEST(models, muse_glimmer_is_a_helper_by_name_that_watches_clips)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* m = c->find("muse-glimmer-1.5-30b-uncensored-q4km");
  REQUIRE(m);
  CHECK(m->role == "assistant" && m->by_name);
  CHECK(m->has(Capability::PromptEnhance) && m->has(Capability::Caption) &&
        m->has(Capability::VideoSummary));
  CHECK(m->fetch_variant.rfind("GGUF Q4_K_M uncensored + mmproj", 0) == 0);
  const Json vp = jget(m->engine, "vpipe", Json::object());
  CHECK(jget(vp, "mtp", false) == true);
  CHECK(jget(jget(vp, "thinking", Json()), "always", false));
  CHECK(reasoning_room(*m, "off") == 4096);
  const Json vf = jget(vp, "video_frames", Json());
  CHECK(jget(vf, "cell", 0) == 28 && !jget(vf, "pairs", true) &&
        jget(vf, "most", 0) == 256);
  CHECK(!fits_as_assistant(*m, box(24)));
  CHECK(fits_as_assistant(*m, box(32)) || fits_as_assistant(*m, box(64)));
  auto root = test::temp_dir("models-muse");
  const auto dir = root / m->hf_path;
  std::filesystem::create_directories(dir);
  ModelStore store({root});
  std::ofstream(dir / "Muse-Glimmer-1.5-30B-Uncensored-Q4_K_M.gguf")
      << "GGUF";
  store.rescan();
  CHECK(store.info(*m).state != InstallState::Installed);
  std::ofstream(dir / "mmproj-Muse-Glimmer-1.5-30B-Uncensored-BF16.gguf")
      << "GGUF";
  store.rescan();
  CHECK(store.info(*m).state == InstallState::Installed);
  CHECK(store.info(*m).path() ==
        dir / "Muse-Glimmer-1.5-30B-Uncensored-Q4_K_M.gguf");
  // Its drafter is an entry of its own: not needed to run.
  const ModelEntry* d = c->find("muse-glimmer-1.5-30b-uncensored-dflash2");
  REQUIRE(d);
  CHECK(store.info(*d).state != InstallState::Installed);
  std::ofstream(dir / "dflash-Muse-Glimmer-1.5-30B-Q8_0.gguf") << "GGUF";
  store.rescan();
  CHECK(store.info(*d).state == InstallState::Installed);
  CHECK(store.info(*m).state == InstallState::Installed);
  CHECK(!pick_assistant(*c, store, box(64)) ||
        pick_assistant(*c, store, box(64))->id != m->id);
  bool listed = false;
  for (const auto& f : c->families()) {
    for (const auto& x : f.members) {
      listed = listed || (f.id == "helpers" && x.model == m->id);
    }
  }
  CHECK(listed);
}

// The llama.cpp GGUFs vpipe a12871d4 reads, offered as the agent's models
// by name: DeepSeek V4.1 Flash's IQ2_XXS (AtomicChat) -- its n-gram table a
// record of its own (ISTA-DASLab's), needed beside it and downloaded with
// it -- and Flash-Next's Q4_K_M and Q5_K_M (orcarouter, gated), each a
// split GGUF of a repo of several: installed when its every shard is, its
// first shard the model's path.
TEST(models, the_agents_ggufs_are_helpers_by_name)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  auto root = test::temp_dir("models-agent-ggufs");
  ModelStore store({root});
  auto put = [&](const ModelEntry& e, std::size_t upto) {
    const auto dir = root / e.hf_path;
    std::filesystem::create_directories(dir);
    std::vector<std::string> all{e.file};
    all.insert(all.end(), e.beside.begin(), e.beside.end());
    for (std::size_t i = 0; i < std::min(upto, all.size()); ++i) {
      std::ofstream(dir / all[i]) << "GGUF";
    }
  };
  const ModelEntry* table = c->find("deepseek-v4.1-flash-gguf-ngram");
  REQUIRE(table);
  CHECK(table->role != "assistant");
  for (const char* id : {"deepseek-v4.1-flash-iq2xxs",
                         "qwen3.8-flash-next-q4km",
                         "qwen3.8-flash-next-q5km"}) {
    const ModelEntry* m = c->find(id);
    REQUIRE(m);
    CHECK(m->role == "assistant" && m->by_name);
    CHECK(m->has(Capability::PromptEnhance));
    CHECK(!m->has(Capability::Caption));        // text only here
    CHECK(!m->fetch_variant.empty());
    CHECK(m->file.ends_with("-00001-of-00004.gguf") ||
          m->file.ends_with("-00001-of-00003.gguf"));
    CHECK(!m->beside.empty());
    // DeepSeek's asks for the DSpark head vpipe finds beside it (the
    // release's, engine.vpipe.mtp_head); Flash-Next's drafts by DFlash 2.
    const Json vp = jget(m->engine, "vpipe", Json::object());
    if (m->id == "deepseek-v4.1-flash-iq2xxs") {
      CHECK(jget(vp, "mtp", false));
      CHECK(jget<std::string>(vp, "mtp_head", "") ==
            "deepseek-v4.1-flash-dspark");
    } else {
      CHECK(jget(vp, "mtp", true) == false);
    }
    // A shard short: a download not finished.
    put(*m, m->beside.size());
    store.rescan();
    CHECK(store.info(*m).state == InstallState::Partial);
    put(*m, 99);
    store.rescan();
    const auto info = store.info(*m);
    CHECK(info.state == InstallState::Installed);
    CHECK(info.path().filename() == m->file);
    // Never Auto's, every helper installed.
    const ModelEntry* a = pick_assistant(*c, store, box(256));
    CHECK(!a || a->id != m->id);
  }
  const ModelEntry* ds = c->find("deepseek-v4.1-flash-iq2xxs");
  CHECK(ds->requires_models == std::vector<std::string>{table->id});
  // ...and its eyes, the release's vision tower (catalog `eyes`).
  // ...and its draft head, the release's DSpark (catalog mtp_head).
  CHECK((ds->comes_with ==
         std::vector<std::string>{table->id, "deepseek-v4.1-flash-vision",
                                  "deepseek-v4.1-flash-dspark"}));
  CHECK(ds->eyes == "deepseek-v4.1-flash-vision");
  const auto installed = [&](const ModelEntry& x) {
    return store.info(x).state == InstallState::Installed;
  };
  CHECK(!needs_met(*c, *ds, installed));
  put(*table, 1);
  store.rescan();
  CHECK(needs_met(*c, *ds, installed));
  for (const char* id : {"qwen3.8-flash-next-q4km",
                         "qwen3.8-flash-next-q5km"}) {
    CHECK(c->find(id)->gated);
  }
  // Two quantizations of one repo side by side, each its own.
  CHECK(store.info(*c->find("qwen3.8-flash-next-q4km")).path() !=
        store.info(*c->find("qwen3.8-flash-next-q5km")).path());
}

// A LOCKED Neural Engine split (Settings › General › Reproducibility): the
// share that balances the two engines' rates on a feed-forward. An M4 Pro
// lands where vpipe's own figure does (12.6 TOPS against ~7 TFLOP/s:
// 0.64); a bigger GPU takes more rows, the int8 GEMMs (matrix units only)
// more still, the ANE's int8 fewer; always inside 0.05-0.95.
TEST(models, a_locked_ane_share_balances_the_engines_rates)
{
  auto mac = [](std::string chip, std::uint32_t gpu, bool matrix) {
    HardwareInfo hw;
    hw.chip = std::move(chip);
    hw.gpu_cores = gpu;
    hw.gpu_matrix_cores = matrix;
    return hw;
  };
  CHECK(ane_share_of(mac("Apple M4 Pro", 20, false), false, false) == 0.64);
  const double base = ane_share_of(mac("Apple M4", 10, false), false, false);
  const double max = ane_share_of(mac("Apple M4 Max", 40, false), false,
                                  false);
  CHECK(base > 0.64 && max < 0.64);
  // The int8 GEMMs run on matrix units alone: before M5 they change nothing.
  CHECK(ane_share_of(mac("Apple M4 Pro", 20, false), true, false) == 0.64);
  const double m5 = ane_share_of(mac("Apple M5 Pro", 20, true), false, false);
  const double m5i8 = ane_share_of(mac("Apple M5 Pro", 20, true), true,
                                   false);
  CHECK(m5i8 < m5);
  CHECK(ane_share_of(mac("Apple M5 Pro", 20, true), false, true) > m5);
  // An unnamed chip goes by its GPU; every share in bounds.
  for (const auto& hw : {mac("", 8, false), mac("Apple M1", 7, false),
                         mac("Apple M5 Ultra", 80, true),
                         mac("Apple M9", 1, true)}) {
    for (bool i8 : {false, true}) {
      const double s = ane_share_of(hw, i8, i8);
      CHECK(s >= 0.05 && s <= 0.95);
    }
  }
}


// A model's files read for speed (DESIGN §8b): past the memory cache, so
// a file read uncached stays out of memory and is read again the next
// time, while one already in memory is skipped -- not read, not timed,
// counted as cached; a budget cuts the reading short, sampled.
TEST(models, a_models_read_speed_is_measured_past_the_cache)
{
  const auto dir = test::temp_dir("read-speed");
  const std::size_t mb = 1 << 20, size = 64 * mb;
  // Written uncached, page-aligned: none of it left in memory.
  auto uncached = [&](const std::filesystem::path& p) {
    void* buf = nullptr;
    CHECK(::posix_memalign(&buf, 16384, 8 * mb) == 0);
    std::memset(buf, 0x5a, 8 * mb);
    const int fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    (void)::fcntl(fd, F_NOCACHE, 1);
    for (std::size_t o = 0; o < size; o += 8 * mb) {
      CHECK(::pwrite(fd, buf, 8 * mb, static_cast<off_t>(o)) ==
            static_cast<ssize_t>(8 * mb));
    }
    ::fsync(fd);
    ::close(fd);
    std::free(buf);
  };
  const auto big = dir / "model-00001-of-00001.safetensors";
  uncached(big);
  std::ofstream(dir / "config.json") << R"({"_class_name": "X"})";
  const std::vector<std::filesystem::path> files{big, dir / "config.json"};
  const std::uint64_t total =
      size + std::filesystem::file_size(dir / "config.json");

  ReadSpeedOptions opt;
  opt.run = 8 * mb;
  ReadSpeed r = measure_read_speed(files, opt);
  CHECK(r.error.empty());
  CHECK(r.files == 2 && r.places.size() == 1);
  CHECK(r.total == total);
  CHECK(r.places[0].path == dir);
  CHECK(r.read >= size && r.read + r.cached == total);
  CHECK(r.whole && r.gb_per_s() > 0.0 && r.seconds > 0.0);
  // Read uncached, it is read again: still not in memory.
  r = measure_read_speed(files, opt);
  CHECK(r.read >= size && r.cached < 16384);

  // Read through the cache, it is in memory: skipped, nothing timed.
  {
    std::ifstream in(big, std::ios::binary);
    std::vector<char> b(mb);
    while (in.read(b.data(), static_cast<std::streamsize>(b.size()))) {
    }
  }
  r = measure_read_speed(files, opt);
  CHECK(r.cached >= size && r.read < 16384);

  // A budget cuts it short: a sample of whole runs.
  const auto other = dir / "other.safetensors";
  uncached(other);
  opt.max_bytes = 16 * mb;
  opt.run = 4 * mb;
  r = measure_read_speed({other}, opt);
  CHECK(!r.whole);
  CHECK(r.read == 16 * mb);
  // A file that is not there is said, the rest read.
  r = measure_read_speed({dir / "gone.safetensors", other}, opt);
  CHECK(!r.error.empty() && r.files == 1 && r.read > 0);

  // What a load reads: the folder's files, not what hides, and its parts
  // linked apart -- once each.
  std::filesystem::create_directories(dir / ".git/lfs");
  std::ofstream(dir / ".git/lfs/blob") << "x";
  std::ofstream(dir / ".DS_Store") << "x";
  const auto part = test::temp_dir("read-speed-part") / "vae.ckpt";
  std::ofstream(part) << "x";
  InstallInfo info;
  info.dir = dir;
  info.parts["vae"] = {part, true};
  info.parts["text"] = {other, true};
  info.parts["dit"] = {dir / "gone.ckpt", false};
  const auto load = files_to_load(info);
  CHECK(std::ranges::count(load, big) == 1);
  CHECK(std::ranges::count(load, dir / "config.json") == 1);
  CHECK(std::ranges::count(load, other) == 1);
  CHECK(std::ranges::count(load, part) == 1);
  CHECK(std::ranges::none_of(load, [](const std::filesystem::path& p) {
    return p.string().find("/.") != std::string::npos ||
           p.filename() == "gone.ckpt";
  }));
  info.file = "model-00001-of-00001.safetensors";
  info.parts.clear();
  CHECK(files_to_load(info) == std::vector<std::filesystem::path>{big});
}

// A checkpoint the engine reads with a reader of its own is read through
// it -- its tensors, in the file's order -- and the measure follows it:
// warm tensors skipped, the budget a sample of whole tensors spread
// through them, the rest of the folder not read.
TEST(models, a_models_read_speed_follows_the_engines_reader)
{
  const auto dir = test::temp_dir("read-speed-engine");
  const std::size_t mb = 1 << 20, size = 64 * mb;
  const auto ckpt = dir / "model.safetensors";
  {
    void* buf = nullptr;
    CHECK(::posix_memalign(&buf, 16384, size) == 0);
    std::memset(buf, 0x3c, size);
    const int fd = ::open(ckpt.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    (void)::fcntl(fd, F_NOCACHE, 1);
    CHECK(::pwrite(fd, buf, size, 0) == static_cast<ssize_t>(size));
    ::fsync(fd);
    ::close(fd);
    std::free(buf);
  }
  std::ofstream(dir / "config.json") << R"({"_class_name": "X"})";
  // Eight tensors of 4 MB from 1 MB in, as the engine would list them;
  // its reads with F_NOCACHE, the order kept.
  struct Reader final : CheckpointReader {
    std::vector<Tensor> ts;
    int fd = -1;
    std::vector<std::size_t>* order = nullptr;
    bool fail = false;
    const std::vector<Tensor>& tensors() const override { return ts; }
    bool read(std::size_t i, void* dst, std::size_t cap) override
    {
      order->push_back(i);
      return !fail && cap >= ts[i].bytes &&
             ::pread(fd, dst, ts[i].bytes,
                     static_cast<off_t>(ts[i].offset)) ==
                 static_cast<ssize_t>(ts[i].bytes);
    }
    ~Reader() override { ::close(fd); }
  };
  std::vector<std::size_t> order;
  bool fail = false;
  ReadSpeedOptions opt;
  opt.reader = [&](const std::filesystem::path& f)
      -> std::unique_ptr<CheckpointReader> {
    if (f.extension() != ".safetensors") {
      return nullptr;
    }
    auto r = std::make_unique<Reader>();
    for (std::uint64_t k = 0; k < 8; ++k) {
      r->ts.push_back({mb + k * 4 * mb, 4 * mb});
    }
    r->fd = ::open(f.c_str(), O_RDONLY);
    (void)::fcntl(r->fd, F_NOCACHE, 1);
    r->order = &order;
    r->fail = fail;
    return r;
  };
  const std::vector<std::filesystem::path> files{ckpt, dir / "config.json"};
  ReadSpeed r = measure_read_speed(files, opt);
  CHECK(r.error.empty());
  CHECK(r.read == 32 * mb && r.engine == r.read);
  CHECK(r.places.size() == 1 && r.places[0].engine == 32 * mb);
  CHECK(r.whole && r.gb_per_s() > 0.0);
  CHECK((order == std::vector<std::size_t>{0, 1, 2, 3, 4, 5, 6, 7}));

  // A budget: whole tensors, spread through them.
  order.clear();
  opt.max_bytes = 16 * mb;
  r = measure_read_speed(files, opt);
  CHECK(r.read == 16 * mb && !r.whole);
  CHECK(order.size() == 4 && order.front() < 2 && order.back() > 5);
  opt.max_bytes = 16'000'000'000ull;

  // A tensor in memory is left out, whole; the rest read (a read-ahead
  // may have warmed the next one too).
  {
    const int fd = ::open(ckpt.c_str(), O_RDONLY);
    std::vector<char> b(4 * mb);
    CHECK(::pread(fd, b.data(), b.size(), static_cast<off_t>(9 * mb)) ==
          static_cast<ssize_t>(b.size()));
    ::close(fd);
  }
  order.clear();
  r = measure_read_speed(files, opt);
  CHECK(r.read >= 24 * mb && r.read <= 28 * mb && r.cached >= 4 * mb);
  CHECK(std::ranges::find(order, std::size_t{2}) == order.end());

  // A read the engine could not make is said.
  fail = true;
  r = measure_read_speed(files, opt);
  CHECK(!r.error.empty() && r.read == 0);

  // No reader for the drive's files: read raw, as before (this one in
  // memory, as written).
  r = measure_read_speed({dir / "config.json"}, opt);
  CHECK(r.engine == 0 && r.total > 0 && r.read + r.cached == r.total);
}

// RELAYVSR's arithmetic (vpipe 81891d62, DESIGN §4f): the int8 GEMMs and
// their tier, SageAttention and its int8 P*V on an M5's matrix cores,
// the Neural Engine's feed-forward; as Settings › Upscaling runs it --
// int8 on an M5, at Accurate, and below 32 GB at Per Token (its
// `small_memory` table: 4.3 GB of weights held, not 8.4) -- the person's
// own tier kept either way.
TEST(models, relayvsr_takes_its_arithmetic_and_holds_less_on_small_macs)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry& m = *c->find("relayvsr");
  TuningContext big;
  big.matrix_cores = true;
  big.ram_gb = 64;
  TuningContext small = big;
  small.ram_gb = 16;
  TuningContext m4;
  m4.ram_gb = 16;
  std::set<std::string> keys;
  const Json offered = tuning_options(m, big, "balanced", false);
  for (const auto& o : offered["options"]) {
    keys.insert(jget<std::string>(o, "key", ""));
  }
  for (const char* k : {"i8_gemm", "i8_gemm_tier", "sage_attn", "sage_pv8",
                        "ane_ffn"}) {
    CHECK(keys.contains(k));
  }
  const Json b = resolve_tuning(m, big, "balanced", false);
  CHECK(jget(b, "i8_gemm", false));
  CHECK(jget<std::string>(b, "i8_gemm_tier", "") == "accurate");
  CHECK(!jget(b, "sage_attn", true));
  const Json s = resolve_tuning(m, small, "balanced", false);
  CHECK(jget(s, "i8_gemm", false));
  CHECK(jget<std::string>(s, "i8_gemm_tier", "") == "token");
  const Json own = resolve_tuning(m, small, "balanced", false,
                                  {{"i8_gemm_tier", "accurate"}});
  CHECK(jget<std::string>(own, "i8_gemm_tier", "") == "accurate");
  // Before M5: no int8, whatever the table says.
  CHECK(!jget(resolve_tuning(m, m4, "balanced", false), "i8_gemm", true));
}

// MiniMax H3 in FOUR parts (DESIGN §8): its text encoder, the FL2VA and
// Ref2VA partitions (each its DiT, model index, tokenizer, processor) and
// its VAE (video and audio, in FL2VA's folder) -- downloaded apart, the
// shared ones once. A partition downloaded WHOLE before is all of them it
// carries (`inside`), nothing moved; a link laid in a partition for a
// part (Controller::fit_parts_) is never that part, nor the partition.
TEST(models, minimax_h3_is_four_parts)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* te = c->find("minimax-h3-text-encoder");
  const auto* fl = c->find("minimax-h3-fl2va");
  const auto* rf = c->find("minimax-h3-ref2va");
  const auto* va = c->find("minimax-h3-vae");
  REQUIRE(te && fl && rf && va);
  // Listed first in its family, in that order.
  for (const auto& f : c->families()) {
    if (f.id != "minimax-h3") { continue; }
    REQUIRE(f.members.size() > 4);
    CHECK(f.members[0].model == te->id && f.members[1].model == fl->id &&
          f.members[2].model == rf->id && f.members[3].model == va->id);
  }
  CHECK(fl->fetch_variant == "MiniMaxAI/MiniMax-H3-FL2VA-DiT");
  CHECK(rf->fetch_variant == "MiniMaxAI/MiniMax-H3-Ref2VA-DiT");
  CHECK(va->fetch_variant == "MiniMaxAI/MiniMax-H3-VAE");
  for (const auto* p : {fl, rf}) {
    CHECK((p->requires_models ==
           std::vector<std::string>{te->id, va->id}));
    CHECK(p->comes_with == p->requires_models);
    REQUIRE(p->shares.size() == 3);
    CHECK(p->shares[0].path == "text_encoder" &&
          p->shares[0].model == te->id && p->shares[0].at.empty());
    CHECK(p->shares[1].path == "video_vae" && p->shares[1].at == "video_vae");
    CHECK(p->shares[2].path == "audio_vae" && p->shares[2].at == "audio_vae");
    CHECK(std::ranges::find(p->only, "transformer") != p->only.end());
    CHECK(p->disk_gb < 70);
  }
  CHECK(va->subdir == "FL2VA" &&
        (va->only == std::vector<std::string>{"video_vae", "audio_vae"}));
  CHECK(te->inside.size() == 2 && va->inside.size() == 2);
  // The places each one's download, move or delete is about: apart.
  const auto pl = places_in(*fl, "/m");
  const auto pv = places_in(*va, "/m");
  CHECK(std::ranges::find(pl, std::filesystem::path(
                                  "/m/MiniMaxAI/MiniMax-H3/FL2VA/"
                                  "transformer")) != pl.end());
  CHECK((pv == std::vector<std::filesystem::path>{
             "/m/MiniMaxAI/MiniMax-H3/FL2VA/video_vae",
             "/m/MiniMaxAI/MiniMax-H3/FL2VA/audio_vae"}));

  const auto write = [](const std::filesystem::path& f) {
    std::filesystem::create_directories(f.parent_path());
    std::ofstream(f) << "xxxx";
  };
  // A partition as a whole download lays it out.
  const auto whole = [&](const std::filesystem::path& d) {
    write(d / "model_index.json");
    write(d / "transformer" / "model-00001-of-00013.safetensors");
    write(d / "tokenizer" / "tokenizer.json");
    write(d / "text_encoder" / "model-00001-of-00014.safetensors");
    write(d / "video_vae" / "source" / "model.safetensors");
    write(d / "audio_vae" / "model.safetensors");
  };
  {
    // FL2VA whole: all but Ref2VA, each where it is in it.
    auto root = test::temp_dir("models-h3-old-fl2va");
    const auto repo = root / "MiniMaxAI" / "MiniMax-H3";
    whole(repo / "FL2VA");
    ModelStore store({root});
    store.set_catalog(&*c);
    CHECK(store.info(*fl).state == InstallState::Installed);
    CHECK(store.info(*fl).bytes == 12);   // its own files alone
    CHECK(store.info(*te).state == InstallState::Installed);
    CHECK(store.info(*te).dir == repo / "FL2VA" / "text_encoder");
    CHECK(store.info(*va).state == InstallState::Installed);
    CHECK(store.info(*va).dir == repo / "FL2VA");
    CHECK(store.info(*va).bytes == 8);
    CHECK(store.info(*rf).state == InstallState::Missing);
  }
  {
    // Ref2VA whole: its encoder and VAE found in it -- never in FL2VA's
    // folder, which is not there.
    auto root = test::temp_dir("models-h3-old-ref2va");
    const auto repo = root / "MiniMaxAI" / "MiniMax-H3";
    whole(repo / "Ref2VA");
    ModelStore store({root});
    store.set_catalog(&*c);
    CHECK(store.info(*rf).state == InstallState::Installed);
    CHECK(store.info(*fl).state == InstallState::Missing);
    CHECK(store.info(*te).dir == repo / "Ref2VA" / "text_encoder");
    CHECK(store.info(*va).dir == repo / "Ref2VA");
    // Without the catalog to say where else to look: not found.
    ModelStore bare({root});
    CHECK(bare.info(*te).state == InstallState::Missing);
  }
  {
    // In parts: the encoder at the repo's root, the VAE in FL2VA's
    // folder, Ref2VA its own files -- and the links a partition is laid
    // with never read as its part, nor as it.
    auto root = test::temp_dir("models-h3-parts");
    const auto repo = root / "MiniMaxAI" / "MiniMax-H3";
    write(repo / "text_encoder" / "model-00001-of-00014.safetensors");
    write(repo / "FL2VA" / "video_vae" / "source" / "model.safetensors");
    write(repo / "FL2VA" / "audio_vae" / "model.safetensors");
    write(repo / "Ref2VA" / "model_index.json");
    write(repo / "Ref2VA" / "transformer" /
          "model-00001-of-00013.safetensors");
    std::filesystem::create_directory_symlink("../text_encoder",
                                              repo / "Ref2VA" /
                                                  "text_encoder");
    std::filesystem::create_directory_symlink("../FL2VA/video_vae",
                                              repo / "Ref2VA" / "video_vae");
    ModelStore store({root});
    store.set_catalog(&*c);
    CHECK(store.info(*te).dir == repo / "text_encoder");
    CHECK(store.info(*va).state == InstallState::Installed);
    CHECK(store.info(*va).dir == repo / "FL2VA");
    CHECK(store.info(*rf).state == InstallState::Installed);
    CHECK(store.info(*rf).bytes == 8);
    // The VAE's folder is FL2VA's, but FL2VA is not there.
    CHECK(store.info(*fl).state == InstallState::Missing);
    // The VAE alone (no FL2VA folder of its own files): still only it.
    std::filesystem::remove_all(repo / "text_encoder");
    store.rescan();
    CHECK(store.info(*te).state == InstallState::Missing);
  }
}

// A helper's REASONING room by how hard it thinks: off none, low 4,096,
// on and medium 8,192, high (and its makers' xhigh) 16,384 -- never
// below what a model that always reasons writes (Inkling 2's 4,096, its
// "off" too).
TEST(models, a_helpers_reasoning_room_follows_its_effort)
{
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const auto* bonsai = c->find("ternary-bonsai-2-27b");
  const auto* inkling = c->find("inkling-2-mini-q4km");
  REQUIRE(bonsai && inkling);
  CHECK(reasoning_room(*bonsai, "off") == 0);
  CHECK(reasoning_room(*bonsai, "low") == 4096);
  CHECK(reasoning_room(*bonsai, "on") == 8192);
  CHECK(reasoning_room(*bonsai, "medium") == 8192);
  CHECK(reasoning_room(*bonsai, "high") == 16384);
  CHECK(reasoning_room(*bonsai, "xhigh") == 16384);
  CHECK(reasoning_room(*inkling, "off") == 4096);
  CHECK(reasoning_room(*inkling, "low") == 4096);
  CHECK(reasoning_room(*inkling, "high") == 16384);
  // A model's own room by level.
  ModelEntry own = *bonsai;
  own.engine["vpipe"]["thinking"]["room"] = {{"high", 24576}};
  CHECK(reasoning_room(own, "high") == 24576);
  CHECK(reasoning_room(own, "low") == 4096);
}

namespace {

void
comfy_file(const std::filesystem::path& f, const Json& meta)
{
  Json h = {{"t", {{"dtype", "BF16"}, {"shape", {1}},
                   {"data_offsets", {0, 2}}}}};
  if (!meta.empty()) {
    h["__metadata__"] = meta;
  }
  std::string text = h.dump();
  text.append((8 - text.size() % 8) % 8, ' ');
  std::filesystem::create_directories(f.parent_path());
  std::ofstream out(f, std::ios::binary);
  const std::uint64_t len = text.size();
  for (int i = 0; i < 8; ++i) {
    out.put(static_cast<char>((len >> (8 * i)) & 0xff));
  }
  out << text << std::string(2, '\0');
}

}

// A COMFYUI LAYOUT as MiniMax H3's partitions' parts (catalog
// `check.comfy`): each partition its own DiT by its file's name (the
// plain packing before int8's; pi-H3's pruned DiT another model's), the
// text encoder and VAEs by their headers. A file of the other partition
// chosen is not this one's; a folder of only the other's DiT says so; a
// Comfy-Org repack root whole for the engine as it is -- its tokenizer
// there, no other partition's DiT -- is the folder, as before; and a
// download kept inside ComfyUI's models folder is that download.
TEST(models, a_comfyui_layout_is_an_h3_partitions_parts)
{
  namespace fs = std::filesystem;
  auto c = Catalog::builtin();
  REQUIRE_OK(c);
  const ModelEntry* fl2va = c->find("minimax-h3-fl2va");
  REQUIRE(fl2va != nullptr);
  const auto root = test::temp_dir("comfy-h3");
  const Json dit = {
      {"config", R"({"transformer": {"image_model": "minimax_h3"}})"}};
  const fs::path m = root / "ComfyUI" / "models";
  for (const char* f : {"minimax_h3_fl2va_int8_convrot",
                        "minimax_h3_fl2va_bf16", "minimax_h3_ref2va_bf16",
                        "minimax_h3_fl2va_pruned_bf16"}) {
    comfy_file(m / "diffusion_models" / (std::string(f) + ".safetensors"),
               dit);
  }
  comfy_file(m / "text_encoders" / "qwen3vl_32b_minimax_h3_bf16.safetensors",
             {{"minimax_h3_te", "{}"}});
  comfy_file(m / "vae" / "minimax_h3_video_vae_fp16.safetensors",
             {{"minimax_h3_video_vae", "{}"}});
  comfy_file(m / "vae" / "minimax_h3_audio_vae_fp32.safetensors",
             {{"minimax_h3_audio_vae", "{}"}});

  auto k = check_model(*fl2va, root / "ComfyUI", &*c);
  CHECK(k.usable);
  CHECK(k.parts_from == "comfyui");
  REQUIRE(k.parts.size() == 4);
  CHECK(k.parts["dit"].filename() == "minimax_h3_fl2va_bf16.safetensors");
  CHECK(k.parts["text_encoder"].filename() ==
        "qwen3vl_32b_minimax_h3_bf16.safetensors");
  // The int8 one chosen: that one.
  k = check_model(*fl2va, m / "diffusion_models" /
                              "minimax_h3_fl2va_int8_convrot.safetensors",
                  &*c);
  CHECK(k.parts["dit"].filename() ==
        "minimax_h3_fl2va_int8_convrot.safetensors");
  // The other partition's file chosen: not FL2VA's.
  k = check_model(*fl2va, m / "diffusion_models" /
                              "minimax_h3_ref2va_bf16.safetensors",
                  &*c);
  CHECK(k.parts.empty());
  CHECK(!k.usable);

  // Only Ref2VA's DiT: said.
  const fs::path only = root / "only-ref2va";
  comfy_file(only / "diffusion_models" / "minimax_h3_ref2va_bf16.safetensors",
             dit);
  k = check_model(*fl2va, only, &*c);
  CHECK(!k.usable);
  CHECK(k.to_json().dump().find("core.check_comfy_no_dit") !=
        std::string::npos);

  // A repack root as vpipe's fetch of Comfy-Org's repo lays it for one
  // partition, its tokenizer beside: the folder, as before.
  const fs::path repack = root / "Comfy-Org" / "MiniMax-H3";
  fs::create_directories(repack);
  for (const auto& e : fs::directory_iterator(m)) {
    fs::copy(e.path(), repack / e.path().filename(),
             fs::copy_options::recursive);
  }
  fs::remove(repack / "diffusion_models" /
             "minimax_h3_ref2va_bf16.safetensors");
  fs::remove(repack / "diffusion_models" /
             "minimax_h3_fl2va_pruned_bf16.safetensors");
  fs::create_directories(repack / "tokenizer");
  std::ofstream(repack / "tokenizer" / "tokenizer.json") << "{}";
  k = check_model(*fl2va, repack, &*c);
  CHECK(k.parts.empty());
  CHECK(k.usable);

  // A released FL2VA kept inside ComfyUI's models folder: that folder.
  const fs::path kept = m / "diffusers" / "MiniMax-H3" / "FL2VA";
  fs::create_directories(kept / "transformer");
  std::ofstream(kept / "model_index.json")
      << R"({"_class_name": "MiniMaxH3Pipeline"})";
  std::ofstream(kept / "transformer" / "config.json")
      << R"({"_class_name": "MiniMaxH3DiTModel"})";
  comfy_file(kept / "transformer" / "model.safetensors", Json::object());
  k = check_model(*fl2va, kept, &*c);
  CHECK(k.parts.empty());
  CHECK(k.path == kept);
}
