#include "engine/vpipe/job-progress.h"

#include "valtz/engine/engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::engine::vp {

namespace {

// vpipe's report names (its stages' open_progress descs) -> Valtz's.
std::string_view
phase_of(std::string_view desc)
{
  struct Name {
    std::string_view desc;
    std::string_view phase;
  };
  static constexpr Name kNames[] = {
    {"denoise", kPhaseDenoise},
    {"latent upscale", kPhaseEnlarge},
    {"vae decode", kPhaseDecode},
    {"audio vae decode", kPhaseSound},
    {"encoding references", kPhaseReferences},
    {"restore", kPhaseRestore},
    // RelayVSR's frames made, uncounted, before its writer counts them.
    {"relayvsr upscale", kPhaseDenoise},
    // SeedVR2's frames out (uncounted), and a chunk's steps -- its frames
    // read, its blocks restoring it, its frames decoded -- each counted.
    {"seedvr2 upscale", kPhaseDenoise},
    {"seedvr2 read", kPhaseRead},
    {"seedvr2 restore", kPhaseRestore},
    {"seedvr2 decode", kPhaseDecode},
    // Kandinsky ImageSR's tiles, each counted by its DiT's blocks.
    {"kandinsky image sr", kPhaseRestore},
    // ESRGAN's windows.
    {"esrgan upscale", kPhaseRestore},
    // Vidu S3 (DESIGN §4y): the prompt encoded, the backbone's chunks,
    // the refiner's windows doubled.
    {"vidu-s3 prompt", kPhasePrepare},
    {"vidu-s3 backbone", kPhaseDenoise},
    {"vidu-s3 refine", kPhaseRefine},
    {"quantize", kPhaseQuantize},
    {"calibrate", kPhaseCalibrate},
    {"lora encode", kPhaseTrainEncode},
    {"lora train", kPhaseTrain},
  };
  for (const auto& n : kNames) {
    if (n.desc == desc) {
      return n.phase;
    }
  }
  return kPhaseWork;
}

// A song's report (generate-audio's "song") is three passes under one
// name: the flow matching is the one with a count; of the two before it,
// the detail names the score while it is planned.
std::string_view
song_phase(std::uint64_t total, std::string_view detail)
{
  if (total > 0) {
    return kPhaseDenoise;
  }
  return detail.find("score") != std::string_view::npos ? kPhaseScore
                                                        : kPhaseSong;
}

// The first number in vpipe's detail ("writing the song: 42.3 s"); -1
// for none.
double
first_number(std::string_view s)
{
  const auto at = s.find_first_of("0123456789");
  if (at == std::string_view::npos) {
    return -1;
  }
  double v = 0;
  double scale = 0;
  for (std::size_t i = at; i < s.size(); ++i) {
    const char c = s[i];
    if (c >= '0' && c <= '9') {
      if (scale > 0) {
        v += (c - '0') * scale;
        scale /= 10;
      } else {
        v = v * 10 + (c - '0');
      }
    } else if (c == '.' && scale == 0) {
      scale = 0.1;
    } else {
      break;
    }
  }
  return v;
}

// The pace is the last minute's moves (and never fewer than two: a unit
// may well take longer than that).
constexpr double kPaceWindow = 60.0;

struct Item {
  std::uint64_t id = 0;
  std::uint64_t seq = 0;
  JobPhase      phase;
  bool          whole = false;  // a whole download's (all its files)
  bool          chunk = false;  // a chunk's step (SeedVR2's)

  // Still at work: short of its total, or uncounted.
  bool
  going() const
  {
    return phase.total == 0 || phase.done < phase.total;
  }
};

}

bool
names_a_file(std::string_view desc)
{
  const auto dot = desc.rfind('.');
  return dot != std::string_view::npos && dot > 0 && dot + 1 < desc.size();
}

bool
a_download_report(std::string_view desc)
{
  return desc.starts_with(kWholeDownloadPrefix) || names_a_file(desc);
}

namespace {

constexpr std::string_view kSkipping = "; skipping";

std::string_view
trimmed(std::string_view s)
{
  while (!s.empty() && (s.back() == ' ' || s.back() == '\r' ||
                        s.back() == '\n' || s.back() == '.')) {
    s.remove_suffix(1);
  }
  return s;
}

}  // namespace

bool
is_refusal(std::string_view line)
{
  // The picture upscalers (Kandinsky's, ESRGAN's) drop a picture too big
  // for the memory left, naming the size that would fit.
  return trimmed(line).ends_with(kSkipping) ||
         trimmed(line).ends_with("; the picture is dropped");
}

std::string
no_file_reason(std::string_view what, std::string_view refusal)
{
  std::string_view why = trimmed(refusal);
  if (why.ends_with(kSkipping)) {
    why.remove_suffix(kSkipping.size());
  }
  if (why.empty()) {
    return std::format("vpipe finished without writing {} (see the log)",
                       what);
  }
  return std::format("vpipe finished without writing {}: {}", what, why);
}

float
JobPhase::fraction() const
{
  if (total == 0) {
    return -1.0f;
  }
  return static_cast<float>(std::min(done, total)) /
         static_cast<float>(total);
}

Json
JobPhase::data() const
{
  Json d = {{"phase", phase},       {"done", done},   {"total", total},
            {"detail", detail},     {"label", label}, {"elapsed", elapsed},
            {"estimate", estimate}, {"rate", rate}};
  if (made >= 0) {
    d["made"] = made;
  }
  if (passes > 1) {
    d["pass"] = pass;
    d["passes"] = passes;
  }
  if (steps > 0) {
    d["step"] = step;
    d["steps"] = steps;
  }
  if (refine_steps > 0) {
    d["refine_steps"] = refine_steps;
  }
  if (frames_of > 0) {
    d["frame_from"] = frame_from;
    d["frame_to"] = frame_to;
    d["frames_of"] = frames_of;
  }
  return d;
}

std::uint64_t
JobProgress::last_id(const Json& doc)
{
  std::uint64_t id = 0;
  const Json items = jget(doc, "items", Json::array());
  if (!items.is_array()) {
    return 0;
  }
  for (const auto& it : items) {
    id = std::max(id, jget<std::uint64_t>(it, "id", 0));
  }
  return id;
}

void
JobProgress::track_(std::uint64_t id, const JobPhase& p, double now)
{
  if (p.total == 0) {
    _followed = 0;
    _moves.clear();
    return;
  }
  // Another report (or the same one counting something else): its pace
  // starts over.
  if (id != _followed || p.total != _total || _moves.empty() ||
      p.done < _moves.back().second) {
    _followed = id;
    _total = p.total;
    _moves.clear();
    _moves.emplace_back(now, p.done);
    _crossed.clear();
    _based = false;
    track_groups_(p, now);
    return;
  }
  track_groups_(p, now);
  if (p.done > _moves.back().second) {
    _moves.emplace_back(now, p.done);
  }
  while (_moves.size() > 2 && now - _moves.front().first > kPaceWindow) {
    _moves.pop_front();
  }
}

// How far into a span the time says, `x` spans of it gone: in step with
// it to 80%, then only approaching its end -- continuous, still rising
// long after, and never 1 (an exponential's approach rounded to it in
// minutes).
static double
into(double x)
{
  return x < 0.8 ? x : 1.0 - 0.2 / (1.0 + (x - 0.8) / 0.2);
}

void
JobProgress::track_groups_(const JobPhase& p, double now)
{
  if (!grouped_(p)) {
    return;
  }
  const std::uint64_t base = p.done >= p.total
      ? p.total : p.done / _group * _group;
  if (!_based) {
    // Where it was first seen: not a crossing (no time to measure from).
    _base = base;
    _based = true;
  } else if (base > _base) {
    _base = base;
    _crossed.emplace_back(now, base);
    while (_crossed.size() > 2) {
      _crossed.pop_front();
    }
  }
}

bool
JobProgress::grouped_(const JobPhase& p) const
{
  return _group > 1 && p.phase == kPhaseRestore && p.total > 0;
}

void
JobProgress::estimate_(JobPhase& p, double now) const
{
  if (p.total == 0) {
    return;
  }
  const double total = static_cast<double>(p.total);
  double units = static_cast<double>(std::min(p.done, p.total));
  if (grouped_(p)) {
    // From the last boundary crossed to the next, at the last group's
    // pace; a piece of a count past the boundary is the floor.
    if (p.done < p.total && _crossed.size() >= 2) {
      const auto& [t0, b0] = _crossed.front();
      const auto& [t1, b1] = _crossed.back();
      const double per_s = static_cast<double>(b1 - b0) / (t1 - t0);
      const double next = std::min(static_cast<double>(_group),
                                   total - static_cast<double>(b1));
      if (t1 > t0 && per_s > 0 && next > 0) {
        p.rate = per_s / total;
        // A group takes a group's time however few new frames it gives:
        // the last is padded whole.
        const double x = std::max(0.0, now - t1) * per_s /
                         static_cast<double>(_group);
        units = std::max(units, static_cast<double>(b1) + next * into(x));
      }
    }
    p.estimate = std::min(1.0, units / total);
    return;
  }
  if (p.done < p.total && _moves.size() >= 2) {
    const auto& [t0, d0] = _moves.front();
    const auto& [t1, d1] = _moves.back();
    if (t1 > t0 && d1 > d0) {
      const double per_s = static_cast<double>(d1 - d0) / (t1 - t0);
      p.rate = per_s / total;
      // How far into the next unit at that pace.
      units += into(std::max(0.0, now - t1) * per_s);
    }
  }
  p.estimate = std::min(1.0, units / total);
}

// The whole of a quantize of several passes, as one count: the passes
// before this one done, this one's quantizer as far as it is -- what
// comes before it in a pass (its components copied, its calibration)
// counts nothing.
void
JobProgress::across_passes_(JobPhase& p, bool quantizing) const
{
  if (_passes <= 1) {
    return;
  }
  const int seen = static_cast<int>(_quantized.size());
  p.passes = _passes;
  p.pass = std::clamp(quantizing ? seen : seen + 1, 1, _passes);
  double f = 0;
  if (quantizing) {
    f = p.estimate >= 0 ? p.estimate
        : p.total > 0   ? static_cast<double>(p.done) / p.total
                        : 0;
  }
  p.estimate = std::min(1.0, (p.pass - 1 + f) / _passes);
  p.rate = quantizing ? p.rate / _passes : 0;
}

// The draft's frames enlarged, as one count (set_frames): `p` the
// upscaler's report for the frame being made, or the phase between two.
// False where there is no such count: before the first, and after the
// last.
bool
JobProgress::across_frames_(JobPhase& p, double now)
{
  if (_frames == 0 || _enlarged == 0 || p.phase != kPhaseEnlarge ||
      _frames_done >= _frames) {
    return false;
  }
  if (_frames_since < 0) {
    _frames_since = now - p.elapsed;
  }
  if (p.total > 0 && p.total != _frame_units) {
    // The first frame's says how many units a frame is; every frame of a
    // clip has as many.
    _units_done = _units_done / _frame_units * p.total;
    _frame_units = p.total;
  }
  const std::uint64_t in =
      p.total > 0 ? std::min(p.done, p.total) : 0;
  // The last frame's report closed is not yet the whole: the tap says.
  _units_done = std::max(
      _units_done,
      std::min(_frames_done * _frame_units + in,
               _frames * _frame_units - 1));
  p.done = _units_done;
  p.total = _frames * _frame_units;
  p.detail = std::format("frame {} of {}",
                         std::min(_units_done / _frame_units + 1, _frames),
                         _frames);
  p.elapsed = now - _frames_since;
  return true;
}

JobPhase
JobProgress::read(const Json& doc, double now)
{
  std::vector<Item> live;
  const Json items = jget(doc, "items", Json::array());
  if (items.is_array()) {
    for (const auto& it : items) {
      if (!it.is_object()) {
        continue;
      }
      Item i;
      i.id = jget<std::uint64_t>(it, "id", 0);
      if (i.id <= _after) {
        continue;  // an earlier job's
      }
      i.seq = jget<std::uint64_t>(it, "seq", 0);
      const auto desc = jget<std::string>(it, "desc", "");
      // A download running beside a graph: the other lane's.
      if (a_download_report(desc) != _download) {
        continue;
      }
      // An export's writer: the export's alone, never a generation's.
      const bool exporting =
          desc == kExportReport || desc.starts_with(kRemuxReportPrefix) ||
          (_export && _alone && desc == "save video");
      if (!_download && exporting != _export) {
        continue;
      }
      JobPhase& p = i.phase;
      p.done = jget<std::uint64_t>(it, "done", 0);
      p.total = jget<std::uint64_t>(it, "total", 0);
      p.detail = jget<std::string>(it, "detail", "");
      if (_download) {
        p.phase = kPhaseDownload;
        // The whole's report says no file: its count is all of them.
        p.label = desc.starts_with(kWholeDownloadPrefix) ? std::string()
                                                         : desc;
        i.whole = p.label.empty();
      } else if (exporting) {
        p.phase = kPhaseExport;
      } else if (desc == "save video") {
        p.phase = _restore ? kPhaseRestore : kPhaseFinish;
      } else if (desc == "song") {
        p.phase = song_phase(p.total, p.detail);
        if (p.total == 0) {
          p.made = first_number(p.detail);
        }
      } else if (desc == "speech") {
        // Speech (text-to-speech's "speech"): spoken a frame per 80 ms --
        // counted against the length asked for, else what it has so far,
        // in seconds -- then decoded.
        p.phase = p.detail == "decoding" ? kPhaseSound : kPhaseSpeech;
        if (p.phase == kPhaseSpeech) {
          p.made = first_number(p.detail);
        }
      } else {
        p.phase = phase_of(desc);
        if (p.phase == kPhaseWork) {
          p.label = desc;
        }
        // A chunk's step: its frames ("frames 254-509") of the clip's.
        if (desc == "seedvr2 read" || desc == "seedvr2 restore" ||
            desc == "seedvr2 decode") {
          i.chunk = true;
          // vpipe's detail: "frames 254-509" ("frames 254-": to the end
          // of a clip read as one chunk).
          long long a = 0, b = 0;
          if (_clip_frames > 0 &&
              std::sscanf(p.detail.c_str(), "frames %lld-%lld", &a, &b) >= 1 &&
              a > 0) {
            p.frame_from = a;
            p.frame_to = b >= a ? std::min<std::int64_t>(b, _clip_frames)
                                : _clip_frames;
            p.frames_of = _clip_frames;
          }
        }
        // UltraFrame's draft enlarged by a PIXEL upscaler: RelayVSR's one
        // report, Kandinsky's and ESRGAN's one a frame.
        if (_regen && _drafted &&
            (desc == "relayvsr upscale" || desc == "kandinsky image sr" ||
             desc == "esrgan upscale")) {
          p.phase = kPhaseEnlarge;
        }
        // A regenerate's: the latent upscaler's report is the line
        // between the draft's denoise and the refine's.
        if (_regen && p.phase == kPhaseEnlarge && _enlarged == 0) {
          _enlarged = i.id;
        }
        if (_regen && p.phase == kPhaseDenoise) {
          if (!_drafted || (_enlarged != 0 && i.id > _enlarged)) {
            p.phase = kPhaseRegenerate;
            if (_refined == 0) {
              _refined = i.id;
            }
          } else {
            _draft_seen = true;
          }
        }
        // Refined in its own denoise: the preview's share, then the
        // refine's, each counted on its own.
        if (_refine_steps > 0 && _preview_steps > 0 &&
            p.phase == kPhaseDenoise && p.total > 0) {
          const std::uint64_t whole =
              static_cast<std::uint64_t>(_preview_steps + _refine_steps);
          // The total vpipe opened it with is the preview's (generate-
          // video's steps); one it has changed to since, the whole.
          if (_refine_report != i.id) {
            _refine_report = i.id;
            _refine_first = p.total;
          }
          if (p.total != _refine_first && p.total % whole == 0) {
            const std::uint64_t split =
                p.total / whole * static_cast<std::uint64_t>(_preview_steps);
            if (p.done >= split) {
              p.phase = kPhaseRefine;
              p.done -= split;
              p.total -= split;
            } else {
              p.total = split;
            }
          }
          // Each part's steps, of its own: the preview's 20, then the
          // refine's 5 -- never the 25 of both.
          p.steps = p.phase == kPhaseRefine ? _refine_steps : _preview_steps;
          p.refine_steps = _refine_steps;
          const std::uint64_t per =
              p.total / static_cast<std::uint64_t>(p.steps);
          if (per > 0) {
            p.step = static_cast<int>(
                std::min<std::uint64_t>(p.done / per, p.steps));
          }
        }
        // The draft decoded for the stage, beside the refine (DESIGN
        // §4q): the clip's own decode opens after the refine's denoise.
        if (_regen && _drafted && p.phase == kPhaseDecode &&
            (_refined == 0 || i.id < _refined)) {
          continue;
        }
      }
      p.elapsed = jget<std::uint64_t>(it, "elapsed_ms", 0) / 1000.0;
      live.push_back(std::move(i));
    }
  }
  // A chunk's step going is where the work is: the writer's count stands
  // still meanwhile (its frames come out as the chunk ends).
  {
    const Item* step = nullptr;
    for (const auto& i : live) {
      if (i.chunk && i.going() && (step == nullptr || i.seq > step->seq)) {
        step = &i;
      }
    }
    if (step != nullptr) {
      const std::uint64_t keep = step->id;
      std::erase_if(live, [&](const Item& i) { return i.id != keep; });
    }
  }
  // An upscale's frames written are the whole of it, once they begin.
  if (_restore && std::ranges::any_of(live, [](const Item& i) {
        return i.phase.phase == kPhaseRestore;
      })) {
    std::erase_if(live, [](const Item& i) {
      return i.phase.phase != kPhaseRestore;
    });
  }
  for (const auto& i : live) {
    // Past the main work -- a denoise, an export's frames -- what is
    // left is finishing (a clip's soundtrack joined). A regenerated
    // clip's main work is its refine.
    const std::string_view main = _regen ? kPhaseRegenerate : kPhaseDenoise;
    if (i.phase.phase == main || i.phase.phase == kPhaseRefine ||
        i.phase.phase == kPhaseExport) {
      _past = true;
    }
  }
  // The document lists the oldest-opened first. A whole download, while
  // its report is live, is followed alone.
  const Item* pick = nullptr;
  for (const auto& i : live) {
    if (i.whole) {
      pick = &i;
      break;
    }
  }
  for (const auto& i : live) {
    if (pick == nullptr && i.going()) {
      pick = &i;
      break;
    }
  }
  if (pick == nullptr && !live.empty()) {
    pick = &*std::max_element(live.begin(), live.end(),
                              [](const Item& a, const Item& b) {
                                return a.seq < b.seq;
                              });
  }
  // A quantize of several passes: each pass's quantizer its own report.
  for (const auto& i : live) {
    if (i.phase.phase == kPhaseQuantize) {
      _quantized.insert(i.id);
    }
  }
  if (pick != nullptr) {
    JobPhase p = pick->phase;
    // Frame by frame, one count: one report's, whichever frame's it is.
    const bool whole = across_frames_(p, now);
    track_(whole ? _enlarged : pick->id, p, now);
    estimate_(p, now);
    across_passes_(p, p.phase == kPhaseQuantize);
    return p;
  }
  if (JobPhase between; _regen && _refined == 0) {
    between.phase = kPhaseEnlarge;  // one frame done, the next not begun
    if (across_frames_(between, now)) {
      track_(_enlarged, between, now);
      estimate_(between, now);
      return between;
    }
  }
  _followed = 0;
  _moves.clear();
  // Nothing live. A download counts only its big files: between them
  // it is still downloading, uncounted.
  JobPhase idle;
  idle.phase = _download ? kPhaseDownload
               : _past   ? kPhaseFinish
               // Drafted, not yet refined: its latent on its way to the
               // upscaler and the refine (their loads uncounted).
               : _regen && _draft_seen ? kPhaseEnlarge
                                       : kPhasePrepare;
  across_passes_(idle, false);
  return idle;
}

}
