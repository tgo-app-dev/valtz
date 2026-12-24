// A job's PHASE, read off vpipe's live progress reports.
//
// vpipe's stages report progress as state -- a denoise counted per DiT
// block, a VAE decode per tile, a download per byte -- into its session's
// report list, which its console footer and web UI draw and a host reads
// with SessionIntf::progress(). The engine polls that list while a graph
// runs and turns it into Progress events with Valtz's phase names
// (engine.h, kPhase*), so the app hears as often as vpipe's own UI does
// rather than once per denoise step.
//
// The list is the SESSION's: reports from before this job (ids up to
// `after`) are not its, and a DOWNLOAD runs beside the graphs (the
// engine's two lanes) -- its reports, named by the file it fetches
// ("model-00001-of-00004.safetensors"), are a download's only, where a
// stage's name what it does ("denoise", "vae decode") and never hold a
// dot. Of the live ones it follows the oldest still
// counting -- a decode and its soundtrack can run side by side, and
// following the most recently moved would flicker between them -- and,
// when every one has reached its total, the newest. With nothing live the
// phase is PREPARE until the job has denoised and FINISH after; a
// download's is DOWNLOAD, uncounted (vpipe counts only its big files).
//
// A DOWNLOAD OF SEVERAL FILES is counted WHOLE: vpipe's model-fetch opens
// one report for the repo (kWholeDownloadPrefix, "download <repo>") --
// every file's bytes, those on disk already done, the one in flight as
// far as it has come -- and while it is live the download follows it
// alone. A file's own report restarted the percentage at every shard and
// said nothing of the small files or of those not started. An older
// vpipe opens none: its files are followed as before.
//
// A clip's WRITER (avf-save-video's "save video") counts its frames:
// in a generation the frames are written as they are decoded, and after
// the decode it is FINISH. An EXPORT runs beside a generation (the
// engine's export lane), so its writer's report is named apart --
// kExportReport, its EXPORT phase -- the one report an export reads and
// one a generation leaves alone. An older vpipe names it "save video"
// still: an export takes that only while no other graph runs (`alone`).
//
// A SONG (generate-audio) reports its three passes under one name,
// "song": planning the score and writing the song, uncounted -- the
// model decides when each ends; the detail says how far ("planning
// score: 412 tokens", "writing the song: 42.3 s"), which becomes `made`
// -- then the flow matching, counted by step: a denoise.
//
// SPEECH (text-to-speech) reports "speech": the utterance spoken, its
// seconds so far in the detail ("speaking: 4.2 s", `made`) -- counted
// when a length was asked for -- then "decoding": its sound.
//
// BETWEEN COUNTS, AN ESTIMATE. vpipe's finest unit can still be long: a
// DiT block is one attention dispatch over the whole clip, and a long clip
// on a bounded box spends 20 s and more in one -- over a minute per
// percent. So the phase also carries `estimate`: the count plus the way
// into the next unit at the recent PACE (units per second over the last
// minute), which the engine refreshes every second. It follows the pace
// to 80% of a unit and then only approaches the next count, never
// reaching it: a unit that runs long slows the estimate rather than
// walking it past the truth, and the next real count meets or passes it,
// so it never goes backwards.
//
// GROUPS. An upscale's writer counts a beat's frames at once (FlashVSR
// restores a group's chunks -- about a group of frames -- or a clip of
// them at a time; in pieces, a frame or two behind), so frame by frame
// the bar stood still for a group and jumped 17% on a 5 s clip. Its restore is
// estimated by GROUP instead: from the last group boundary its count
// crossed toward the next, at the pace of the last group (the time
// between the last two crossings) -- never past the next boundary, the
// total, or backwards; a stray piece of a count does not restart it.
// Before two crossings there is no pace (the first group carries the
// load): the count alone.

#ifndef VALTZ_ENGINE_VPIPE_JOB_PROGRESS_H
#define VALTZ_ENGINE_VPIPE_JOB_PROGRESS_H

#include "valtz/base/json.h"

#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace valtz::engine::vp {

// An export's writer's report (avf-save-video's `progress`).
inline constexpr char kExportReport[] = "export";
// A remux's (media-remux's): "remux <file name>", the bytes read.
inline constexpr char kRemuxReportPrefix[] = "remux ";

struct JobPhase {
  std::string   phase;   // kPhase*
  std::uint64_t done = 0;
  std::uint64_t total = 0;  // 0: indeterminate
  std::string   detail;  // vpipe's right-hand text ("1.2 / 3.0 GB")
  std::string   label;   // a download's file; a "work" phase's own words
  double        elapsed = 0;  // s, the report's age; 0 with none
  double        estimate = -1;  // 0..1 (see above); -1 while uncounted
  double        rate = 0;  // the recent pace, of the whole per s; 0 unknown
  // What an uncounted phase has made so far, in its own measure -- a
  // song's score in tokens, the song in seconds; -1 for none.
  double        made = -1;
  // A quantize of several passes: which one (from 1), of how many; the
  // estimate is then the whole's.
  int           pass = 0;
  int           passes = 0;
  // A clip refined in its own denoise (MAGI-2's): the steps the phase
  // running has done, of its own -- the preview's, or the refine's -- and
  // the refine's after the preview; 0 for none.
  int           step = 0;
  int           steps = 0;
  int           refine_steps = 0;
  // A chunk's step (SeedVR2's): the clip's frames it covers, from 1, of
  // the clip's; 0 for none.
  std::int64_t  frame_from = 0;
  std::int64_t  frame_to = 0;
  std::int64_t  frames_of = 0;

  float fraction() const;  // done / total, -1 when indeterminate

  // Still counting: a total, not reached.
  bool counting() const { return total > 0 && done < total; }

  // The same phase, at the same count: no new event. The age and the
  // estimate are left out -- they move on their own.
  bool
  same(const JobPhase& o) const
  {
    return phase == o.phase && done == o.done && total == o.total &&
           detail == o.detail && label == o.label && made == o.made;
  }

  Json data() const;  // a Progress event's data
};

// A whole download's report: "download krea/Krea-2-Turbo".
inline constexpr char kWholeDownloadPrefix[] = "download ";

// vpipe's report names a file: a download's.
bool names_a_file(std::string_view desc);
// A download's report: a file's, or the whole's.
bool a_download_report(std::string_view desc);

// WHY A JOB WROTE NOTHING. A vpipe stage refuses a beat it cannot take
// with a WARNING ending "; skipping" and drops it: nothing after it
// runs, and the graph ends as if done, its file never written. A
// refusal is such a line (an error line says itself).
bool is_refusal(std::string_view line);
// The failure of a job that wrote no `what` ("the clip", "its file"):
// the line its stage gave up in, its "; skipping" left off -- or, none
// heard, the log to read.
std::string no_file_reason(std::string_view what, std::string_view refusal);

class JobProgress {
public:
  // `after`: the newest report id when the job started (last_id()).
  // `download`: a fetch-model job, whose reports are files; `exporting`
  // an export-media job; `restoring` an upscale, whose frames written
  // are the whole of it (kPhaseRestore) -- each group's own denoise and
  // decode show only before the first frame is out.
  // `group`: an upscale's frames a group -- about what its
  // writer's count moves by (see GROUPS above).
  // `passes`: a quantize's (several: a pipeline compressed part by
  // part), counted as one.
  JobProgress(std::uint64_t after, bool download, bool exporting = false,
              bool restoring = false, std::uint64_t group = 0,
              int passes = 0)
      : _after(after), _download(download), _export(exporting),
        _restore(restoring), _group(group), _passes(passes)
  {
  }

  // The phase per one SessionIntf::progress() document, read at `now`
  // (seconds, on a steady clock).
  JobPhase read(const Json& doc, double now);

  // An export's: no other graph runs now (a writer's "save video" is its
  // own then -- an older vpipe's name for it).
  void set_alone(bool alone) { _alone = alone; }

  // A clip REGENERATED (DESIGN §4q): its latent enlarged, then refined.
  // The denoise reports opened after the latent upscaler's are the
  // refine's (kPhaseRegenerate) -- all of them with `drafted` false (an
  // upscale by the refiner: no draft before it). Only the refine's ends
  // the main work; between the draft and it, the latent is enlarging --
  // and the draft decoded for the stage beside it (its "vae decode",
  // opened before the refine's denoise) is no phase of the clip's.
  void
  set_regenerate(bool drafted)
  {
    _regen = true;
    _drafted = drafted;
  }

  // A clip REFINED IN ITS OWN DENOISE (MAGI-2's 1080p refiner): vpipe
  // counts the preview's `preview` steps and the refine's `refine` on one
  // denoise report, the refine's layers on the preview's scale -- so its
  // total is (preview + refine) x a step's units. Past the preview's
  // share the count is the refine's (kPhaseRefine), each counted from 0
  // to its own share, each with its own estimate. Before vpipe has said
  // the whole (the total it opened with: generate-video's steps, the
  // preview's) the count is the preview's.
  void
  set_refine(int preview, int refine)
  {
    _preview_steps = preview;
    _refine_steps = refine;
  }

  // UltraFrame's draft enlarged a FRAME at a time (set_regenerate with a
  // pixel upscaler): UltraSharp and Kandinsky open a report a frame, each
  // 0 to 100%, and RelayVSR's one says no total. The phase is counted
  // over the clip's `frames` instead: those done (`set_frames_done`, a
  // valtz-tap's count past the upscaler -- reports are polled, and a
  // quick frame's is missed) and the way through the one being made, by
  // its own report. It never goes backwards: the tap answers a moment
  // after a frame's report has closed. All done, the enlarging is
  // uncounted again -- the clip on its way back to a latent.
  void set_frames(int frames) { _frames = frames > 0 ? frames : 0; }
  void
  set_frames_done(std::uint64_t done)
  {
    _frames_done = done;
  }

  // A clip's frames, where its upscaler counts its CHUNKS' steps
  // (SeedVR2: "seedvr2 read" / "restore" / "decode", each over a chunk's
  // frames): the label then says which frames "of" how many. A step going
  // is followed over the writer's count, which moves only as a chunk's
  // frames come out -- minutes apart on a big frame.
  void set_clip_frames(std::int64_t n) { _clip_frames = n > 0 ? n : 0; }

  // The newest report's id in a document; 0 for none. Ids only grow, so
  // every report opened later has a larger one.
  static std::uint64_t last_id(const Json& doc);

private:
  // The pace of the report followed: when its count moved, and to what.
  void track_(std::uint64_t id, const JobPhase& p, double now);
  void track_groups_(const JobPhase& p, double now);
  bool grouped_(const JobPhase& p) const;
  void estimate_(JobPhase& p, double now) const;
  void across_passes_(JobPhase& p, bool quantizing) const;
  bool across_frames_(JobPhase& p, double now);

  std::uint64_t _after;
  std::int64_t  _clip_frames = 0;
  bool          _download;
  bool          _export;
  bool          _restore;
  std::uint64_t _group;
  int           _passes = 0;
  std::set<std::uint64_t> _quantized;  // the quantizers' reports seen
  bool          _alone = false;
  bool          _regen = false;
  bool          _drafted = false;
  std::uint64_t _enlarged = 0;  // the latent upscaler's report id, once
  std::uint64_t _refined = 0;   // the refine's denoise report id, once
  bool          _draft_seen = false;
  std::uint64_t _frames = 0;       // the draft's, enlarged one by one
  std::uint64_t _frames_done = 0;  // of them, by the tap
  std::uint64_t _frame_units = 1;  // a frame's own count (its tiles)
  std::uint64_t _units_done = 0;   // the whole's, never backwards
  double        _frames_since = -1;  // when the first began
  int           _preview_steps = 0;
  int           _refine_steps = 0;
  std::uint64_t _refine_report = 0;  // the denoise report it splits
  std::uint64_t _refine_first = 0;   // the total it was opened with
  bool          _past = false;  // denoised
  std::uint64_t _followed = 0;  // its id
  std::uint64_t _total = 0;
  std::deque<std::pair<double, std::uint64_t>> _moves;  // (when, done)
  // An upscale's restore: the group boundary its count is past, and when
  // it crossed the last two (when, boundary).
  std::uint64_t _base = 0;
  bool          _based = false;
  std::deque<std::pair<double, std::uint64_t>> _crossed;
};

}

#endif
