// The valtz-vpipe plugin, end to end in a real vpipe session: graphs of
// valtz-source -> valtz-sink driven through Valtz's own SourceWriter and
// SinkReader. No models; these run on any machine with the engine.
//
// This file (with the engine) is the exception to "only
// core/src/engine/vpipe includes vpipe": it tests exactly that seam.

#include "testing.h"

#include "engine/vpipe/checkpoint-reader.h"
#include "engine/vpipe/flex-json.h"
#include "engine/vpipe/flops-hold.h"
#include "engine/vpipe/host-exchange.h"
#include "engine/vpipe/job-progress.h"
#include "valtz/base/version.h"
#include "valtz/engine/engine.h"
#include "valtz/media/exif.h"
#include "valtz/media/model-input.h"
#include "valtz/media/stamp.h"
#include "valtz/media/pdf.h"
#include "valtz/media/probe.h"
#include "valtz/models/catalog.h"
#include "valtz/models/read-speed.h"
#include "valtz-vpipe/exchange.h"
#include "frame-fit.h"
#include "scene-cut.h"

#include "common/perf-flops.h"
#include "vpipe/vpipe.h"
#include "stages/model-catalog.h"
#include "generative-models/tensor-parallel.h"
#include "generative-models/far-memory.h"
#include "valtz-vpipe/far-wire.h"
#include "valtz/fleet/far-lend.h"
#include "plugin/plugin-abi.h"

#include <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>

using namespace valtz;
using namespace valtz::engine;
namespace ex = valtz::exchange;
namespace fs = std::filesystem;

namespace {

// One session with the plugin loaded, destroyed on scope exit (or
// earlier, to show that a beat outlives it).
struct TestSession {
  vpipe::SessionIntf* s = nullptr;

  explicit TestSession(const fs::path& dir)
  {
    Json cfg = {
      {"db", {{"path", (dir / "vpipe-db").string()}}},
      {"log", {{"level", "warn"}}},
      {"plugins", Json::array({vp::find_plugin().string()})},
    };
    s = const_cast<vpipe::SessionIntf*>(
        vpipe::SessionManager::get().create_session(cfg.dump()));
  }
  ~TestSession() { destroy(); }

  void
  destroy()
  {
    if (s) {
      vpipe::SessionManager::get().destroy_session(s);
      s = nullptr;
    }
  }
};

// The pipeline stopped and unloaded if the test leaves early -- a
// REQUIRE that fails returns -- before the readers declared ahead of it
// are destroyed: a stop cancels a reader's `next`, so its join ends (the
// engine does the same, vpipe-engine.cc). A failed check then fails the
// test instead of hanging it: under load, a 10 s wait_pipelines once
// timed out and the reader waited for ever. `release()` when the test
// unloads it itself.
struct Unloader {
  TestSession&          ts;
  vpipe::PipelineHandle h;
  bool                  released = false;

  void release() { released = true; }
  ~Unloader()
  {
    if (!released && ts.s) {
      ts.s->stop_pipeline(h);
      ts.s->unload_pipeline(h);
    }
  }
};

Json
graph(const std::string& id, const Json& sink_cfg)
{
  return {
    {"id", id},
    {"stages", Json::array({
      {{"id", "src"}, {"type", ex::kSourceType},
       {"iports", Json::array()}, {"config", Json::object()}},
      {{"id", "sink"}, {"type", ex::kSinkType},
       {"iports", Json::array({{{"src", "src"}, {"oport", 0}}})},
       {"config", sink_cfg}},
    })},
    {"subpipelines", Json::array()},
  };
}

// Collects what a SinkReader delivers.
struct Collected {
  std::mutex              mu;
  std::vector<vp::SinkBeat> beats;

  vp::SinkReader::Fn
  fn()
  {
    return [this](vp::SinkBeat&& b) {
      std::lock_guard lk(mu);
      beats.push_back(std::move(b));
    };
  }
};

Json
stats(vpipe::PipelineHandle& h)
{
  vpipe::CommandHandle c = h.stage("sink").command(ex::kCmdStats);
  if (c.wait(5000) != vpipe::CommandState::Replied) {
    return Json::object();
  }
  return Json::parse(c.result_json(), nullptr, false);
}

bool
plugin_present()
{
  return !vp::find_plugin().empty();
}

}

// The transport a DiT split across two Macs exchanges its partial sums
// through (DESIGN §11c), over the loopback: two ranks, one link and two
// -- each exchange striped across them, the peer's partial arriving
// whole -- the key checked both ways, and ranks out of step caught.
// FAR MEMORY (DESIGN §11e): a lender's memory, reached through the
// plugin's valtz-far -- written and read back, striped over connections;
// a wrong key refused; a second Mac turned away while the first holds the
// session, let in once it lets go; nothing taken before a session.
TEST(vpipe_plugin, far_memory_is_lent_and_read_back)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-far"));
  REQUIRE(ts.s);
  namespace g = vpipe::genai;
  if (!g::far_memory_available()) { SKIP("vpipe without far-memory/1"); }
  REQUIRE(g::find_far_memory_transport("valtz-far") != nullptr);
  const std::string hex(64, 'a');
  fleet::FarLender::Options o;
  int sized = 0;
  o.size = [&] {
    ++sized;
    return std::uint64_t(64) << 20;
  };
  o.key = [&] { return far_wire::from_hex(hex.data(), hex.size()); };
  auto lender = fleet::FarLender::start(std::move(o));
  REQUIRE(lender.ok());
  CHECK(sized == 0 && (*lender)->traffic().lent == 0);
  auto open = [&](const std::string& key) {
    Json params = {{"links", {std::format("127.0.0.1:{}",
                                          (*lender)->port())}},
                   {"key", key}, {"streams", 3}, {"chunk_kb", 64},
                   {"wait_ms", 2000}};
    std::string e;
    auto m = g::open_far_memory(
        vp::to_flex({{"transport", "valtz-far"}, {"params", params}}), &e);
    return std::make_pair(m, e);
  };
  {
    auto [far, e] = open(hex);
    REQUIRE(far != nullptr);
    CHECK(far->bytes() == (64u << 20) && sized == 1);
    // Two pieces at once, cut in chunks over the three connections.
    std::vector<std::uint8_t> a(300000), b(5000), ra(a.size()), rb(b.size());
    for (std::size_t i = 0; i < a.size(); ++i) { a[i] = (std::uint8_t)(i * 7); }
    for (std::size_t i = 0; i < b.size(); ++i) { b[i] = (std::uint8_t)(i + 3); }
    g::FarPiece w[2] = {{1000, a.data(), a.size()},
                        {(64u << 20) - b.size(), b.data(), b.size()}};
    CHECK(far->write(w, 2, &e));
    g::FarPiece r[2] = {{1000, ra.data(), ra.size()},
                        {(64u << 20) - b.size(), rb.data(), rb.size()}};
    CHECK(far->read(r, 2, &e));
    CHECK(ra == a && rb == b);
    // Past the memory lent: refused before anything is sent.
    g::FarPiece past{(64u << 20) - 10, rb.data(), 20};
    CHECK(!far->read(&past, 1, &e));
    // Another Mac while this one holds the session: no memory for it.
    auto [other, e2] = open(hex);
    CHECK(other == nullptr && e2.find("no memory") != std::string::npos);
    // A wrong key: refused.
    auto [wrong, e3] = open(std::string(64, 'b'));
    CHECK(wrong == nullptr && e3.find("key") != std::string::npos);
    CHECK((*lender)->traffic().lent == (64u << 20));
  }
  // Let go: the session ends, its memory given back; the next is sized
  // anew.
  for (int i = 0; i < 100 && (*lender)->traffic().lent != 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK((*lender)->traffic().lent == 0);
  auto [again, e4] = open(hex);
  CHECK(again != nullptr && sized == 2);
}

TEST(vpipe_plugin, a_split_dits_partials_cross_between_ranks)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-tp"));
  REQUIRE(ts.s);
  namespace g = vpipe::genai;
  if (!g::tp_transports_available()) {
    SKIP("vpipe without tensor-parallel/1");
  }
  g::TpTransport* tr = g::find_tp_transport(ex::kTpTransport);
  REQUIRE(tr != nullptr);
  constexpr g::TpDType kBf16 = g::TpDType::kBF16;
  static int port = 47400 + (int)(::getpid() % 400) * 4;
  auto params = [&](const char* role, int links, const char* key) {
    Json l = Json::array();
    for (int i = 0; i < links; ++i) {
      l.push_back(std::format("127.0.0.1:{}", port + i));
    }
    return vp::to_flex({{"role", role}, {"links", l}, {"key", key},
                        {"wait_ms", 5000}});
  };
  g::TpShare r0, r1;
  r0.ranks = r1.ranks = 2;
  r1.rank = 1;
  struct Pair {
    std::shared_ptr<g::TpChannel> a, b;
  };
  auto open = [&](int links, const char* ka, const char* kb) {
    std::string e0, e1;
    Pair p{tr->open(params("listen", links, ka), r0, &e0),
           tr->open(params("connect", links, kb), r1, &e1)};
    port += links;
    return p;
  };
  // Both ranks at once, as two Macs reach the same reduction point.
  auto swap = [](Pair& p, std::size_t n, std::uint64_t s0, std::uint64_t s1,
                 std::string* e0, std::string* e1) {
    std::vector<std::uint8_t> a(n), b(n), ga(n), gb(n);
    for (std::size_t i = 0; i < n; ++i) {
      a[i] = (std::uint8_t)(i * 7);
      b[i] = (std::uint8_t)(i * 13 + 1);
    }
    bool okb = false;
    std::thread t([&] {
      okb = p.b->exchange(b.data(), gb.data(), n, kBf16, s1, e1);
    });
    const bool oka = p.a->exchange(a.data(), ga.data(), n, kBf16, s0, e0);
    t.join();
    // Each buffer forgotten as the host forgets one it frees: the next
    // exchange is of other memory.
    p.a->forget(a.data(), n);
    p.a->forget(ga.data(), n);
    p.b->forget(b.data(), n);
    p.b->forget(gb.data(), n);
    return oka && okb && ga == b && gb == a;
  };
  // What the transport has carried, as the engine reads it for the
  // status bar's Fleet popover (exchange.h's kTpTrafficSymbol).
  void* h = ::dlopen(vp::find_plugin().c_str(), RTLD_LAZY | RTLD_NOLOAD);
  REQUIRE(h != nullptr);
  auto traffic = reinterpret_cast<ex::TpTrafficFn>(
      ::dlsym(h, ex::kTpTrafficSymbol));
  ::dlclose(h);
  REQUIRE(traffic != nullptr);
  const char* key = "00112233445566778899aabbccddeeff";
  for (int links : {1, 2}) {
    Pair p = open(links, key, key);
    REQUIRE(p.a && p.b);
    unsigned long long t0[3], t1[3];
    traffic(t0);
    CHECK(t0[2] >= 2);  // both ranks' channels open
    std::string e0, e1;
    // Odd sizes: the stripes are not equal, and the last may be short.
    CHECK(swap(p, (std::size_t)1 << 20 | 3, 0, 0, &e0, &e1));
    CHECK(swap(p, 5, 1, 1, &e0, &e1));
    CHECK(swap(p, 0, 2, 2, &e0, &e1));
    CHECK(swap(p, (std::size_t)24 << 20, 3, 3, &e0, &e1));
    CHECK(e0.empty() && e1.empty());
    // Each rank sent its partial and took the other's: both counted.
    traffic(t1);
    const unsigned long long each =
        ((1ull << 20) | 3) + 5 + 0 + (24ull << 20);
    CHECK(t1[0] - t0[0] == 2 * each);
    CHECK(t1[1] - t0[1] == 2 * each);
    // A rank one exchange ahead of its peer: both fail, saying so.
    CHECK(!swap(p, 64, 4, 5, &e0, &e1));
    CHECK(e0.find("out of step") != std::string::npos);
  }
  {
    // Another key: refused at the handshake, by name.
    Pair p = open(1, key, "ffeeddccbbaa99887766554433221100");
    REQUIRE(p.a && p.b);
    std::string e0, e1;
    CHECK(!swap(p, 64, 0, 0, &e0, &e1));
    CHECK(e0.find("key") != std::string::npos ||
          e1.find("key") != std::string::npos);
  }
  // RDMA asked of one rank alone: "auto" settles for TCP beside a peer
  // not asked (the sums still cross); devices NAMED are required -- both
  // ranks fail, saying why (a Mac without RDMA refuses them at open).
  auto with_rdma = [&](const char* role, Json rdma) {
    Json l = Json::array({std::format("127.0.0.1:{}", port)});
    return vp::to_flex({{"role", role}, {"links", l}, {"key", key},
                        {"wait_ms", 5000}, {"rdma", rdma}});
  };
  {
    std::string e0, e1;
    Pair p{tr->open(with_rdma("listen", "auto"), r0, &e0),
           tr->open(params("connect", 1, key), r1, &e1)};
    ++port;
    REQUIRE(p.a && p.b);
    CHECK(swap(p, (std::size_t)3 << 20 | 1, 0, 0, &e0, &e1));
    CHECK(e0.empty() && e1.empty());
  }
  {
    std::string e0, e1;
    Pair p{tr->open(with_rdma("listen", Json::array({"rdma_en1"})), r0,
                    &e0),
           tr->open(params("connect", 1, key), r1, &e1)};
    ++port;
    if (p.a) {
      REQUIRE(p.b);
      CHECK(!swap(p, 64, 0, 0, &e0, &e1));
      CHECK(e0.find("not asked for RDMA") != std::string::npos);
      CHECK(e1.find("asks for RDMA") != std::string::npos);
    } else {
      CHECK(e0.find("RDMA") != std::string::npos);
    }
  }
  // STOPPED while a rank waits -- for a peer that never comes, listening
  // or connecting; for the partial of a peer that never sends -- the
  // exchange ends at once, "stopped", not when the wait runs out.
  auto stop_after = [](int ms) {
    const auto at = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(ms);
    return [at] { return std::chrono::steady_clock::now() >= at; };
  };
  auto waits = [&](const char* role) {
    Json l = Json::array({std::format("127.0.0.1:{}", port++)});
    std::string e;
    auto ch = tr->open(vp::to_flex({{"role", role}, {"links", l},
                                    {"key", key}, {"wait_ms", 60000}}),
                       std::string(role) == "listen" ? r0 : r1, &e);
    REQUIRE(ch);
    ch->set_stop(stop_after(300));
    std::vector<std::uint8_t> a(64), b(64);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!ch->exchange(a.data(), b.data(), a.size(), kBf16, 0, &e));
    CHECK(std::chrono::steady_clock::now() - t0 <
          std::chrono::seconds(3));
    CHECK(e.find("stopped") != std::string::npos);
    ch->set_stop({});
  };
  waits("listen");
  waits("connect");
  // Torn down before its peer came, no stop set (stopped before its
  // denoise began): let go at once, not at its wait.
  for (const char* role : {"listen", "connect"}) {
    Json l = Json::array({std::format("127.0.0.1:{}", port++)});
    std::string e;
    auto ch = tr->open(vp::to_flex({{"role", role}, {"links", l},
                                    {"key", key}, {"wait_ms", 60000}}),
                       std::string(role) == "listen" ? r0 : r1, &e);
    REQUIRE(ch);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto t0 = std::chrono::steady_clock::now();
    ch.reset();
    CHECK(std::chrono::steady_clock::now() - t0 <
          std::chrono::seconds(2));
  }
  {
    Pair p = open(1, key, key);
    REQUIRE(p.a && p.b);
    std::string e0, e1;
    CHECK(swap(p, 4096, 0, 0, &e0, &e1));
    // The peer computes on and never sends: rank 0 stopped meanwhile.
    p.a->set_stop(stop_after(300));
    std::vector<std::uint8_t> a(4096), b(4096);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!p.a->exchange(a.data(), b.data(), a.size(), kBf16, 1, &e0));
    CHECK(std::chrono::steady_clock::now() - t0 <
          std::chrono::seconds(3));
    CHECK(e0.find("stopped") != std::string::npos);
    p.a->set_stop({});
  }
  // Not two ranks: refused at open.
  g::TpShare three;
  three.ranks = 3;
  std::string err;
  CHECK(!tr->open(params("listen", 1, key), three, &err));
  CHECK(!err.empty());
}

TEST(vpipe_plugin, declares_its_commands)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-decl"));
  REQUIRE(ts.s);
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("decl", Json::object()).dump());
  REQUIRE(h);
  Json sink = Json::parse(h.stage("sink").commands_json(), nullptr, false);
  Json src = Json::parse(h.stage("src").commands_json(), nullptr, false);
  auto names = [](const Json& cmds) {
    std::vector<std::string> v;
    for (const auto& c : cmds) {
      v.push_back(jget<std::string>(c, "name", ""));
    }
    return v;
  };
  CHECK(names(sink) == (std::vector<std::string>{ex::kCmdNext,
                                                 ex::kCmdStats}));
  CHECK(names(src) == (std::vector<std::string>{ex::kCmdLease, ex::kCmdPush,
                                                ex::kCmdEmit,
                                                ex::kCmdFinish}));
  // Commands are refused, not queued, before launch.
  vpipe::CommandHandle early = h.stage("sink").command(ex::kCmdNext);
  CHECK(early.wait(0) == vpipe::CommandState::Failed);
  ts.s->unload_pipeline(h);
}

// The whole point: the bytes Valtz fills in a lease are the bytes it
// reads back from the sink -- same address, no copy on the way -- and
// they stay valid after the pipeline unloads and the session is gone.
TEST(vpipe_plugin, lease_reaches_sink_in_place)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-lease"));
  REQUIRE(ts.s);
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("lease", {{ex::kSinkPolicy, ex::kSinkPolicyQueue}}).dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);

  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  vp::SourceWriter src(h.stage("src"));
  Unloader unload{ts, h};
  auto lease = src.lease(Tensor::DType::U8, {3, 4, 5}, {{"tag", 7}});
  REQUIRE_OK(lease);
  REQUIRE(lease->size() >= 60);
  CHECK(lease->mtl_buffer() != nullptr);  // Metal shared memory
  std::uint8_t* leased = lease->data();
  for (int i = 0; i < 60; ++i) {
    leased[i] = static_cast<std::uint8_t>(i);
  }
  lease->commit();
  REQUIRE_OK(src.finish());
  REQUIRE(ts.s->wait_pipelines(10000).code == 0);
  reader.join();
  CHECK(reader.reached_eos());

  REQUIRE(got.beats.size() == 1);
  TensorPtr t = got.beats[0].tensor;
  REQUIRE(t);
  CHECK(t->data == leased);
  CHECK(t->mtl_buffer == lease->mtl_buffer());
  CHECK(t->shape == (std::vector<std::int64_t>{3, 4, 5}));
  CHECK(t->byte_size == 60);
  CHECK(got.beats[0].seq == 1);
  CHECK(jget(t->meta, "tag", 0) == 7);

  unload.release();
  ts.s->unload_pipeline(h);
  ts.destroy();
  bool intact = true;
  for (int i = 0; i < 60; ++i) {
    intact = intact && t->data[i] == i;
  }
  CHECK(intact);
}

TEST(vpipe_plugin, push_gathers_strides_and_emit_sends_json)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-push"));
  REQUIRE(ts.s);
  // depth 1: the sink back-pressures the source while the reader drains.
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("push", {{ex::kSinkPolicy, ex::kSinkPolicyQueue},
                     {ex::kSinkDepth, 1}}).dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);
  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  vp::SourceWriter src(h.stage("src"));
  Unloader unload{ts, h};

  // [2,3] u8 with padded rows: a row stride of 4 elements.
  auto store = std::make_shared<std::vector<std::uint8_t>>(
      std::vector<std::uint8_t>{0, 1, 2, 99, 3, 4, 5, 99});
  Tensor padded;
  padded.dtype = Tensor::DType::U8;
  padded.shape = {2, 3};
  padded.strides = {4, 1};
  padded.data = store->data();
  padded.byte_size = store->size();
  padded.owner = store;
  REQUIRE_OK(src.push(padded, {{"i", 1}}));
  REQUIRE_OK(src.emit({{"text", "hello"}}));
  REQUIRE_OK(src.finish());
  REQUIRE(ts.s->wait_pipelines(10000).code == 0);
  reader.join();
  CHECK(reader.reached_eos());

  REQUIRE(got.beats.size() == 2);
  TensorPtr t = got.beats[0].tensor;
  REQUIRE(t);
  CHECK(t->contiguous());
  CHECK(t->byte_size == 6);
  bool packed = true;
  for (int i = 0; i < 6; ++i) {
    packed = packed && t->data[i] == i;
  }
  CHECK(packed);
  CHECK(jget(t->meta, "i", 0) == 1);
  CHECK(!got.beats[1].tensor);
  CHECK(jget<std::string>(got.beats[1].meta, "text", "") == "hello");
  CHECK(got.beats[1].seq == 2);
  unload.release();
  ts.s->unload_pipeline(h);
}

// What a kept encoding carries back (DESIGN §4l), through a real session:
// a LIST beat -- an edit's latents, each item its own shape and sideband
// -- handed out an item at a time and put back together; a tensor of no
// bytes ([0, 96]: no reference rows) with its type and shape; an empty
// list. Sidebands go as FlexData's own binary, every number's kind kept.
TEST(vpipe_plugin, a_list_and_a_tensor_of_no_bytes_go_through)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-list"));
  REQUIRE(ts.s);
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("list", {{ex::kSinkPolicy, ex::kSinkPolicyQueue},
                     {ex::kSinkDepth, 8}}).dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);
  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  vp::SourceWriter src(h.stage("src"));
  Unloader unload{ts, h};

  auto floats = [](std::vector<float> v, std::vector<std::int64_t> shape) {
    std::vector<std::uint8_t> b(v.size() * 4);
    std::memcpy(b.data(), v.data(), b.size());
    return make_owned_tensor(Tensor::DType::F32, std::move(shape),
                             std::move(b), Json::object());
  };
  vpipe::FlexData a = vpipe::FlexData::make_object();
  a.as_object().insert("k", vpipe::FlexData::make_int(-5));
  vpipe::FlexData b = vpipe::FlexData::make_object();
  b.as_object().insert("u", vpipe::FlexData::make_uint(7));
  vpipe::FlexData whole = vpipe::FlexData::make_object();
  whole.as_object().insert("n", vpipe::FlexData::make_uint(2));
  // The first item in CPU memory, the second in a Metal buffer: each as
  // it was made.
  REQUIRE_OK(src.push_kept_list(
      {floats({1, 2}, {1, 2}), floats({3, 4}, {2, 1})},
      {a.to_binary(), b.to_binary()}, {false, true}, whole.to_binary()));
  Tensor none;
  none.dtype = Tensor::DType::F32;
  none.shape = {0, 96};
  REQUIRE_OK(src.push_kept(none, a.to_binary(), false));
  REQUIRE_OK(src.push_kept_list({}, {}, {}, whole.to_binary()));
  REQUIRE_OK(src.finish());
  REQUIRE(ts.s->wait_pipelines(10000).code == 0);
  reader.join();
  CHECK(reader.reached_eos());

  REQUIRE(got.beats.size() == 3);
  const vp::SinkBeat& list = got.beats[0];
  CHECK(list.is_list);
  REQUIRE(list.items.size() == 2);
  CHECK(jget(list.meta, "n", 0) == 2);
  const TensorPtr& t0 = list.items[0].tensor;
  const TensorPtr& t1 = list.items[1].tensor;
  REQUIRE(t0 && t1);
  CHECK(t0->shape == (std::vector<std::int64_t>{1, 2}));
  CHECK(t1->shape == (std::vector<std::int64_t>{2, 1}));
  CHECK(t0->mtl_buffer == nullptr);
  CHECK(t1->mtl_buffer != nullptr);
  float v[2] = {};
  std::memcpy(v, t1->data, 8);
  CHECK(v[0] == 3.0f && v[1] == 4.0f);
  const auto sb0 = vpipe::FlexData::from_binary(list.items[0].sideband_bin);
  const auto sb1 = vpipe::FlexData::from_binary(list.items[1].sideband_bin);
  CHECK(sb0.as_object().at("k").is_int());
  CHECK(sb0.as_object().at("k").as_int(0) == -5);
  CHECK(sb1.as_object().at("u").is_uint());
  const vp::SinkBeat& empty = got.beats[1];
  CHECK(!empty.is_list);
  REQUIRE(empty.tensor);
  CHECK(empty.tensor->dtype == Tensor::DType::F32);
  CHECK(empty.tensor->shape == (std::vector<std::int64_t>{0, 96}));
  CHECK(empty.tensor->byte_size == 0);
  CHECK(jget(empty.meta, "k", 0) == -5);
  CHECK(got.beats[2].is_list && got.beats[2].items.empty());
  CHECK(jget(got.beats[2].meta, "n", 0) == 2);
  unload.release();
  ts.s->unload_pipeline(h);
}

TEST(vpipe_plugin, latest_keeps_the_newest)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-latest"));
  REQUIRE(ts.s);
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("latest", {{ex::kSinkPolicy, ex::kSinkPolicyLatest},
                       {ex::kSinkDepth, 1}}).dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);
  vp::SourceWriter src(h.stage("src"));
  // Nobody reads yet: a `latest` sink never makes the producer wait.
  auto store = std::make_shared<std::vector<std::uint8_t>>(4, 0);
  for (int i = 0; i < 5; ++i) {
    (*store)[0] = static_cast<std::uint8_t>(i);
    Tensor t;
    t.shape = {4};
    t.data = store->data();
    t.byte_size = 4;
    t.owner = store;
    REQUIRE_OK(src.push(t, {{"i", i}}));
  }
  REQUIRE_OK(src.finish());
  // Let the sink see all five and the end, then read.
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(10);
  Json st;
  do {
    st = stats(h);
    if (jget(st, ex::kEos, false)) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  } while (std::chrono::steady_clock::now() < deadline);
  CHECK(jget(st, ex::kEos, false));
  CHECK(jget(st, ex::kReceived, 0) == 5);
  CHECK(jget(st, ex::kDropped, 0) == 4);

  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  Unloader unload{ts, h};
  REQUIRE(ts.s->wait_pipelines(10000).code == 0);
  reader.join();
  CHECK(reader.reached_eos());
  REQUIRE(got.beats.size() == 1);
  CHECK(got.beats[0].seq == 5);
  CHECK(got.beats[0].dropped == 4);
  REQUIRE(got.beats[0].tensor);
  CHECK(got.beats[0].tensor->data[0] == 4);
  unload.release();
  ts.s->unload_pipeline(h);
}

TEST(vpipe_plugin, stop_ends_a_waiting_reader)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-stop"));
  REQUIRE(ts.s);
  vpipe::PipelineHandle h = ts.s->load_pipeline(
      graph("stop", Json::object()).dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);
  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  Unloader unload{ts, h};
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  ts.s->stop_pipeline(h);
  reader.join();  // the stop cancels its `next`
  CHECK(!reader.reached_eos());
  CHECK(!reader.ended_by().empty());
  CHECK(got.beats.empty());
  unload.release();
  ts.s->unload_pipeline(h);
}

// Json <-> FlexData, tree to tree: every kind survives, and the number
// kinds stay apart (JSON text would make them all "a number").
TEST(vpipe_plugin, flex_json_round_trip_keeps_kinds)
{
  const Json j = {
    {"null", nullptr}, {"yes", true}, {"neg", -3},
    {"big", std::uint64_t{18446744073709551615ull}}, {"real", 2.5},
    {"three", 3.0}, {"text", "héllo"},
    {"list", Json::array({1, "two", Json::object({{"k", false}})})},
    {"nested", {{"deep", {{"x", 1}}}}},
  };
  const vpipe::FlexData f = vp::to_flex(j);
  REQUIRE(f.is_object());
  CHECK(vp::field(f, "neg").is_int());
  CHECK(vp::field(f, "big").is_uint());
  CHECK(vp::field_uint(f, "big") == 18446744073709551615ull);
  CHECK(vp::field(f, "three").is_real());   // 3.0 stays a real
  CHECK(vp::field(f, "null").is_null());
  CHECK(vp::field_str(f, "text") == "héllo");
  CHECK(vp::field_str(f, "missing", "fallback") == "fallback");
  CHECK(vp::field_uint(f, "text", 9) == 9);  // wrong kind: the fallback
  const Json back = vp::from_flex(f);
  CHECK(back == j);
  CHECK(back["three"].is_number_float());
  CHECK(back["big"].is_number_unsigned());
}

// The session's live progress reports, read as the engine reads them:
// the document SessionIntf::progress() hands over, through flex-json.
TEST(vpipe_plugin, session_progress_document)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-progress"));
  REQUIRE(ts.s);
  const Json doc = vp::from_flex(ts.s->progress());
  REQUIRE(doc.is_object());
  CHECK(doc["version"].is_number_unsigned());
  CHECK(doc["version"].get<std::uint64_t>() == ts.s->progress_version());
  CHECK(doc["items"].is_array());
  CHECK(doc["items"].empty());  // nothing running
  CHECK(vp::JobProgress::last_id(doc) == 0);
  vp::JobProgress p(0, false);
  CHECK(p.read(doc, 0).phase == kPhasePrepare);
}

namespace {

Json
report(std::uint64_t id, const std::string& desc, std::uint64_t done,
       std::uint64_t total, std::uint64_t seq = 0)
{
  return {{"id", id},       {"desc", desc}, {"done", done},
          {"total", total}, {"detail", ""}, {"seq", seq ? seq : id},
          {"elapsed_ms", 1500}};
}

Json
reports(Json items)
{
  return {{"version", 1}, {"items", std::move(items)}};
}

}

// vpipe's report list -> a job's phase: its names mapped, an earlier
// job's reports ignored, the oldest still counting followed.
TEST(engine_progress, phases_from_reports)
{
  vp::JobProgress p(/*after=*/4, /*download=*/false);
  // Before anything counts, and with only an earlier job's leftover.
  CHECK(p.read(reports(Json::array()), 0).phase == kPhasePrepare);
  CHECK(p.read(reports({report(3, "denoise", 2, 10)}), 0).phase ==
        kPhasePrepare);

  // The denoise, per block: its count and fraction.
  vp::JobPhase d = p.read(reports({report(5, "denoise", 120, 480)}), 0);
  CHECK(d.phase == kPhaseDenoise);
  CHECK(d.done == 120 && d.total == 480);
  CHECK(d.fraction() == 0.25f);
  CHECK(d.elapsed == 1.5);
  CHECK(d.data()["phase"] == "denoise");
  CHECK(d.same(p.read(reports({report(5, "denoise", 120, 480, 9)}), 0)));
  CHECK(!d.same(p.read(reports({report(5, "denoise", 121, 480)}), 0)));

  // Between the denoise and the decode nothing is live: finishing.
  CHECK(p.read(reports(Json::array()), 0).phase == kPhaseFinish);

  // A clip's frames and its sound side by side: the older, still
  // counting, whichever moved last.
  const Json both = reports({report(6, "vae decode", 3, 15, 40),
                             report(7, "audio vae decode", 1, 4, 41)});
  CHECK(p.read(both, 0).phase == kPhaseDecode);
  // The frames done (a bar left open at its total): the sound.
  const Json sound = reports({report(6, "vae decode", 15, 15, 40),
                              report(7, "audio vae decode", 2, 4, 41)});
  CHECK(p.read(sound, 0).phase == kPhaseSound);
  // Every one at its total: the newest moved.
  const Json done = reports({report(6, "vae decode", 15, 15, 42),
                             report(7, "audio vae decode", 4, 4, 41)});
  CHECK(p.read(done, 0).phase == kPhaseDecode);

  // Indeterminate counts, and names Valtz has no word for.
  vp::JobPhase r = p.read(reports({report(8, "encoding references", 0, 0),
                                   report(9, "lora fuse", 1, 2)}), 0);
  CHECK(r.phase == kPhaseReferences);
  CHECK(r.fraction() == -1.0f);
  vp::JobPhase w = p.read(reports({report(9, "lora fuse", 1, 2)}), 0);
  CHECK(w.phase == kPhaseWork);
  CHECK(w.label == "lora fuse");

  // A download names its big file; between them it is still
  // downloading, uncounted.
  vp::JobProgress f(/*after=*/0, /*download=*/true);
  vp::JobPhase dl =
      f.read(reports({report(1, "model.safetensors", 5, 10)}), 0);
  CHECK(dl.phase == kPhaseDownload);
  CHECK(dl.label == "model.safetensors");
  vp::JobPhase gap = f.read(reports(Json::array()), 0);
  CHECK(gap.phase == kPhaseDownload);
  CHECK(gap.label.empty() && gap.total == 0);
}

// A download runs beside the graphs (the engine's two lanes), its reports
// in the same list: each job follows its own -- the download its files,
// the generation its stages.
TEST(engine_progress, a_download_beside_a_graph)
{
  CHECK(vp::names_a_file("model-00001-of-00004.safetensors"));
  CHECK(vp::names_a_file("taeh3.pth"));
  CHECK(!vp::names_a_file("denoise"));
  CHECK(!vp::names_a_file("vae decode"));
  CHECK(!vp::names_a_file(".hidden"));
  CHECK(!vp::names_a_file("trailing."));
  const Json both = reports({report(5, "model.safetensors", 3, 10, 50),
                             report(6, "denoise", 2, 8, 49)});
  vp::JobProgress gen(/*after=*/4, /*download=*/false);
  vp::JobPhase g = gen.read(both, 0);
  CHECK(g.phase == kPhaseDenoise);
  CHECK(g.done == 2 && g.total == 8);
  vp::JobProgress dl(/*after=*/4, /*download=*/true);
  vp::JobPhase d = dl.read(both, 0);
  CHECK(d.phase == kPhaseDownload);
  CHECK(d.label == "model.safetensors" && d.done == 3);
  // The download's file alone live: the generation is between its
  // phases (preparing), not downloading.
  vp::JobProgress fresh(/*after=*/4, /*download=*/false);
  CHECK(fresh.read(reports({report(5, "model.safetensors", 4, 10)}), 0)
            .phase == kPhasePrepare);
  CHECK(dl.read(reports({report(6, "denoise", 3, 8)}), 0).phase ==
        kPhaseDownload);
}

// A download of several files is counted WHOLE (vpipe's model-fetch's
// "download <repo>" report: all the files' bytes, those present done):
// followed alone while it is live, whichever file is in flight -- not
// each shard's own percentage, restarting at every one. A generation
// beside it never takes it.
TEST(engine_progress, a_download_is_counted_whole)
{
  CHECK(vp::a_download_report("download krea/Krea-2-Turbo"));
  CHECK(vp::a_download_report("download black-forest-labs/FLUX.2-klein-9B"));
  CHECK(vp::a_download_report("model-00002-of-00004.safetensors"));
  CHECK(!vp::a_download_report("denoise"));
  vp::JobProgress dl(/*after=*/0, /*download=*/true);
  const std::uint64_t gb = 1'000'000'000;
  // 8 of 33 GB down: the first shard whole, the second at a quarter.
  vp::JobPhase d = dl.read(
      reports({report(1, "download krea/Krea-2-Turbo", 8 * gb, 33 * gb),
               report(2, "diffusion_pytorch_model-00002-of-00005"
                         ".safetensors", 1 * gb, 4 * gb)}), 0);
  CHECK(d.phase == kPhaseDownload);
  CHECK(d.done == 8 * gb && d.total == 33 * gb);
  CHECK(d.label.empty());
  // Between shards, and on the next one: still the whole, never back.
  vp::JobPhase gap = dl.read(
      reports({report(1, "download krea/Krea-2-Turbo", 11 * gb, 33 * gb)}),
      1);
  CHECK(gap.done == 11 * gb && gap.total == 33 * gb);
  vp::JobPhase next = dl.read(
      reports({report(1, "download krea/Krea-2-Turbo", 12 * gb, 33 * gb),
               report(3, "text_encoder/model-00001-of-00002.safetensors",
                      1 * gb, 5 * gb)}), 2);
  CHECK(next.done == 12 * gb && next.label.empty());
  CHECK(next.fraction() > 0.36f && next.fraction() < 0.37f);
  // A generation beside it reads none of it.
  vp::JobProgress gen(/*after=*/0, /*download=*/false);
  CHECK(gen.read(reports({report(1, "download krea/Krea-2-Turbo", gb,
                                 33 * gb)}), 0).phase == kPhasePrepare);
  // An older vpipe, no whole: its files, as before.
  vp::JobProgress old(/*after=*/0, /*download=*/true);
  vp::JobPhase f = old.read(
      reports({report(1, "model-00001-of-00002.safetensors", 3, 10)}), 0);
  CHECK(f.label == "model-00001-of-00002.safetensors" && f.done == 3);
}

// A stage that drops its beat says so in a WARNING ending "; skipping",
// and the graph ends with no file: the job's failure is that line, not
// "see the log" (a Ref2VA reference too short to read, 2026-11-07).
TEST(engine_progress, a_job_that_wrote_nothing_names_its_stages_refusal)
{
  const std::string_view line =
      "VideoRefEncoderStage('video-ref-encoder'): reference 1: a reference "
      "video is read at 2.000000 fps and its sampled frames are merged in "
      "groups of 2, so it must run at least 13 frames, got 9; skipping";
  CHECK(vp::is_refusal(line));
  CHECK(vp::is_refusal("LoadTensorStage('x'): no file; skipping.\n"));
  CHECK(!vp::is_refusal("VideoRefEncoderStage('e'): whole_references "
                        "names reference 3 but the request has 2; ignored"));
  CHECK(vp::is_refusal("EsrganUpscaleStage('upscale'): a 9000x9000 picture "
                       "needs 40.0 GB; the picture is dropped"));
  CHECK(!vp::is_refusal("model ready (48 layers)"));
  const std::string why = vp::no_file_reason("the clip", line);
  CHECK(why.starts_with("vpipe finished without writing the clip: "
                        "VideoRefEncoderStage('video-ref-encoder'): "
                        "reference 1: "));
  CHECK(why.ends_with("got 9"));
  CHECK(vp::no_file_reason("its file", "") ==
        "vpipe finished without writing its file (see the log)");
}

// A clip's writer counts its frames: an export's (its report named
// kExportReport) its phase, counted; in a generation ("save video"), the
// frames written after the decode -- finishing.
TEST(engine_progress, a_clip_s_writer)
{
  vp::JobProgress e(/*after=*/0, /*download=*/false, /*exporting=*/true);
  CHECK(e.read(reports(Json::array()), 0).phase == kPhasePrepare);
  vp::JobPhase x =
      e.read(reports({report(1, vp::kExportReport, 900, 3600)}), 0);
  CHECK(x.phase == kPhaseExport);
  CHECK(x.done == 900 && x.total == 3600);
  CHECK(x.fraction() == 0.25f);
  // Written: the soundtrack is joined -- finishing.
  CHECK(e.read(reports(Json::array()), 0).phase == kPhaseFinish);
  vp::JobProgress g(/*after=*/0, /*download=*/false);
  CHECK(g.read(reports({report(1, "vae decode", 9, 9),
                        report(2, "save video", 5, 9)}), 0)
            .phase == kPhaseFinish);
  // An older vpipe names an export's writer "save video": the export's
  // while no other graph runs.
  vp::JobProgress old(/*after=*/0, /*download=*/false, /*exporting=*/true);
  old.set_alone(true);
  vp::JobPhase o = old.read(reports({report(1, "save video", 9, 36)}), 0);
  CHECK(o.phase == kPhaseExport && o.done == 9);
}

// An export runs beside a generation (the engine's export lane), the two
// writers' reports in one list: each job follows its own -- the export
// its named writer, the generation its stages and its "save video".
TEST(engine_progress, an_export_beside_a_generation)
{
  const Json both = reports({report(5, "denoise", 2, 8, 49),
                             report(6, vp::kExportReport, 30, 120, 50)});
  vp::JobProgress gen(/*after=*/4, /*download=*/false);
  vp::JobPhase g = gen.read(both, 0);
  CHECK(g.phase == kPhaseDenoise && g.done == 2);
  vp::JobProgress exp(/*after=*/4, /*download=*/false, /*exporting=*/true);
  vp::JobPhase x = exp.read(both, 0);
  CHECK(x.phase == kPhaseExport && x.done == 30 && x.total == 120);
  // The generation's writer is not the export's, alone or not; the
  // export's alone live is not the generation's.
  const Json writers = reports({report(6, vp::kExportReport, 40, 120, 52),
                                report(7, "save video", 3, 39, 51)});
  CHECK(exp.read(writers, 0).done == 40);
  vp::JobProgress gen2(/*after=*/4, /*download=*/false);
  CHECK(gen2.read(reports({report(6, vp::kExportReport, 40, 120)}), 0)
            .phase == kPhasePrepare);
  vp::JobPhase w = gen2.read(writers, 0);
  CHECK(w.phase == kPhaseFinish && w.done == 3);
  // Not alone, an export takes no "save video".
  vp::JobProgress busy(/*after=*/4, /*download=*/false, /*exporting=*/true);
  CHECK(busy.read(reports({report(7, "save video", 3, 39)}), 0).phase ==
        kPhasePrepare);
}

// A clip regenerated (DESIGN §4q): the draft's denoise, its latent
// enlarged, the refine's denoise -- the reports opened after the latent
// upscaler's are the refine's, and between the draft and it the latent
// is enlarging, not finishing. An upscale by the refiner has no draft:
// every denoise is the refine's.
TEST(engine_progress, a_regenerate_s_draft_and_refine)
{
  vp::JobProgress p(/*after=*/0, /*download=*/false);
  p.set_regenerate(/*drafted=*/true);
  CHECK(p.read(reports({report(1, "denoise", 3, 40)}), 0).phase ==
        kPhaseDenoise);
  CHECK(p.read(reports(Json::array()), 1).phase == kPhaseEnlarge);
  CHECK(p.read(reports({report(2, "latent upscale", 5, 37)}), 2).phase ==
        kPhaseEnlarge);
  // The draft decoded for the stage beside it: still enlarging.
  CHECK(p.read(reports({report(2, "latent upscale", 37, 37),
                        report(3, "vae decode", 6, 56)}),
               2.5).phase == kPhaseEnlarge);
  const vp::JobPhase r = p.read(reports({report(3, "vae decode", 56, 56),
                                         report(4, "denoise", 10, 150)}),
                                3);
  CHECK(r.phase == kPhaseRegenerate && r.done == 10 && r.total == 150);
  CHECK(p.read(reports({report(3, "vae decode", 56, 56),
                        report(4, "denoise", 150, 150),
                        report(5, "vae decode", 1, 20)}),
               4).phase == kPhaseDecode);
  CHECK(p.read(reports(Json::array()), 5).phase == kPhaseFinish);
  vp::JobProgress u(/*after=*/0, /*download=*/false);
  u.set_regenerate(/*drafted=*/false);
  CHECK(u.read(reports({report(1, "denoise", 1, 150)}), 0).phase ==
        kPhaseRegenerate);
  // UltraFrame's draft enlarged in pixel space: its frames decoded and
  // upscaled -- Kandinsky's report one a frame -- are the enlarging.
  vp::JobProgress x(/*after=*/0, /*download=*/false);
  x.set_regenerate(/*drafted=*/true);
  CHECK(x.read(reports({report(1, "denoise", 40, 40)}), 0).phase ==
        kPhaseDenoise);
  CHECK(x.read(reports({report(2, "vae decode", 1, 8)}), 1).phase ==
        kPhaseEnlarge);
  CHECK(x.read(reports({report(3, "kandinsky image sr", 5, 100)}), 2).phase ==
        kPhaseEnlarge);
  CHECK(x.read(reports({report(4, "kandinsky image sr", 5, 100)}), 3).phase ==
        kPhaseEnlarge);
  CHECK(x.read(reports({report(5, "denoise", 2, 50)}), 4).phase ==
        kPhaseRegenerate);
  // 4x-UltraSharp's alike; on a picture of its own, the restoring.
  vp::JobProgress e(/*after=*/0, /*download=*/false);
  e.set_regenerate(/*drafted=*/true);
  CHECK(e.read(reports({report(1, "denoise", 40, 40)}), 0).phase ==
        kPhaseDenoise);
  CHECK(e.read(reports({report(2, "esrgan upscale", 1, 6)}), 1).phase ==
        kPhaseEnlarge);
  CHECK(e.read(reports({report(3, "denoise", 2, 50)}), 2).phase ==
        kPhaseRegenerate);
  vp::JobProgress still(/*after=*/0, /*download=*/false);
  CHECK(still.read(reports({report(1, "esrgan upscale", 1, 6)}), 0).phase ==
        kPhaseRestore);
  // Not a regenerate: a latent upscaler's report is its phase alone.
  vp::JobProgress plain(/*after=*/0, /*download=*/false);
  CHECK(plain.read(reports({report(1, "denoise", 1, 8)}), 0).phase ==
        kPhaseDenoise);
}

// A draft enlarged FRAME BY FRAME is one count over the clip, whoever
// enlarges it: 4x-UltraSharp's report a frame (4 tiles here) ran the bar
// 0-100% for each.
TEST(engine_progress, a_drafts_frames_are_counted_as_one)
{
  vp::JobProgress p(/*after=*/0, /*download=*/false);
  p.set_regenerate(/*drafted=*/true);
  p.set_frames(10);
  p.read(reports({report(1, "denoise", 40, 40)}), 0);
  // Its latent decoded: not counted yet.
  CHECK(p.read(reports(Json::array()), 1).total == 0);
  std::uint64_t id = 2;
  double t = 2, last = 0;
  auto see = [&](const vp::JobPhase& r) {
    CHECK(r.phase == kPhaseEnlarge && r.total == 40);
    CHECK(r.estimate >= last && r.estimate < 1.0);
    last = r.estimate;
    return r;
  };
  for (std::uint64_t f = 0; f < 10; ++f, ++id) {
    for (std::uint64_t tile = 0; tile <= 4; ++tile, t += 0.1) {
      // The tap is a poll behind: the frame before not counted at first.
      p.set_frames_done(tile == 0 && f > 0 ? f - 1 : f);
      const auto r = see(p.read(
          reports({report(id, "esrgan upscale", tile, 4)}), t));
      CHECK(r.done <= f * 4 + tile);
      CHECK(tile == 0 || r.done == std::min<std::uint64_t>(f * 4 + tile, 39));
    }
    // Between two frames, nothing live: the count stands.
    see(p.read(reports(Json::array()), t += 0.1));
  }
  // All through: on its way back to a latent, then the refine.
  p.set_frames_done(10);
  const auto done = p.read(reports(Json::array()), t + 1);
  CHECK(done.phase == kPhaseEnlarge && done.total == 0);
  CHECK(p.read(reports({report(id, "denoise", 2, 50)}), t + 2).phase ==
        kPhaseRegenerate);

  // Frames quicker than the poll, their reports never seen: the tap's
  // count alone; RelayVSR's one report, with no total of its own.
  vp::JobProgress q(/*after=*/0, /*download=*/false);
  q.set_regenerate(/*drafted=*/true);
  q.set_frames(10);
  q.read(reports({report(1, "denoise", 40, 40)}), 0);
  q.read(reports({report(2, "relayvsr upscale", 0, 0)}), 1);
  q.set_frames_done(7);
  const auto r = q.read(reports({report(2, "relayvsr upscale", 7, 0)}), 2);
  CHECK(r.phase == kPhaseEnlarge && r.done == 7 && r.total == 10);
}

// A clip REFINED IN ITS OWN DENOISE (MAGI-2's 1080p refiner): one
// denoise report counts the preview's 20 steps and the refine's 5 on a
// step's 40 units -- 1000 in all once vpipe has said it (800 before, the
// preview's alone). The preview's share is Generating to its own end, the
// refine's Refining from 0; the decode after it, counted, is decoding.
TEST(engine_progress, a_preview_and_its_refine_are_counted_apart)
{
  vp::JobProgress p(/*after=*/0, /*download=*/false);
  p.set_refine(/*preview=*/20, /*refine=*/5);
  // The first step, the total the preview's alone: the preview's.
  vp::JobPhase a = p.read(reports({report(1, "denoise", 20, 800)}), 0);
  CHECK(a.phase == kPhaseDenoise && a.done == 20 && a.total == 800);
  vp::JobPhase b = p.read(reports({report(1, "denoise", 400, 1000)}), 1);
  CHECK(b.phase == kPhaseDenoise && b.done == 400 && b.total == 800);
  vp::JobPhase c = p.read(reports({report(1, "denoise", 800, 1000)}), 2);
  CHECK(c.phase == kPhaseRefine && c.done == 0 && c.total == 200);
  vp::JobPhase d = p.read(reports({report(1, "denoise", 950, 1000)}), 3);
  CHECK(d.phase == kPhaseRefine && d.done == 150 && d.total == 200);
  // Each part's steps of its own, never the 25 of both; the refine's
  // beside the preview's, from the first count.
  CHECK(a.step == 0 && a.steps == 20 && a.refine_steps == 5);
  CHECK(b.step == 10 && b.steps == 20 && b.refine_steps == 5);
  CHECK(c.step == 0 && c.steps == 5 && c.refine_steps == 5);
  CHECK(d.step == 3 && d.steps == 5);
  CHECK(jget(d.data(), "steps", 0) == 5 && jget(d.data(), "step", 0) == 3);
  vp::JobPhase e = p.read(reports({report(1, "denoise", 1000, 1000),
                                   report(2, "vae decode", 3, 12)}),
                          4);
  CHECK(e.phase == kPhaseDecode && e.done == 3 && e.total == 12);
  CHECK(p.read(reports(Json::array()), 5).phase == kPhaseFinish);
  // Not refined: the whole count the denoise's.
  vp::JobProgress plain(/*after=*/0, /*download=*/false);
  CHECK(plain.read(reports({report(1, "denoise", 900, 1000)}), 0).phase ==
        kPhaseDenoise);
}

// A song (generate-audio) reports its three passes under one name:
// planning the score and writing the song uncounted, with how far each
// has got in its detail; then the flow matching, counted -- a denoise;
// then the decoder's sound.
TEST(engine_progress, a_song_s_passes)
{
  vp::JobProgress p(/*after=*/0, /*download=*/false);
  auto song = [](std::uint64_t done, std::uint64_t total,
                 const std::string& detail) {
    Json r = report(1, "song", done, total);
    r["detail"] = detail;
    return reports({r});
  };
  vp::JobPhase plan = p.read(song(0, 0, "planning score: 412 tokens"), 0);
  CHECK(plan.phase == kPhaseScore);
  CHECK(plan.made == 412);
  CHECK(plan.data()["made"] == 412.0);
  CHECK(plan.fraction() == -1.0f);
  vp::JobPhase sung = p.read(song(0, 0, "writing the song: 42.3 s"), 1);
  CHECK(sung.phase == kPhaseSong);
  CHECK(std::abs(sung.made - 42.3) < 1e-9);
  CHECK(!sung.same(p.read(song(0, 0, "writing the song: 42.4 s"), 1)));
  vp::JobPhase flow = p.read(song(8, 32, "synthesizing"), 2);
  CHECK(flow.phase == kPhaseDenoise);
  CHECK(flow.made == -1);
  CHECK(!flow.data().contains("made"));
  CHECK(flow.fraction() == 0.25f);
  CHECK(p.read(reports({report(2, "audio vae decode", 1, 3)}), 3).phase ==
        kPhaseSound);
  // Past the flow matching, nothing live: finishing.
  CHECK(p.read(reports(Json::array()), 4).phase == kPhaseFinish);
}

// A COMPRESSED copy is made in passes -- a pipeline's DiT, then its
// text encoder -- each with its quantizer's report: counted as one, the
// passes before done, what comes before a quantizer in its pass (its
// components copied, a calibration) counting nothing.
TEST(engine_progress, a_compress_s_passes)
{
  vp::JobProgress p(0, false, false, false, 0, /*passes=*/2);
  vp::JobPhase copy =
      p.read(reports({report(1, "copy components", 3, 9)}), 0);
  CHECK(copy.phase == kPhaseWork);
  CHECK(copy.pass == 1 && copy.passes == 2);
  CHECK(copy.estimate == 0);
  vp::JobPhase q1 = p.read(reports({report(1, "copy components", 9, 9),
                                    report(2, "quantize", 50, 100)}), 1);
  CHECK(q1.phase == kPhaseQuantize && q1.pass == 1);
  CHECK(std::abs(q1.estimate - 0.25) < 1e-9);
  vp::JobPhase c2 = p.read(reports({report(2, "quantize", 100, 100),
                                    report(3, "copy components", 1, 9)}), 2);
  CHECK(c2.pass == 2 && std::abs(c2.estimate - 0.5) < 1e-9);
  CHECK(p.read(reports({report(4, "calibrate", 2, 8)}), 3).phase ==
        kPhaseCalibrate);
  vp::JobPhase q2 = p.read(reports({report(5, "quantize", 25, 100)}), 4);
  CHECK(q2.pass == 2 && std::abs(q2.estimate - 0.625) < 1e-9);
  CHECK(q2.data()["passes"] == 2 && q2.data()["pass"] == 2);
  // One pass (a quantized variant): its own count, no passes.
  vp::JobProgress one(0, false);
  vp::JobPhase q = one.read(reports({report(1, "quantize", 30, 100)}), 0);
  CHECK(q.phase == kPhaseQuantize && q.passes == 0);
  CHECK(q.fraction() == 0.3f);
  CHECK(!q.data().contains("passes"));
}

// Between counts the phase moves on its own, at the recent pace: in step
// with it, slowing short of the next count, never past it, and never
// backwards when the count arrives.
TEST(engine_progress, estimate_between_counts)
{
  vp::JobProgress p(0, false);
  auto at = [&](std::uint64_t done, double t) {
    return p.read(reports({report(1, "denoise", done, 300)}), t);
  };
  // One count: no pace yet, the estimate is the count.
  vp::JobPhase a = at(10, 0);
  CHECK(a.estimate == 10.0 / 300);
  CHECK(a.rate == 0);
  // One unit in 20 s: a minute per percent.
  vp::JobPhase b = at(11, 20);
  CHECK(b.rate > 0);
  CHECK(std::abs(b.rate * 20 * 300 - 1) < 1e-9);
  // Half-way into the next unit at that pace.
  vp::JobPhase c = at(11, 30);
  CHECK(std::abs(c.estimate * 300 - 11.5) < 1e-9);
  // Every second it has moved, and it never reaches the next count.
  double last = c.estimate;
  for (double t = 31; t <= 120; t += 1) {
    const double e = at(11, t).estimate;
    CHECK(e > last);
    CHECK(e < 12.0 / 300);
    last = e;
  }
  // The count arrives: at or past the estimate.
  vp::JobPhase d = at(12, 121);
  CHECK(d.estimate >= last);
  CHECK(d.estimate == 12.0 / 300);
  // Uncounted, and finished: no estimate to make.
  CHECK(p.read(reports({report(2, "vae decode", 0, 0)}), 122).estimate ==
        -1);
  CHECK(at(300, 130).estimate == 1.0);
}

// An extension's backend (DESIGN §8a): one this vpipe would refuse -- an
// ABI outside its window, a feature it lacks -- is kept out of the
// session and named; one vpipe does not load is found out by the stage
// it should have registered. Neither takes the engine down.
TEST(vpipe_plugin, extension_backends_are_checked)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  Json d;
  CHECK(vp::backend_refusal(1, {}, &d) == "abi");
  const int abi = jget(d, "current", 0);
  CHECK(abi >= 8);
  CHECK(vp::backend_refusal(abi + 1, {}, &d) == "abi");
  CHECK(vp::backend_refusal(abi, {"no-such-feature/1"}, &d) == "feature");
  CHECK(jget<std::string>(d, "feature", "") == "no-such-feature/1");
  CHECK(vp::backend_refusal(abi, {"stage-commands/1"}, &d).empty());

  const auto dir = test::temp_dir("backends");
  std::ofstream(dir / "broken.so") << "not a plugin";
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  cfg.backends = {
    {"com.acme.old", dir / "broken.so", 1, {}, {"acme-old"}},
    {"com.acme.broken", dir / "broken.so", abi, {}, {"acme-generate"}}};
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  const Json b = e->backends();
  REQUIRE(b.size() == 2);
  CHECK(jget<std::string>(b[0], "state", "") == "refused");
  CHECK(jget<std::string>(b[0], "why", "") == "abi");
  CHECK(jget<std::string>(b[1], "state", "") == "not-loaded");
  CHECK(jget<std::string>(b[1], "why", "") == "stage");
  CHECK(jget<std::string>(b[1]["args"], "stage", "") == "acme-generate");
  e->shutdown();
}

// A download vpipe refuses fails with vpipe's words. A fetch writes no
// file to look for, and the refusal reaches only the log: MiniMax-H3's,
// its repo named without saying which of its models, ended in a
// millisecond as a download FINISHED -- Capabilities said nothing.
TEST(vpipe_plugin, a_refused_download_fails_in_words)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("refused-fetch");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(kOpFetchModel);
  spec.params = {{"hf_path", "MiniMaxAI/MiniMax-H3"},
                 {"base_path", (dir / "models").string()}};
  std::mutex mu;
  std::condition_variable cv;
  std::optional<JobEvent> end;
  REQUIRE_OK(e->submit(spec, [&](const JobEvent& ev) {
    if (ev.kind == JobEventKind::Finished ||
        ev.kind == JobEventKind::Failed ||
        ev.kind == JobEventKind::Cancelled) {
      std::lock_guard lk(mu);
      end = ev;
      cv.notify_all();
    }
  }));
  {
    std::unique_lock lk(mu);
    REQUIRE(cv.wait_for(lk, std::chrono::seconds(60),
                        [&] { return end.has_value(); }));
  }
  CHECK(end->kind == JobEventKind::Failed);
  // Its several models (the partitions, their pieces, the text encoder,
  // the tokenizer alone: a count that grows with vpipe's catalogue).
  CHECK(end->text.find("publishes ") != std::string::npos);
  CHECK(end->text.find(" models and model_path cannot say which") !=
        std::string::npos);
  CHECK(end->text.find('\n') == std::string::npos);
  CHECK(!fs::exists(dir / "models" / "MiniMaxAI"));
  e->shutdown();
}

// A still exported as a PDF runs in the export lane with no graph
// (media::write_pdf): started, a page counted as each is drawn, the file
// handed over -- one PDF of the document's pages.
namespace {

// A file's URL for Core Graphics and ImageIO, released with the
// expression it is made in.
struct CfUrl {
  CFURLRef url;
  explicit CfUrl(const fs::path& p)
      : url(CFURLCreateFromFileSystemRepresentation(
            nullptr, reinterpret_cast<const UInt8*>(p.c_str()),
            static_cast<CFIndex>(std::strlen(p.c_str())), false))
  {
  }
  ~CfUrl() { CFRelease(url); }
  CfUrl(const CfUrl&) = delete;
  CfUrl& operator=(const CfUrl&) = delete;
  operator CFURLRef() const { return url; }
};

CfUrl
cf_url(const fs::path& p)
{
  return CfUrl(p);
}

}  // namespace

TEST(vpipe_plugin, a_pdf_export_is_written_in_the_export_lane)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("pdf-export");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  media::PdfLayer words;
  words.kind = media::PdfLayer::Kind::Markup;
  words.size = {300, 200};
  words.objects = Json::array({{{"id", "t"}, {"kind", "text"},
                                {"box", true}, {"x0", 10}, {"y0", 10},
                                {"x1", 290}, {"y1", 60}, {"text", "Page"},
                                {"stroke", {0, 0, 0, 1}},
                                {"font", {{"family", "Helvetica"},
                                          {"size", 32}}}}});
  media::PdfLayer page;
  page.kind = media::PdfLayer::Kind::Stack;
  page.layers = {words};
  media::PdfDocument doc;
  doc.title = "Two pages";
  doc.pages = {page, page};
  JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(kOpExportMedia);
  spec.params = {{"format", "pdf"}, {"pdf", media::to_json(doc)}};
  spec.output_dir = dir / "out";
  std::mutex mu;
  std::condition_variable cv;
  std::vector<JobEvent> events;
  bool ended = false;
  REQUIRE_OK(e->submit(spec, [&](const JobEvent& ev) {
    std::lock_guard lk(mu);
    events.push_back(ev);
    ended = ended || ev.terminal();
    cv.notify_all();
  }));
  {
    std::unique_lock lk(mu);
    REQUIRE(cv.wait_for(lk, std::chrono::seconds(60), [&] { return ended; }));
  }
  REQUIRE(!events.empty());
  CHECK(events.front().kind == JobEventKind::Started);
  CHECK(events.back().kind == JobEventKind::Finished);
  int pages = 0;
  fs::path out;
  for (const auto& ev : events) {
    if (ev.kind == JobEventKind::Progress) {
      CHECK(ev.steps == 2);
      pages = ev.step;
    }
    if (ev.kind == JobEventKind::Output) {
      out = ev.output;
    }
  }
  CHECK(pages == 2);
  REQUIRE(fs::exists(out));
  CHECK(out.extension() == ".pdf");
  std::ifstream f(out, std::ios::binary);
  std::string head(5, '\0');
  f.read(head.data(), 5);
  CHECK(head == "%PDF-");
  // Its Creator names who wrote it: Valtz's build, vpipe's own line.
  {
    CGPDFDocumentRef pdf = CGPDFDocumentCreateWithURL(cf_url(out));
    REQUIRE(pdf != nullptr);
    CGPDFStringRef creator = nullptr;
    CHECK(CGPDFDictionaryGetString(CGPDFDocumentGetInfo(pdf), "Creator",
                                   &creator));
    std::string s;
    if (creator) {
      if (CFStringRef t = CGPDFStringCopyTextString(creator)) {
        char buf[256] = {};
        CFStringGetCString(t, buf, sizeof buf, kCFStringEncodingUTF8);
        s = buf;
        CFRelease(t);
      }
    }
    CHECK(s.starts_with("Valtz ") && s.find(" build ") != std::string::npos);
    CHECK(s.find("(Vpipe ") != std::string::npos);
    CGPDFDocumentRelease(pdf);
  }
  e->shutdown();
}

// An EXPORT names its writer (DESIGN §7 Export, media/stamp.h) though no
// model made it: a photo's export through vpipe's load-image and
// save-image says Valtz's build and vpipe's in its Software -- not the
// camera's firmware it was imported with.
// An export whose WRITER fails mid-file -- H.264 at a level too small
// for its frame, which the controller refuses (engine::
// h264_level_problem) but the engine is handed here -- ENDS, failed with
// the encoder's words, by either feed: a timeline drawn by Valtz frame
// by frame into a valtz-source, and a clip vpipe reads itself. Both hung
// for good (2026-11-05): the failed writer's input held its producer
// (vpipe now lets it go: OportBuffer::leave_cursor), and the feeder
// waited on a source nothing read, Stop with it (SourceWriter's
// keep_going).
TEST(vpipe_plugin, an_export_whose_writer_fails_ends_and_says_why)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("export-writer-fails");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  // A picture, drawn on a 2560 x 1440 timeline of 24 frames.
  const fs::path png = dir / "grey.png";
  {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(
        nullptr, 64, 36, 8, 0, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGContextSetRGBFillColor(c, 0.5, 0.5, 0.5, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 64, 36));
    CGImageRef img = CGBitmapContextCreateImage(c);
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(
        cf_url(png), CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(d, img, nullptr);
    REQUIRE(CGImageDestinationFinalize(d));
    CFRelease(d);
    CGImageRelease(img);
    CGContextRelease(c);
    CGColorSpaceRelease(cs);
  }
  media::MovieStack stack;
  stack.canvas.frame_w = 2560;
  stack.canvas.frame_h = 1440;
  stack.frames = 24;
  media::MovieLayer pic;
  pic.file = png;
  stack.layers.push_back(pic);
  // And the same as a clip of its own.
  const fs::path clip = dir / "big.mov";
  REQUIRE_OK(media::encode_movie_stack(stack, {24, 1}, {2560, 1440}, {},
                                       clip));
  auto clip_info = media::probe_file(clip);
  REQUIRE_OK(clip_info);
  VideoEncoding enc;
  enc.profile = "main";
  enc.level = "4.1";
  REQUIRE(!h264_level_problem(enc.level, 2560, 1440).empty());
  auto run = [&](JobSpec spec) {
    spec.id = JobId::make();
    spec.op = std::string(kOpExportMedia);
    spec.output_dir = dir / "out";
    spec.params["format"] = "h264";
    spec.params["video"] = to_json(enc);
    std::mutex mu;
    std::condition_variable cv;
    JobEvent end;
    bool ended = false;
    REQUIRE_OK(e->submit(spec, [&](const JobEvent& ev) {
      std::lock_guard lk(mu);
      if (ev.terminal() && !ended) {
        end = ev;
        ended = true;
        cv.notify_all();
      }
    }));
    std::unique_lock lk(mu);
    cv.wait_for(lk, std::chrono::seconds(60), [&] { return ended; });
    REQUIRE(ended);
    CHECK(end.kind == JobEventKind::Failed);
    CHECK(end.text.find("refused a frame") != std::string::npos);
    CHECK(end.text.find("level 4.1") != std::string::npos);
    CHECK(end.text.find("2560x1440") != std::string::npos);
  };
  {
    JobSpec spec;
    spec.params = {{"stack", media::to_json(stack)},
                   {"composition", true},
                   {"frames", 24},
                   {"width", 2560},
                   {"height", 1440}};
    run(std::move(spec));
  }
  {
    JobSpec spec;
    spec.inputs.push_back({"source", clip, {}, *clip_info});
    run(std::move(spec));
  }
}

TEST(vpipe_plugin, an_export_names_its_writer)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("export-stamp");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  CHECK(e->software().starts_with("Vpipe "));
  // A camera's picture: Make and Software its own.
  const fs::path photo = dir / "photo.jpg";
  {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(
        nullptr, 64, 48, 8, 0, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGContextSetRGBFillColor(c, 0.2, 0.5, 0.8, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 64, 48));
    CGImageRef img = CGBitmapContextCreateImage(c);
    const void* tk[] = {kCGImagePropertyTIFFMake,
                        kCGImagePropertyTIFFSoftware};
    const void* tv[] = {CFSTR("Canon"), CFSTR("Firmware 1.3")};
    CFDictionaryRef tiff = CFDictionaryCreate(
        nullptr, tk, tv, 2, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    const void* pk[] = {kCGImagePropertyTIFFDictionary};
    const void* pv[] = {tiff};
    CFDictionaryRef props = CFDictionaryCreate(
        nullptr, pk, pv, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(
        cf_url(photo), CFSTR("public.jpeg"), 1, nullptr);
    CGImageDestinationAddImage(d, img, props);
    REQUIRE(CGImageDestinationFinalize(d));
    CFRelease(d);
    CFRelease(props);
    CFRelease(tiff);
    CGImageRelease(img);
    CGContextRelease(c);
    CGColorSpaceRelease(cs);
  }
  CHECK(jget<std::string>(media::exif_fields(photo), "Software", "") ==
        "Firmware 1.3");
  auto info = media::probe_file(photo);
  REQUIRE_OK(info);
  for (const char* format : {"png16", "jpeg", "tiff"}) {
    JobSpec spec;
    spec.id = JobId::make();
    spec.op = std::string(kOpExportMedia);
    spec.params = {{"format", format}};
    spec.output_dir = dir / "out";
    spec.inputs.push_back({"source", photo, {}, *info});
    std::mutex mu;
    std::condition_variable cv;
    fs::path out;
    bool ended = false, finished = false;
    REQUIRE_OK(e->submit(spec, [&](const JobEvent& ev) {
      std::lock_guard lk(mu);
      if (ev.kind == JobEventKind::Output) {
        out = ev.output;
      }
      finished = finished || ev.kind == JobEventKind::Finished;
      ended = ended || ev.terminal();
      cv.notify_all();
    }));
    {
      std::unique_lock lk(mu);
      REQUIRE(cv.wait_for(lk, std::chrono::seconds(60),
                          [&] { return ended; }));
    }
    REQUIRE(finished);
    REQUIRE(fs::exists(out));
    const auto sw = jget<std::string>(media::exif_fields(out), "Software",
                                      "");
    CHECK(sw == software_stamp(e->software()));
    CHECK(sw.find(" build ") != std::string::npos);
    // The camera's own fields go with it.
    CHECK(jget<std::string>(media::exif_fields(out), "Make", "") ==
          "Canon");
  }

  // A GENERATED picture as vpipe writes one: its Software in the PNG's
  // text, no EXIF. Exported, it names the model the controller found it
  // made with ("made_with") -- or none, whatever it says itself -- where
  // ImageIO reads it as TIFF's Software (Preview's TIFF tab, Spotlight's
  // Creator): a JPEG had XMP alone, a PNG an EXIF block ImageIO skipped.
  const fs::path made = dir / "made.png";
  {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(
        nullptr, 64, 48, 8, 0, cs,
        static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast));
    CGContextSetRGBFillColor(c, 0.8, 0.4, 0.1, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 64, 48));
    CGImageRef img = CGBitmapContextCreateImage(c);
    const void* tk[] = {kCGImagePropertyPNGSoftware};
    const void* tv[] = {CFSTR("Valtz 0.1.0 (Vpipe 0.1 t with Krea 2)")};
    CFDictionaryRef png = CFDictionaryCreate(
        nullptr, tk, tv, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    const void* pk[] = {kCGImagePropertyPNGDictionary};
    const void* pv[] = {png};
    CFDictionaryRef props = CFDictionaryCreate(
        nullptr, pk, pv, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(
        cf_url(made), CFSTR("public.png"), 1, nullptr);
    CGImageDestinationAddImage(d, img, props);
    REQUIRE(CGImageDestinationFinalize(d));
    CFRelease(d);
    CFRelease(props);
    CFRelease(png);
    CGImageRelease(img);
    CGContextRelease(c);
    CGColorSpaceRelease(cs);
  }
  auto made_info = media::probe_file(made);
  REQUIRE_OK(made_info);
  auto tiff_software = [](const fs::path& f) {
    std::string out;
    CGImageSourceRef s = CGImageSourceCreateWithURL(cf_url(f), nullptr);
    if (!s) {
      return out;
    }
    CFDictionaryRef p = CGImageSourceCopyPropertiesAtIndex(s, 0, nullptr);
    if (p) {
      auto t = static_cast<CFDictionaryRef>(
          CFDictionaryGetValue(p, kCGImagePropertyTIFFDictionary));
      auto v = t ? static_cast<CFStringRef>(CFDictionaryGetValue(
                       t, kCGImagePropertyTIFFSoftware))
                 : nullptr;
      char buf[512] = {};
      if (v && CFStringGetCString(v, buf, sizeof buf,
                                  kCFStringEncodingUTF8)) {
        out = buf;
      }
      CFRelease(p);
    }
    CFRelease(s);
    return out;
  };
  for (const char* format : {"png", "jpeg", "tiff"}) {
    for (const char* model : {"Krea 2", ""}) {
      JobSpec spec;
      spec.id = JobId::make();
      spec.op = std::string(kOpExportMedia);
      spec.params = {{"format", format}, {"made_with", model}};
      spec.output_dir = dir / "out";
      spec.inputs.push_back({"source", made, {}, *made_info});
      std::mutex mu;
      std::condition_variable cv;
      fs::path out;
      bool ended = false, finished = false;
      REQUIRE_OK(e->submit(spec, [&](const JobEvent& ev) {
        std::lock_guard lk(mu);
        if (ev.kind == JobEventKind::Output) {
          out = ev.output;
        }
        finished = finished || ev.kind == JobEventKind::Finished;
        ended = ended || ev.terminal();
        cv.notify_all();
      }));
      {
        std::unique_lock lk(mu);
        REQUIRE(cv.wait_for(lk, std::chrono::seconds(60),
                            [&] { return ended; }));
      }
      REQUIRE(finished);
      REQUIRE(fs::exists(out));
      CHECK(tiff_software(out) ==
            media::with_model(software_stamp(e->software()), model));
    }
  }
  e->shutdown();
}

// The wired limit (Engine::set_wired_limit_mb, DESIGN §15 0zzc) is
// vpipe's wired pool: the one chosen in force from the engine's start,
// before any graph; changed with nothing running, at once -- lowered too;
// 0 vpipe's own again, which is what it read as Automatic.
TEST(vpipe_plugin, the_wired_limit_is_vpipes_wired_pool)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("wired-limit");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  cfg.wired_limit_mb = 3072;
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  Json w = e->wired_limit();
  const auto own = jget<std::uint64_t>(w, "auto_mb", 0);
  REQUIRE(own > 3072);
  CHECK(jget<std::uint64_t>(w, "asked_mb", 0) == 3072);
  CHECK(jget<std::uint64_t>(w, "limit_mb", 0) == 3072);
  CHECK(!jget(w, "pending", true));
  e->set_wired_limit_mb(4096);
  CHECK(jget<std::uint64_t>(e->wired_limit(), "limit_mb", 0) == 4096);
  e->set_wired_limit_mb(2048);
  w = e->wired_limit();
  CHECK(jget<std::uint64_t>(w, "limit_mb", 0) == 2048);
  CHECK(!jget(w, "pending", true));
  e->set_wired_limit_mb(0);
  CHECK(jget<std::uint64_t>(e->wired_limit(), "limit_mb", 0) == own);
  e->shutdown();
  CHECK(e->wired_limit().empty());
}

// The FLOP/s meter as the status bar reads it (Engine::throughput): the
// GPU's and the ANE's arithmetic over the two seconds their credits
// reach; a unit idle past the hold reads zero; the peak is the highest
// two seconds of the two together -- one nobody read at the time too.
// The meter is the process's: the credits made here are what a model's
// blocks credit as they retire.
// What the engine says it splits (DESIGN §11c): each picture family its
// vpipe splits, and -- where its rank reads a band floor -- "<family>-
// bands", which a picture split's plan sends the floor to alone.
TEST(vpipe_plugin, the_engine_says_which_picture_families_band)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  const auto dir = test::temp_dir("split-families");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  if (!e->splits_dit()) {
    SKIP("this vpipe splits no DiT");
  }
  const auto fams = e->split_families();
  auto has = [&](const std::string& f) {
    return std::ranges::find(fams, f) != fams.end();
  };
  // Never a floor without its family.
  for (const auto& f : fams) {
    if (f.ends_with("-bands")) {
      CHECK(has(f.substr(0, f.size() - 6)));
    }
  }
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_KREA2
  CHECK(has("krea2") && has("krea2-bands"));
  CHECK(has("moss-image") && has("moss-image-bands"));
  CHECK(has("z-image") && has("z-image-bands"));
  CHECK(has("fibo2") && has("fibo2-bands"));
#endif
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FLUX3_2
  CHECK(has("flux3-bands") && has("qwen-image-21-bands"));
#endif
  // MAGI-2-preview's rank (tensor-parallel-magi2/1): no floor of its own.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_MAGI2
  CHECK(has("magi2") && !has("magi2-bands"));
#endif
  // An H3 rank that bands a prompt longer than its band (`prompt_bands`).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_PROMPT_BANDS
  CHECK(has("h3-long-prompts"));
#endif
  // ...and one that binds pi-H3's adapter on its share of the pruned DiT
  // (tensor-parallel-pi-h3/1): a split under pi-H3 asks both Macs for it.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_PI_H3
  CHECK(has("h3-pi"));
#endif
  // ...and a rank of HyperFlow H3 Flash, its low-rank pairs cut to the
  // share (tensor-parallel-flash/1).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_FLASH
  CHECK(has("h3-flash"));
#endif
  // ...and one that masks its heads by a video token attention map
  // (tensor-parallel-video-attention/1): a clip in chunks asks both Macs.
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_VIDEO_ATTENTION
  CHECK(has("h3-video-attention") == e->video_attention());
#else
  CHECK(!has("h3-video-attention"));
#endif
  // ...and one that runs Spark-Attn on its share's heads
  // (tensor-parallel-spark-attn/1).
#ifdef VPIPE_FEATURE_TENSOR_PARALLEL_SPARK_ATTN
  CHECK(has("h3-spark"));
#else
  CHECK(!has("h3-spark"));
#endif
}

TEST(vpipe_plugin, throughput_is_the_meter_read)
{
  if (!plugin_present()) {
    SKIP("valtz-vpipe.so not found");
  }
  namespace pf = vpipe::perf_flops;
  REQUIRE(pf::available());
  const auto dir = test::temp_dir("flops");
  EngineConfig cfg;
  cfg.state_dir = dir / "engine";
  cfg.temp_dir = dir / "tmp";
  cfg.log_level = "error";
  auto e = make_vpipe_engine(cfg);
  REQUIRE(e && e->available());
  constexpr std::uint64_t kS = 1'000'000'000;
  constexpr double kT = 1e12;
  // Twenty seconds ago, for six: 20 TFLOP/s on the GPU, 5 on the ANE.
  std::uint64_t now = pf::now_ns();
  pf::credit(pf::kGpu, (std::uint64_t)(120 * kT), now - 20 * kS,
             now - 14 * kS);
  pf::credit(pf::kAne, (std::uint64_t)(30 * kT), now - 20 * kS,
             now - 14 * kS);
  Json t = e->throughput();
  CHECK(jget(t, "gpu_tflops", -1.0) == 0);
  CHECK(jget(t, "ane_tflops", -1.0) == 0);
  CHECK(jget(t, "peak_tflops", 0.0) >= 25 - 1e-3);
  const double peak = jget(t, "peak_tflops", 0.0);
  // Now: 12 TFLOP in the GPU's last second, 2 on the ANE -- over the
  // two-second window, 6 and 1.
  now = pf::now_ns();
  pf::credit(pf::kGpu, (std::uint64_t)(12 * kT), now - 3 * kS / 2,
             now - kS / 2);
  pf::credit(pf::kAne, (std::uint64_t)(2 * kT), now - 3 * kS / 2,
             now - kS / 2);
  t = e->throughput();
  CHECK(std::abs(jget(t, "gpu_tflops", 0.0) - 6) < 0.01);
  CHECK(std::abs(jget(t, "ane_tflops", 0.0) - 1) < 0.01);
  CHECK(jget(t, "peak_tflops", 0.0) == peak);
  e->shutdown();
}

// The reading stands while a job's blocks retire further apart than three
// seconds (flops-hold.h: a 2K refine of 362 frames read 0 for three
// seconds of every eight, its GPUs busy) -- the longest of the last gaps
// and a quarter, at most a minute -- and three seconds with no job.
TEST(vpipe_plugin, the_meters_hold_follows_a_jobs_blocks)
{
  using valtz::engine::FlopsHold;
  constexpr std::uint64_t kS = 1'000'000'000;
  FlopsHold h;
  CHECK(h.hold(true) == 3 * kS);
  CHECK(h.hold(false) == 3 * kS);
  // Small blocks, a second apart: three seconds still.
  for (std::uint64_t t = 100; t <= 104; ++t) {
    h.note(t * kS);
  }
  CHECK(h.hold(true) == 3 * kS);
  // The same end read again is no gap.
  h.note(104 * kS);
  CHECK(h.hold(true) == 3 * kS);
  // Blocks eight seconds apart: ten, while running; three without.
  h.note(112 * kS);
  CHECK(h.hold(true) == 10 * kS);
  CHECK(h.hold(false) == 3 * kS);
  // The longest of the last four gaps holds until it is pushed out.
  for (std::uint64_t t = 113; t <= 115; ++t) {
    h.note(t * kS);
  }
  CHECK(h.hold(true) == 10 * kS);
  h.note(116 * kS);
  CHECK(h.hold(true) == 3 * kS);
  // Never past a minute; an older end is ignored.
  h.note(416 * kS);
  CHECK(h.hold(true) == 60 * kS);
  h.note(200 * kS);
  CHECK(h.hold(true) == 60 * kS);
}

// valtz-tap (exchange.h): the frames going by are counted -- a [F, C, H,
// W] beat is F, any other tensor one -- `wait` replies once a count is
// reached (it waits; the beats do not) or at the end of the stream, and
// past `max_frames` the stream is cut: how the engine feeds an upscaler a
// group at a time (DESIGN §4f).
TEST(vpipe_plugin, tap_counts_waits_and_cuts)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-tap"));
  REQUIRE(ts.s);
  const Json g = {
    {"id", "tap"},
    {"stages", Json::array({
      {{"id", "src"}, {"type", ex::kSourceType},
       {"iports", Json::array()}, {"config", Json::object()}},
      {{"id", "tap"}, {"type", ex::kTapType},
       {"iports", Json::array({{{"src", "src"}, {"oport", 0}}})},
       {"config", {{ex::kTapMaxFrames, 5}}}},
      {{"id", "sink"}, {"type", ex::kSinkType},
       {"iports", Json::array({{{"src", "tap"}, {"oport", 0}}})},
       {"config", {{ex::kSinkPolicy, ex::kSinkPolicyQueue},
                   {ex::kSinkDepth, 16}}}},
    })},
    {"subpipelines", Json::array()},
  };
  vpipe::PipelineHandle h = ts.s->load_pipeline(g.dump());
  REQUIRE(h);
  REQUIRE(ts.s->launch_pipeline(h).code == 0);
  Collected got;
  vp::SinkReader reader(h.stage("sink"), got.fn());
  vp::SourceWriter src(h.stage("src"));
  Unloader unload{ts, h};

  // A wait sent before anything is fed is answered once it is.
  Result<vp::TapCount> early = make_error(Code::Internal, "not run");
  std::thread waiter([&] { early = vp::tap_wait(h.stage("tap"), 2); });
  for (int i = 0; i < 3; ++i) {
    auto l = src.lease(Tensor::DType::U8, {3, 2, 2});
    REQUIRE_OK(l);
    l->commit();
  }
  waiter.join();
  REQUIRE_OK(early);
  CHECK(early->passed >= 2);
  CHECK(!early->eos);
  auto three = vp::tap_wait(h.stage("tap"), 3);
  REQUIRE_OK(three);
  CHECK(three->passed == 3);

  // A stack of four frames counts four; under the cut, it passes whole.
  auto stack = src.lease(Tensor::DType::U8, {4, 3, 2, 2});
  REQUIRE_OK(stack);
  stack->commit();
  // Past the cut: dropped.
  auto extra = src.lease(Tensor::DType::U8, {3, 2, 2});
  REQUIRE_OK(extra);
  extra->commit();
  REQUIRE_OK(src.finish());
  // More than will ever pass: answered at the end, eos.
  auto end = vp::tap_wait(h.stage("tap"), 100, [] { return true; });
  if (end.ok()) {
    CHECK(end->eos);
    CHECK(end->passed == 7);
    CHECK(end->cut == 1);
  }
  REQUIRE(ts.s->wait_pipelines(10000).code == 0);
  reader.join();
  CHECK(reader.reached_eos());
  REQUIRE(got.beats.size() == 4);
  REQUIRE(got.beats[3].tensor);
  CHECK(got.beats[3].tensor->shape ==
        (std::vector<std::int64_t>{4, 3, 2, 2}));
  unload.release();
  ts.s->unload_pipeline(h);
}

// An upscale's progress (DESIGN §4f) is its frames written, once they
// begin: each group's own denoise shows only before the first is out.
// SeedVR2 restores a clip a CHUNK at a time: its writer's count moves
// only as a chunk's frames come out, minutes apart on a big frame. While
// a chunk's step goes -- its frames read, its blocks restoring it, its
// frames decoded -- that step is followed, its frames "of" the clip's;
// between them, the writer's count.
TEST(engine_progress, a_seedvr2_chunks_steps_are_followed)
{
  vp::JobProgress u(/*after=*/0, /*download=*/false, /*exporting=*/false,
                    /*restoring=*/true);
  u.set_clip_frames(774);
  auto step = [](std::uint64_t id, const char* desc, std::uint64_t done,
                 std::uint64_t total, const char* frames) {
    Json r = report(id, desc, done, total);
    r["detail"] = frames;
    return r;
  };
  const Json out = report(1, "seedvr2 upscale", 253, 0);
  const Json writer = report(2, "save video", 253, 774);
  // Reading the second chunk's frames.
  vp::JobPhase p = u.read(reports({out, writer,
                                   step(3, "seedvr2 read", 100, 256,
                                        "frames 254-509")}), 0);
  CHECK(p.phase == kPhaseRead);
  CHECK(p.done == 100 && p.total == 256);
  CHECK(p.frame_from == 254 && p.frame_to == 509 && p.frames_of == 774);
  // Restoring it, block by block: no longer the writer's 253.
  p = u.read(reports({out, writer, step(3, "seedvr2 read", 256, 256,
                                        "frames 254-509"),
                      step(4, "seedvr2 restore", 12, 32,
                           "frames 254-509")}), 1);
  CHECK(p.phase == kPhaseRestore);
  CHECK(p.done == 12 && p.total == 32 && p.frame_to == 509);
  CHECK(jget<std::int64_t>(p.data(), "frames_of", 0) == 774);
  // Decoding its frames.
  p = u.read(reports({out, writer,
                      step(5, "seedvr2 decode", 64, 256,
                           "frames 254-509")}), 2);
  CHECK(p.phase == kPhaseDecode && p.done == 64 && p.frame_from == 254);
  // The last chunk, cut at the clip's end; then nothing going: the
  // writer's count, no frames said.
  p = u.read(reports({out, writer,
                      step(6, "seedvr2 restore", 3, 32, "frames 766-900")}),
             3);
  CHECK(p.frame_to == 774);
  p = u.read(reports({out, report(2, "save video", 509, 774)}), 4);
  CHECK(p.phase == kPhaseRestore && p.done == 509 && p.total == 774);
  CHECK(p.frames_of == 0);
  CHECK(!p.data().contains("frames_of"));
  // A picture's (no clip frames known): the step followed, no frames.
  vp::JobProgress pic(0, false);
  p = pic.read(reports({step(1, "seedvr2 restore", 5, 32, "frames 1-1")}),
               0);
  CHECK(p.phase == kPhaseRestore && p.done == 5 && p.frames_of == 0);
}

TEST(engine_progress, an_upscale_is_its_frames_restored)
{
  vp::JobProgress u(/*after=*/0, /*download=*/false, /*exporting=*/false,
                    /*restoring=*/true);
  CHECK(u.read(reports({report(1, "denoise", 12, 30)}), 0).phase ==
        kPhaseDenoise);
  const vp::JobPhase p = u.read(reports({report(1, "save video", 21, 124),
                                         report(2, "denoise", 7, 30)}), 0);
  CHECK(p.phase == kPhaseRestore);
  CHECK(p.done == 21 && p.total == 124);
  // Its writer counts a group's 21 frames at once, in pieces -- as a
  // real 72-frame run did: 4, 16, 21, 22, 42, 43, 63, 72. Estimated by
  // GROUP: no pace before two boundaries are crossed; then from the last
  // one toward the next at the last group's pace, every second, never
  // backwards (a stray piece does not restart it), never past the next
  // boundary or the total.
  vp::JobProgress g(/*after=*/0, /*download=*/false, /*exporting=*/false,
                    /*restoring=*/true, /*group=*/21);
  auto at = [&](std::uint64_t done, double t) {
    return g.read(reports({report(1, "save video", done, 72)}), t);
  };
  at(4, 0);
  at(16, 1);
  at(21, 2);                                        // a boundary crossed
  CHECK(at(22, 3).estimate == 22.0 / 72);
  CHECK(at(22, 20).estimate == 22.0 / 72);          // one: no pace yet
  at(42, 32);                                       // 30 s a group
  at(43, 33);
  CHECK(std::abs(at(43, 47).estimate * 72 - 52.5) < 1e-6);  // half-way
  double last = at(43, 47).estimate;
  for (double t = 48; t <= 61; t += 1) {
    const double e = at(43, t).estimate;
    CHECK(e > last && e < 63.0 / 72);
    last = e;
  }
  const double crossed = at(63, 62).estimate;
  CHECK(crossed >= last && crossed == 63.0 / 72);
  // The last group is 9 frames, padded whole: approached at a whole
  // group's pace, never reached.
  CHECK(std::abs(at(63, 77).estimate * 72 - 67.5) < 1e-6);
  last = crossed;
  for (double t = 63; t <= 600; t += 9) {
    const double e = at(63, t).estimate;
    CHECK(e >= last && e < 1.0);
    last = e;
  }
  CHECK(at(72, 601).estimate == 1.0);
}

namespace {

// A planar RGB frame [3, h, w]: a horizontal gradient of `a` into `b`,
// with a bright square at `x` (what moves in a shot).
std::vector<std::uint8_t>
shot_frame(int w, int h, std::array<int, 3> a, std::array<int, 3> b, int x)
{
  std::vector<std::uint8_t> f(static_cast<std::size_t>(3) * w * h);
  const std::size_t plane = static_cast<std::size_t>(w) * h;
  for (int y = 0; y < h; ++y) {
    for (int i = 0; i < w; ++i) {
      const bool square = i >= x && i < x + w / 8 && y >= h / 3 &&
                          y < h / 3 + h / 6;
      for (int c = 0; c < 3; ++c) {
        const int v = square ? 240 : a[c] + (b[c] - a[c]) * i / (w - 1);
        f[c * plane + static_cast<std::size_t>(y) * w + i] =
            static_cast<std::uint8_t>(v);
      }
    }
  }
  return f;
}

}

// The summary stage's SCENES (valtz-vpipe scene-cut.h): a change of shot
// is a cut -- even between two shots alike -- and a thing moving within a
// shot is not; a cut must stand out from what the scene has been.
TEST(vpipe_plugin, scenes_are_cut_where_the_shot_changes)
{
  using plugin::SceneCutter;
  using plugin::signature;
  const int W = 160, H = 96;
  const std::array<int, 3> warm1{90, 50, 30}, warm2{160, 110, 60};
  const std::array<int, 3> blue1{20, 40, 120}, blue2{60, 120, 200};
  SceneCutter cut;
  std::vector<int> at;
  int n = 0;
  const auto feed = [&](const std::vector<std::uint8_t>& f) {
    if (cut.next(signature(f.data(), H, W))) {
      at.push_back(n);
    }
    ++n;
  };
  // Shot A: its square crossing the frame.
  for (int i = 0; i < 6; ++i) {
    feed(shot_frame(W, H, warm1, warm2, 10 + 15 * i));
  }
  // Shot B: another place altogether.
  for (int i = 0; i < 5; ++i) {
    feed(shot_frame(W, H, blue1, blue2, 100 - 10 * i));
  }
  // Shot C: A's colours, lit otherwise -- a shot like the first.
  for (int i = 0; i < 5; ++i) {
    feed(shot_frame(W, H, warm2, warm1, 40));
  }
  CHECK(at == (std::vector<int>{6, 11}));
  CHECK(plugin::distance(signature(shot_frame(W, H, warm1, warm2, 10).data(),
                                   H, W),
                         signature(shot_frame(W, H, warm1, warm2, 10).data(),
                                   H, W)) == 0.0);
  // Restarted (a scene split for length): measured afresh, no cut.
  cut.restart();
  feed(shot_frame(W, H, warm2, warm1, 40));
  CHECK(at.size() == 2);
}

// A scene's frames FITTED as Qwen3-VL's video processor sizes a clip
// (valtz-vpipe frame-fit.h): within the budget, as they are; past it,
// each side by the square root of how far over, a multiple of 32 -- 127
// frames of 864 x 480 at 576 x 320, 64 at 832 x 448 -- the odd count
// padded to the pair; and each shrunk pixel the mean of what it covers.
TEST(vpipe_plugin, a_scenes_frames_are_fitted_as_the_processor_sizes_them)
{
  using plugin::fit_scene;
  const std::int64_t budget = 25165824;
  auto f = fit_scene(127, 480, 864, budget);
  CHECK(f.w == 576 && f.h == 320);
  f = fit_scene(64, 480, 864, budget);
  CHECK(f.w == 832 && f.h == 448);
  f = fit_scene(60, 480, 864, budget);
  CHECK(f.w == 864 && f.h == 480);
  // 61 is read as 62: over by a little.
  f = fit_scene(61, 480, 864, budget);
  CHECK(f.w < 864 && f.h < 480);
  // The odd count padded to the pair: three frames read as four, over
  // the budget -- sized to the grid (beta from the three, as the
  // processor's) -- where four exactly within it are left.
  f = fit_scene(3, 70, 70, 3 * 70 * 70 + 1);
  CHECK(f.w == 64 && f.h == 64);
  f = fit_scene(4, 70, 70, 4 * 70 * 70);
  CHECK(f.w == 70 && f.h == 70);
  f = fit_scene(127, 480, 864, 0);
  CHECK(f.w == 864 && f.h == 480);
  // Never past 32 a side, however many.
  f = fit_scene(100000, 480, 864, budget);
  CHECK(f.w == 32 && f.h == 32);

  // A 4 x 6 two-plane frame halved: each pixel its 2 x 2 block's mean;
  // a third of the way (6 -> 4 across) weighs the cells it straddles.
  std::vector<std::uint8_t> src(2 * 4 * 6);
  for (int p = 0; p < 2; ++p) {
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 6; ++x) {
        src[(p * 4 + y) * 6 + x] =
            static_cast<std::uint8_t>(p * 100 + y * 10 + x * 2);
      }
    }
  }
  std::vector<std::uint8_t> dst(2 * 2 * 3);
  plugin::shrink_planar(src.data(), 2, 4, 6, dst.data(), 2, 3);
  CHECK(dst[0] == 6);      // (0 + 2 + 10 + 12) / 4
  CHECK(dst[2] == 14);     // x 4, 5; y 0, 1
  CHECK(dst[3] == 26);     // y 2, 3
  CHECK(dst[6] == 106);    // the second plane alike
  std::vector<std::uint8_t> third(1 * 4);
  plugin::shrink_planar(src.data(), 1, 4, 6, third.data(), 1, 4);
  // Row mean 15; across, 1.5 cells each: (0 + 2 x 0.5) / 1.5 -> 0.67 + 15
  CHECK(third[0] == 16);
  CHECK(third[3] == 24);   // (8 x 0.5 + 10) / 1.5 + 15 = 24.33
}

namespace {

// The summary stage run on `frames` (each with its time, a second
// apart): its beats.
std::vector<Json>
summarized(TestSession& ts, const char* vlm, int scene_frames,
           const std::vector<std::vector<std::uint8_t>>& frames, int w,
           int h, const Json& cuts = Json())
{
  Json cfg = {{ex::kSummaryModel, vlm}, {ex::kSummaryEvery, 1.0},
              {ex::kSummaryMaxTokens, 96},
              {ex::kSummarySceneFrames, scene_frames}};
  if (cuts.is_array()) {
    cfg[ex::kSummaryCuts] = cuts;
  }
  const Json g = {
    {"id", "summary"},
    {"stages", Json::array({
      {{"id", "src"}, {"type", ex::kSourceType},
       {"iports", Json::array()}, {"config", Json::object()}},
      {{"id", "sum"}, {"type", ex::kSummaryType},
       {"iports", Json::array({{{"src", "src"}, {"oport", 0}}})},
       {"config", cfg}},
      {{"id", "sink"}, {"type", ex::kSinkType},
       {"iports", Json::array({{{"src", "sum"}, {"oport", 0}}})},
       {"config", {{ex::kSinkPolicy, ex::kSinkPolicyQueue},
                   {ex::kSinkDepth, 16}}}},
    })},
    {"subpipelines", Json::array()},
  };
  vpipe::PipelineHandle ph = ts.s->load_pipeline(g.dump());
  if (!ph || ts.s->launch_pipeline(ph).code != 0) {
    return {};
  }
  Collected got;
  vp::SinkReader reader(ph.stage("sink"), got.fn());
  vp::SourceWriter src(ph.stage("src"));
  Unloader unload{ts, ph};
  for (std::size_t i = 0; i < frames.size(); ++i) {
    auto l = src.lease(Tensor::DType::U8, {3, h, w},
                       {{"pts_us", static_cast<std::uint64_t>(i) * 1000000}});
    if (!l.ok()) {
      return {};
    }
    std::memcpy(l->data(), frames[i].data(), frames[i].size());
    l->commit();
  }
  if (!src.finish().ok() || ts.s->wait_pipelines(600000).code != 0) {
    return {};
  }
  reader.join();
  unload.release();
  ts.s->unload_pipeline(ph);
  std::vector<Json> out;
  for (const auto& b : got.beats) {
    out.push_back(b.meta);
  }
  return out;
}

}

// A clip told scene by scene (DESIGN §4i) by a real vision-language model:
// two shots of three frames each, a cut between them -- two scenes, each
// with its span, frames and words, then the whole; one long shot split
// into scenes of two frames, each from where the last ended. Gated: set
// VALTZ_TEST_VLM to the model's directory (Qwen3.5 9B's).
TEST(vpipe_plugin, a_clip_is_told_scene_by_scene)
{
  const char* vlm = std::getenv("VALTZ_TEST_VLM");
  if (!vlm || !*vlm) {
    SKIP("set VALTZ_TEST_VLM to a vision-language model's directory");
  }
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-summary"));
  REQUIRE(ts.s);
  const int W = 320, H = 192;
  std::vector<std::vector<std::uint8_t>> two;
  for (int i = 0; i < 6; ++i) {
    two.push_back(i < 3 ? shot_frame(W, H, {200, 40, 30}, {250, 120, 60},
                                     20 + 40 * i)
                        : shot_frame(W, H, {10, 30, 120}, {40, 110, 220},
                                     200 - 40 * (i - 3)));
  }
  const auto beats = summarized(ts, vlm, 24, two, W, H);
  std::vector<Json> scenes;
  std::string overall;
  for (const auto& meta : beats) {
    if (jget<std::string>(meta, ex::kKind, "") == ex::kSummaryKindScene) {
      scenes.push_back(meta);
    } else if (jget<std::string>(meta, ex::kKind, "") ==
               ex::kSummaryKindOverall) {
      overall = jget<std::string>(meta, ex::kText, "");
    }
  }
  REQUIRE(scenes.size() == 2);
  CHECK(jget(scenes[0], ex::kStart, -1.0) == 0.0);
  CHECK(jget(scenes[0], ex::kEnd, -1.0) == 3.0);
  CHECK(jget(scenes[0], ex::kFrames, 0) == 3);
  CHECK(jget(scenes[0], ex::kAtCut, false));
  CHECK(jget(scenes[1], ex::kStart, -1.0) == 3.0);
  CHECK(!jget(scenes[1], ex::kAtCut, true));
  for (const auto& sc : scenes) {
    CHECK(!jget<std::string>(sc, ex::kText, "").empty());
  }
  CHECK(!overall.empty());

  // One shot of six frames, two to a scene: three scenes, none at a cut,
  // each starting where the last ended (its last frame shown again).
  std::vector<std::vector<std::uint8_t>> one;
  for (int i = 0; i < 6; ++i) {
    one.push_back(shot_frame(W, H, {200, 40, 30}, {250, 120, 60},
                             20 + 30 * i));
  }
  std::vector<Json> parts;
  for (const auto& meta : summarized(ts, vlm, 2, one, W, H)) {
    if (jget<std::string>(meta, ex::kKind, "") == ex::kSummaryKindScene) {
      parts.push_back(meta);
    }
  }
  REQUIRE(parts.size() == 3);
  for (std::size_t i = 0; i < parts.size(); ++i) {
    CHECK(jget(parts[i], ex::kStart, -1.0) == 2.0 * static_cast<double>(i));
    CHECK(jget(parts[i], ex::kFrames, 0) == 2);
    CHECK(!jget(parts[i], ex::kAtCut, true));
  }

  // Cut at given SHOTS: a shot longer than a scene takes is ONE scene,
  // its frames thinned over the whole of it (between half the most and
  // the most), its span the shot's.
  std::vector<std::vector<std::uint8_t>> shots;
  for (int i = 0; i < 12; ++i) {
    shots.push_back(i < 9 ? shot_frame(W, H, {200, 40, 30}, {250, 120, 60},
                                       20 + 20 * i)
                          : shot_frame(W, H, {10, 30, 120}, {40, 110, 220},
                                       200 - 40 * (i - 9)));
  }
  std::vector<Json> whole;
  for (const auto& meta :
       summarized(ts, vlm, 4, shots, W, H, Json::array({0.0, 9.0}))) {
    if (jget<std::string>(meta, ex::kKind, "") == ex::kSummaryKindScene) {
      whole.push_back(meta);
    }
  }
  REQUIRE(whole.size() == 2);
  CHECK(jget(whole[0], ex::kStart, -1.0) == 0.0);
  CHECK(jget(whole[0], ex::kEnd, -1.0) == 9.0);
  CHECK(jget(whole[0], ex::kFrames, 0) >= 2);
  CHECK(jget(whole[0], ex::kFrames, 0) <= 4);
  CHECK(jget(whole[0], ex::kAtCut, false));
  CHECK(jget(whole[1], ex::kStart, -1.0) == 9.0);
  CHECK(jget(whole[1], ex::kEnd, -1.0) == 12.0);
  CHECK(jget(whole[1], ex::kFrames, 0) == 3);
}

// Every download Valtz offers names ONE of vpipe's catalogue entries, as
// model-fetch resolves them: a repo vpipe publishes several models from
// (MiniMax-H3's FL2VA and Ref2VA) is refused without a `fetch_variant`
// that selects exactly one -- and was, from vpipe cf3f8991 on, for every
// H3 download from Capabilities, without a word in any test here.
TEST(vpipe_plugin, every_download_names_one_vpipe_entry)
{
  auto cat_r = models::Catalog::builtin();
  REQUIRE(cat_r.ok());
  const models::Catalog cat = std::move(*cat_r);
  int known = 0;
  for (const auto& m : cat.models()) {
    if (m.hf_path.empty()) { continue; }
    const auto cands = vpipe::catalog_all_by_path(m.hf_path);
    // A repo vpipe does not know is fetched as it is.
    if (cands.empty()) { continue; }
    ++known;
    if (cands.size() == 1 && m.fetch_variant.empty()) { continue; }
    std::vector<const vpipe::ModelCatalogEntry*> hits;
    const auto* e =
        vpipe::catalog_pick_variant(cands, m.fetch_variant, &hits);
    if (e == nullptr) {
      std::fprintf(stderr, "  %s: '%s' variant '%s' hits %zu of %zu\n",
                   m.id.c_str(), m.hf_path.c_str(),
                   m.fetch_variant.c_str(), hits.size(), cands.size());
    }
    CHECK(e != nullptr);
  }
  CHECK(known > 10);
}

// A checkpoint as vpipe's loader reads it (DESIGN §8b): its tensors of
// 1 MB and up in the file's order, each read by pread_into -- byte for
// byte, at the header's own misalignment (staged), none of it left in
// memory -- and a model's read speed measured through it.
TEST(vpipe_plugin, a_checkpoint_is_read_as_vpipe_loads_it)
{
  const auto dir = test::temp_dir("checkpoint-reader");
  const auto file = dir / "model.safetensors";
  const std::size_t a = 3 << 20, small = 1024, b = 2 << 20;
  const std::size_t data = a + small + b;
  // The data's start 15360 bytes in: off the 4 KB grid, the file whole
  // pages of 16 KB, so it can be written past the cache.
  std::string head = std::format(
      R"({{"a":{{"dtype":"U8","shape":[{}],"data_offsets":[0,{}]}},)"
      R"("small":{{"dtype":"U8","shape":[{}],"data_offsets":[{},{}]}},)"
      R"("b":{{"dtype":"U8","shape":[{}],"data_offsets":[{},{}]}}}})",
      a, a, small, a, a + small, b, a + small, data);
  const std::size_t start = 15360;
  head.resize(start - 8, ' ');
  const std::size_t size = start + data;
  CHECK(size % 16384 == 0 && start % 4096 != 0);
  void* buf = nullptr;
  REQUIRE(::posix_memalign(&buf, 16384, size) == 0);
  auto* bytes = static_cast<std::uint8_t*>(buf);
  const std::uint64_t hlen = head.size();
  std::memcpy(bytes, &hlen, 8);
  std::memcpy(bytes + 8, head.data(), head.size());
  for (std::size_t i = 0; i < data; ++i) {
    bytes[start + i] = static_cast<std::uint8_t>(i * 31 + 7);
  }
  {
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
    REQUIRE(fd >= 0);
    (void)::fcntl(fd, F_NOCACHE, 1);
    CHECK(::pwrite(fd, buf, size, 0) == static_cast<ssize_t>(size));
    ::fsync(fd);
    ::close(fd);
  }
  // Pages in memory past the first -- the header's, which the parse
  // reads through the cache.
  auto resident = [&] {
    const int fd = ::open(file.c_str(), O_RDONLY);
    void* m = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
    std::vector<char> in(size / 16384 + 1);
    std::size_t n = 0;
    if (m != MAP_FAILED && ::mincore(m, size, in.data()) == 0) {
      for (std::size_t p = 1; p < in.size(); ++p) {
        n += (in[p] & MINCORE_INCORE) ? 1 : 0;
      }
    }
    if (m != MAP_FAILED) { ::munmap(m, size); }
    ::close(fd);
    return n;
  };
  CHECK(resident() == 0);

  auto r = vp::open_checkpoint(file);
  REQUIRE(r != nullptr);
  const auto& ts = r->tensors();
  REQUIRE(ts.size() == 2);   // the small one is taken from the map
  CHECK(ts[0].offset == start && ts[0].bytes == a);
  CHECK(ts[1].offset == start + a + small && ts[1].bytes == b);
  void* dst = nullptr;
  REQUIRE(::posix_memalign(&dst, 16384, a) == 0);
  for (std::size_t k = 0; k < ts.size(); ++k) {
    std::memset(dst, 0, a);
    CHECK(r->read(k, dst, a));
    CHECK(std::memcmp(dst, bytes + ts[k].offset, ts[k].bytes) == 0);
  }
  CHECK(!r->read(0, dst, b));   // too small a buffer: nothing read
  CHECK(resident() == 0);
  std::free(dst);
  std::free(buf);
  CHECK(vp::open_checkpoint(dir / "config.json") == nullptr);

  models::ReadSpeedOptions opt;
  opt.reader = [](const std::filesystem::path& f) {
    return vp::open_checkpoint(f);
  };
  const models::ReadSpeed rs = models::measure_read_speed({file}, opt);
  CHECK(rs.error.empty());
  CHECK(rs.read == a + b && rs.engine == rs.read && rs.whole);
  CHECK(resident() == 0);
}

namespace {

// The shot stage run on `frames` (planar u8 RGB, 24 a second) with
// `config`: the first frame of each shot after the first.
std::vector<Json>
shot_records(TestSession& ts,
             const std::vector<std::vector<std::uint8_t>>& frames, int w,
             int h, const Json& config, bool& ok)
{
  ok = false;
  const Json g = {
    {"id", "shots"},
    {"stages", Json::array({
      {{"id", "src"}, {"type", ex::kSourceType},
       {"iports", Json::array()}, {"config", Json::object()}},
      {{"id", "shots"}, {"type", ex::kShotType},
       {"iports", Json::array({{{"src", "src"}, {"oport", 0}}})},
       {"config", config}},
      {{"id", "sink"}, {"type", ex::kSinkType},
       {"iports", Json::array({{{"src", "shots"}, {"oport", 0}}})},
       {"config", {{ex::kSinkPolicy, ex::kSinkPolicyQueue},
                   {ex::kSinkDepth, 64}}}},
    })},
    {"subpipelines", Json::array()},
  };
  vpipe::PipelineHandle ph = ts.s->load_pipeline(g.dump());
  if (!ph || ts.s->launch_pipeline(ph).code != 0) {
    return {};
  }
  Collected got;
  vp::SinkReader reader(ph.stage("sink"), got.fn());
  vp::SourceWriter src(ph.stage("src"));
  Unloader unload{ts, ph};
  for (std::size_t i = 0; i < frames.size(); ++i) {
    auto l = src.lease(Tensor::DType::U8, {3, h, w},
                       {{"pts_us", static_cast<std::uint64_t>(i) * 1000000 /
                                       24}});
    if (!l.ok()) {
      return {};
    }
    std::memcpy(l->data(), frames[i].data(), frames[i].size());
    l->commit();
  }
  if (!src.finish().ok() || ts.s->wait_pipelines(120000).code != 0) {
    return {};
  }
  reader.join();
  unload.release();
  ts.s->unload_pipeline(ph);
  std::vector<Json> out;
  for (const auto& b : got.beats) {
    if (jget<std::string>(b.meta, ex::kKind, "") == "shot") {
      out.push_back(b.meta);
    }
  }
  ok = true;
  return out;
}

// Where each shot after the first begins ({-1}: the graph failed).
std::vector<std::int64_t>
shots_begun(TestSession& ts,
            const std::vector<std::vector<std::uint8_t>>& frames, int w,
            int h, const Json& config)
{
  bool ok = false;
  const auto recs = shot_records(ts, frames, w, h, config, ok);
  if (!ok) {
    return {-1};
  }
  std::vector<std::int64_t> out;
  for (const auto& m : recs) {
    if (jget(m, "index", 0) > 0) {
      out.push_back(jget<std::int64_t>(m, "first_frame", -1));
    }
  }
  return out;
}

}

// A letterboxed clip (DESIGN §4ab): a quarter of the frame bars each side,
// a cut in the picture at frame 40, and a white SUBTITLE in the lower bar
// now and then. Told the picture's area, the stage reads it alone: one
// cut. Not told, the subtitle's coming and going are steps of a quarter
// of the frame -- cuts that are none.
TEST(vpipe_plugin, a_letterboxed_clip_is_cut_in_its_picture)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-shots"));
  REQUIRE(ts.s);
  const int W = 160, H = 96, bar = 24;
  std::vector<std::vector<std::uint8_t>> frames;
  const std::size_t plane = static_cast<std::size_t>(W) * H;
  for (int i = 0; i < 80; ++i) {
    const auto pic = i < 40
        ? shot_frame(W, H - 2 * bar, {200, 40, 30}, {250, 120, 60}, 20 + i)
        : shot_frame(W, H - 2 * bar, {10, 30, 120}, {40, 110, 220},
                     120 - i);
    const bool sub = (i >= 15 && i < 30) || (i >= 55 && i < 70);
    std::vector<std::uint8_t> f(3 * plane, 0);
    for (int c = 0; c < 3; ++c) {
      for (int y = 0; y < H - 2 * bar; ++y) {
        std::memcpy(&f[c * plane + static_cast<std::size_t>(y + bar) * W],
                    &pic[c * static_cast<std::size_t>(W) * (H - 2 * bar) +
                         static_cast<std::size_t>(y) * W],
                    W);
      }
      for (int y = H - bar + 4; sub && y < H - 4; ++y) {
        std::memset(&f[c * plane + static_cast<std::size_t>(y) * W + 8],
                    255, W - 16);
      }
    }
    frames.push_back(std::move(f));
  }
  const auto framed = shots_begun(
      ts, frames, W, H,
      {{ex::kShotAreaX0, 0.0}, {ex::kShotAreaY0, bar / double(H)},
       {ex::kShotAreaX1, 1.0}, {ex::kShotAreaY1, (H - bar) / double(H)}});
  CHECK(framed == (std::vector<std::int64_t>{40}));
  const auto whole = shots_begun(ts, frames, W, H, Json::object());
  CHECK(whole.size() > 1);
}

// A camera HELD on a ship's deck (DESIGN §4ab): the lower half -- the
// deck -- still; the upper -- sea and sky -- drifting, each frame a
// fraction of a pixel, which a frame's fit took for a zoom summed over
// seconds ("dolly in" on a shot that never moved); and something close
// crossing over the deck, hiding all of it for most of a second -- the
// camera found where it was after it (a frame seconds back held). Told
// static.
// The same drift over the whole frame -- a real slow zoom -- is one.
TEST(vpipe_plugin, a_camera_held_on_a_deck_is_static)
{
  REQUIRE(plugin_present());
  TestSession ts(test::temp_dir("vpx-held"));
  REQUIRE(ts.s);
  const int W = 160, H = 96;
  const auto tex = [](double x, double y, double phase) {
    return 128 + 55 * std::sin(0.37 * x + 0.11 * y + phase) *
                     std::cos(0.23 * y - 0.05 * x) +
           40 * std::sin(0.9 * x + phase) * std::sin(0.7 * y);
  };
  const auto clip = [&](bool deck_still) {
    std::vector<std::vector<std::uint8_t>> frames;
    const std::size_t plane = static_cast<std::size_t>(W) * H;
    for (int i = 0; i < 96; ++i) {
      std::vector<std::uint8_t> f(3 * plane);
      const double z = std::pow(1.005, i);
      for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
          const bool deck = y >= H / 2;
          const double zz = deck && deck_still ? 1.0 : z;
          const double sx = (x - W / 2.0) / zz + W / 2.0;
          const double sy = (y - H / 2.0) / zz + H / 2.0;
          double v = tex(sx, sy, deck ? 1.7 : 0.0);
          // Frames 30-90: a close thing crossing over the deck, in from
          // the left edge and out at the right, hiding all of it for
          // frames 50-70.
          const int at = (i - 30) * 8 - 320;
          if (deck_still && deck && x >= at && x < at + 320) {
            v = tex(x - at, y, 3.1) * 0.6;
          }
          const auto px = static_cast<std::uint8_t>(std::clamp(v, 0.0, 255.0));
          for (int c = 0; c < 3; ++c) {
            f[c * plane + static_cast<std::size_t>(y) * W + x] = px;
          }
        }
      }
      frames.push_back(std::move(f));
    }
    return frames;
  };
  const auto words = [&](bool deck_still) {
    bool ok = false;
    const auto recs =
        shot_records(ts, clip(deck_still), W, H, Json::object(), ok);
    std::vector<std::string> out;
    if (ok && recs.size() == 1) {
      for (const auto& w : jget(jget(recs[0], "camera", Json::object()),
                                "words", Json::array())) {
        out.push_back(w.get<std::string>());
      }
    }
    return out;
  };
  const auto held = words(true);
  CHECK(held == std::vector<std::string>{"static"});
  const auto zoom = words(false);
  REQUIRE(!zoom.empty());
  CHECK(zoom.front().find("in") != std::string::npos);
}
