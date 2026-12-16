// Valtz's side of the valtz-vpipe plugin (vpipe-plugin/): reading a
// `valtz-sink` and writing a `valtz-source` through vpipe's public
// stage-command API. The vocabulary is valtz-vpipe/exchange.h, which the
// plugin compiles too.
//
// OUT (SinkReader). A tensor read from a sink is a VIEW of the engine's
// own bytes: Tensor::data points into the beat, Tensor::owner is the
// reply buffer's owner -- the beat itself -- and Tensor::mtl_buffer is
// the Metal buffer holding it, when there is one. The sink never touches
// a beat it handed out, so the bytes stay valid and unchanged until the
// last TensorPtr goes, on whatever thread that is, even after the
// pipeline stopped, unloaded, or the session is gone (DESIGN §15 item 0).
//
// IN (SourceWriter). lease() hands out a writable beat in engine memory
// (a Metal shared buffer: the GPU can fill it); commit() emits it with
// no copy. push() copies a Tensor in, emit() sends JSON.
//
// Every call is thread-safe (vpipe's command handles are) and none
// throws. A SinkReader runs on its own thread; a SourceWriter blocks the
// calling thread until the stage replies -- which a pipeline stop always
// ends.

#ifndef VALTZ_ENGINE_VPIPE_HOST_EXCHANGE_H
#define VALTZ_ENGINE_VPIPE_HOST_EXCHANGE_H

#include "valtz/base/json.h"
#include "valtz/base/result.h"
#include "valtz/engine/tensor.h"

#include "vpipe/pipeline-handle.h"
#include "vpipe/stage-command.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace valtz::engine::vp {

// Where valtz-vpipe.so is: $VALTZ_VPIPE_PLUGIN when set; else the app
// bundle's Contents/PlugIns, then beside the executable, then (dev
// builds) the build tree. Empty when none of those exists.
std::filesystem::path find_plugin();

// Whether the vpipe this engine runs on would load an extension's plugin
// built for plugin ABI `abi` and requiring `required` host features: ""
// when it would; else "abi" (outside VPIPE_PLUGIN_ABI_OLDEST..VERSION) or
// "feature", with `*detail` the version window or the feature missing.
std::string backend_refusal(int abi,
                            const std::vector<std::string>& required,
                            Json* detail);

// One beat from a valtz-sink.
struct SinkBeat {
  std::uint64_t seq = 0;      // 1-based index into the sink this run
  std::uint64_t dropped = 0;  // beats dropped (policy latest) before it
  TensorPtr     tensor;       // null for data beats, and for element
                              // types Tensor has no DType for (i8); a
                              // tensor of no bytes has its shape, no data
  Json          meta;         // the tensor's sideband, or the data beat
  // The sideband as vpipe made it, in FlexData's own binary form -- every
  // number's kind, every typed array as it was: how a beat kept for a
  // later job is fed back (encoding-cache.h). Empty when it had none.
  std::string   sideband_bin;
  // A LIST beat (exchange.h: handed out an item a `next`, put back
  // together by the reader): its items in order, each a beat of its own;
  // `meta` and `sideband_bin` are the list's. A reply alone is one item:
  // `item` of `items`.
  bool                  is_list = false;
  std::vector<SinkBeat> items;
  std::uint64_t         item = 0;
  std::uint64_t         item_count = 0;
};

// A replied `next` as a SinkBeat; *eos is set when the reply was the
// end of the stream (the SinkBeat is then empty). A list's item comes as
// one, is_list set, its tensor and sideband in `tensor` / `sideband_bin`,
// the list's own sideband in `items` (one beat, no tensor) -- SinkReader
// gathers them.
Result<SinkBeat> sink_beat_from(const vpipe::CommandHandle&, bool* eos);

// Drains one valtz-sink on a thread of its own, handing each beat to
// `fn` in order, until the sink reports end of stream or the pipeline
// stops. Construct it after the pipeline is launched.
class SinkReader {
public:
  using Fn = std::function<void(SinkBeat&&)>;

  SinkReader(vpipe::StageHandle stage, Fn fn);
  ~SinkReader();  // joins

  SinkReader(const SinkReader&) = delete;
  SinkReader& operator=(const SinkReader&) = delete;

  void join();
  // After join(): the sink said end of stream (rather than being stopped
  // or refusing), and if not, why.
  bool reached_eos() const { return _eos; }
  const std::string& ended_by() const { return _why; }
  // Its thread has stopped reading (end of stream, a stop, a refusal):
  // safe to ask before join(), for a graph that will not end.
  bool ended() const { return _ended; }
  std::string stage_id() const;

private:
  void run_();

  vpipe::StageHandle _stage;
  Fn                 _fn;
  std::atomic<bool>  _eos{false};
  std::atomic<bool>  _ended{false};
  std::string        _why;
  std::thread        _thread;
};

// A valtz-tap's count (exchange.h): frames gone on past it, frames cut
// past its max_frames, and whether its input has ended.
struct TapCount {
  std::uint64_t passed = 0;
  std::uint64_t cut = 0;
  bool          eos = false;
};
// Blocks until `frames` frames have gone by the tap, or its stream ended
// first (`eos`), or the pipeline stopped (an error). How a host feeds a
// graph by what has come out of it. `tick` runs every 100 ms while it
// waits -- a job's progress, its cancel -- and false gives up (Cancelled:
// the command is closed, the tap forgets it).
Result<TapCount> tap_wait(vpipe::StageHandle tap, std::uint64_t frames,
                          const std::function<bool()>& tick = {});

// How many frames have gone by a tap, asked WITHOUT waiting: each read()
// takes the answer to the question before, if it has come, and asks again
// -- a progress poll's, a tenth of a second behind at most.
class TapWatch {
public:
  explicit TapWatch(vpipe::StageHandle tap) : _tap(tap) {}
  std::uint64_t read();

private:
  vpipe::StageHandle   _tap;
  vpipe::CommandHandle _asked;
  std::uint64_t        _passed = 0;
};

class SourceWriter {
public:
  // `keep_going`, when given, is asked every tenth of a second while a
  // command waits for the stage's answer: false, and the wait ends
  // (Code::Cancelled). Without it a wait was unbounded -- a writer that
  // failed downstream left the source unanswered, and the job, and its
  // Stop, waited for good (2026-11-05).
  explicit SourceWriter(vpipe::StageHandle stage,
                        std::function<bool()> keep_going = {})
    : _stage(stage), _keep_going(std::move(keep_going)) {}

  // A beat being filled. commit() -- or destruction -- closes the
  // command, which emits the beat; with no copy, because the Lease keeps
  // no view of its own (a kept view would make the stage copy).
  class Lease {
  public:
    Lease() = default;
    Lease(Lease&&) noexcept = default;
    Lease& operator=(Lease&&) noexcept = default;

    std::uint8_t* data() const { return _data; }
    std::size_t   size() const { return _size; }
    // In-process: the MTL::Buffer* to write on the GPU (null when the
    // beat is CPU memory), and the byte offset of data() in it.
    void*         mtl_buffer() const { return _mtl; }
    std::size_t   mtl_offset() const { return _mtl_offset; }
    std::uint64_t seq() const { return _seq; }

    void commit() { _cmd.close(); }

  private:
    friend class SourceWriter;
    vpipe::CommandHandle _cmd;
    std::uint8_t*        _data = nullptr;
    std::size_t          _size = 0;
    void*                _mtl = nullptr;
    std::size_t          _mtl_offset = 0;
    std::uint64_t        _seq = 0;
  };

  // `storage`: shared (a Metal buffer, the default) or CPU memory.
  Result<Lease> lease(Tensor::DType, const std::vector<std::int64_t>& shape,
                      const Json& sideband = Json::object(),
                      bool shared = true);
  // A copy of `t` (any strides) as one beat; returns once the source's
  // oport has taken it.
  Status push(const Tensor& t, const Json& sideband = Json::object());
  // A beat kept from an earlier job, fed back as vpipe made it: `t` (of no
  // bytes too) with its sideband in FlexData's binary form (SinkBeat::
  // sideband_bin), in a Metal buffer if it came in one (`shared`), else in
  // CPU memory -- a stage may read a beat's CPU bytes alone (H3's
  // generate-video: a shared beat's are none, and it read null). A LIST,
  // the same way: its items in order, the list emitted whole after the
  // last (none: an empty list).
  Status push_kept(const Tensor& t, std::string_view sideband_bin,
                   bool shared);
  Status push_kept_list(const std::vector<TensorPtr>& items,
                        const std::vector<std::string>& sideband_bins,
                        const std::vector<bool>& shared,
                        std::string_view list_sideband_bin);
  Status emit(const Json& value);
  Status finish();

private:
  vpipe::StageHandle    _stage;
  std::function<bool()> _keep_going;
};

}

#endif
