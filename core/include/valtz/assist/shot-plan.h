// THE MULTI-SHOT PLANNER's document (DESIGN §4aa): a long clip planned on
// one timeline -- its subjects, actions, camera, guides -- and cut into
// SEGMENTS, each one generation, made in order and continued one from the
// one before. Pure: JSON in, JSON out; the controller keeps it as a text
// asset tagged "plan" (controller/plans.cc) and makes its segments.
//
// Why a document and not records: a plan is edited a block at a time and
// undone with the project -- one text asset whose versions undo takes back
// is the whole of it, saved, moved and seen as any text is (a tune's way).
// Its arithmetic -- edges redistributed, blocks shifted, a segment snapped
// to what its model makes, a prompt's times counted as the model counts
// them -- is here, where it is tested without an engine.

#ifndef VALTZ_ASSIST_SHOT_PLAN_H
#define VALTZ_ASSIST_SHOT_PLAN_H

#include "valtz/base/json.h"
#include "valtz/base/rational.h"
#include "valtz/base/result.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace valtz::assist {

inline constexpr int kPlanFormat = 1;
inline constexpr const char* kPlanTag = "plan";

// What a segment's model makes, for the plan's arithmetic (the catalog's,
// looked up by the controller).
struct PlanModel {
  std::string id;
  int    grid_step = 1;     // its frame grid: step n + offset frames
  int    grid_offset = 1;
  // The frames a continuation THROUGH a clip's end redoes (H3: 22).
  int    guide_frames = 0;
  // Guided whenever it continues (FL2VA): a continuation by reference is
  // through its end all the same.
  bool   always_guided = false;
  int    default_frames = 0;
  double fps = 24;
  // Whether it reads references (Ref2VA, FL2VA's Ref2VA-like reading).
  bool   references = false;
};
using PlanModels =
    std::function<std::optional<PlanModel>(const std::string& id)>;

// A new, empty plan: no tracks but the actions', the camera's, the
// lighting's and the sound's four (dialogue, foley, ambience, music), no
// segment.
Json new_plan(Rational fps, int width, int height);

// Defaults filled, ids given where missing, each track's blocks sorted
// and held to its rules (actions and camera never overlap; segments run
// from 0 with no gap; a guide's block is its medium's marks). What
// `edit_plan` returns is always normalized.
Json normalize_plan(Json doc);

Rational plan_rate(const Json& doc);
// Its length, frames: its segments' end -- none, the latest end of its
// actions, camera, lighting and sound.
std::int64_t plan_length(const Json& doc);

// The SHOTS its actions make (read only): [{"id", "start", "end",
// "actions": [ids]}] -- a "new" action and the "append" ones after it.
Json plan_shots(const Json& doc);

// Where a segment's CLIP starts, frames: its start less the guide its
// continuation redoes before it (`continue.method` "through" /
// "cleaned": the model's guide frames; else 0).
int segment_guide_frames(const Json& segment, const PlanModel* model);

// The new frames a segment of `frames` is snapped to for its model: the
// nearest its grid makes -- with `guide` frames redone before it, the
// nearest whose clip (guide + new) is on the grid.
std::int64_t snap_segment(std::int64_t frames, const PlanModel& m,
                          int guide);

// ONE EDIT (`op`'s "op"; DESIGN §4aa):
//   set            {"fields": {fps, width, height, refs, ripple,
//                   name}}
//   add_track      {"group": "subjects" | "guides", "name", "kind",
//                   "asset", "length" (a guide's medium, frames),
//                   "start"} -> made: the track's id
//   set_track      {"track", name | kind | asset | start | in | out |
//                   strength | length}
//   remove_track   {"track"}
//   add_block      {"track": a subject track's id | "actions" |
//                   "camera" | "lighting" | "dialogue" | "foley" |
//                   "ambience" | "music" | "subtitles", "start"?,
//                   "end"?, "text"?,
//                   "shot"?,
//                   "after": a block -- the "+": a copy of the last
//                   block before, right after its end} -> made
//   set_block      {"block", start | end | text | shot}: an edge onto a
//                   block it meets moves that block's edge too
//   move_block     {"block", "start"}: along its track, not onto another
//   split_block    {"block", "at"}: the scissors, two copies -> made
//   remove_block   {"block"}: all but a subject's, those after it on its
//                   track move back by its length
//   shift          {"block", "frames"}: + / - time -- its end, and the
//                   blocks after it on its track (with `ripple`, the
//                   subjects' after it too)
//   insert_before  {"block", "frames", "text"?} -> made
//   add_pin        {"asset": a picture, "start", "steps"?, "reference"?}
//                   -> made: PINNED at that frame of the plan -- the
//                   segment there passes through it -- for its denoise's
//                   first `steps` steps (0, the default: to its end), read
//                   as a reference too unless "reference" is false
//   set_pin        {"pin", asset | start | steps | reference}
//   remove_pin     {"pin"}
//   add_segment    {"after"?: a segment, "frames"?} -> made
//   set_segment    {"segment", model | preference | custom | tuning |
//                   seed | continue | end | frames | regenerate |
//                   attention}: a model snaps its length; an end moves
//                   the next's start (those after laid on, lengths
//                   kept) -- with "seam": true, the SEAM moved: the
//                   next's end kept, its length taking the change, both
//                   snapped to their models; `attention` its map
//                   (attention-map.h), null dense
//   attention_preset {"segment", "chunks", "by": "equal" | "shots",
//                   "guide", "opening", "pins": "all" | "chunk"}: a
//                   PSEUDO MULTI-SEGMENT -- the segment's map made from a
//                   preset (chunks < 2, not by shots: none)
//   remove_segment {"segment"}: the one before reaches over its span
//   set_prompt     {"segment", "text", "built", "enhanced", "shown"}
//   add_take       {"segment", "asset", "prompt", "settings", "from",
//                   "job"}: chosen
//   choose_take    {"segment", "asset"}
//   remove_take    {"segment", "asset"}
// Refused (InvalidArgument) where the op names nothing there.
struct PlanEdit {
  Json        doc;
  std::string made;  // the id an add made
};
Result<PlanEdit> edit_plan(Json doc, const Json& op,
                           const PlanModels& models = {});

// ---- a segment's prompt ------------------------------------------------

// What the controller tells the builder about a segment's references:
// each row asset the segment names, by the name its model reads it by
// ("<Picture 1>"), and the clip it continues.
struct SegmentNames {
  // For an ENHANCER (the plan's own prompt never): the actions of its
  // redone head -- the segment before's, over as its own frames begin --
  // said as done, its camera and light there left out, so what is written
  // up is the segment's own.
  bool        head_done = false;
  std::map<std::string, std::string> refs;  // asset id -> "<Picture 1>"
  std::string continued;        // "<Video 1>": read as a reference
  std::string continued_sound;  // "<Audio 1>"
  // Guided through the take before's end (no reference read): the clip
  // before is "the shot before".
  bool guided = false;
  // The model reads references: subjects are <Subject N>; else words.
  bool references = false;
  // Each row asset's kind, by id: "image" | "video" | "audio" | "refmod".
  std::map<std::string, std::string> kinds;
  // The tag of each row place, as the plan's text writes it
  // ("<valtz_ref_img_0>") -> the row's asset id.
  std::map<std::string, std::string> tags;
};

// The row assets a segment's blocks name (subjects active in its clip's
// span), in the plan row's order.
std::vector<std::string> segment_references(const Json& doc,
                                            const std::string& segment,
                                            const PlanModels& models);

// The pictures pinned in a segment's own span (not the tail it redoes:
// those are the segment before's): [{"asset", "frame": from its start,
// "steps", "reference"}], by frame.
Json segment_pins(const Json& doc, const std::string& segment);

struct SegmentPrompt {
  std::string text;     // in the model's guide form
  std::string digest;   // of what it was built from (segment_digest)
  std::int64_t clip_start = 0;  // the plan's frame of the clip's frame 0
  std::int64_t clip_frames = 0; // guide + new
};
// The segment's prompt (DESIGN §4aa), MiniMax H3's guide form: its
// subjects numbered and defined, its shots and actions at the CLIP's
// times (the plan's less the clip's start), its camera and light; the
// lines spoken there, each where it begins, as the guide writes them; the
// foley at its moment and, with the ambience, in the soundscape; the
// music.
Result<SegmentPrompt> build_segment_prompt(const Json& doc,
                                           const std::string& segment,
                                           const SegmentNames& names,
                                           const PlanModels& models);

// What an enhancer is told of the segment it writes for (EnhanceRequest::
// scope): which part of the plan it is; the actions that run past its
// ends, with the part of each that is its own; and, where its first
// frames are the segment before's redone, that those words are that
// segment's end, not to be told again. Without it a small helper tells
// the whole story in every segment.
std::string segment_scope(const Json& doc, const std::string& segment,
                          const PlanModels& models);

// The digest of what a segment's prompt is built from: its span, the
// blocks there, the row assets they name, its method and model, the
// plan's sound. A prompt whose `built` differs is STALE.
std::string segment_digest(const Json& doc, const std::string& segment,
                           const PlanModels& models);
// A take's settings digest: what else makes it (model, Favor, Custom,
// seed given, size, rate, length, guides). `preview`: its PREVIEW's
// (the segment's `preview` settings at preview_size) -- a preview take's,
// never the segment's own, so a preview never reads current.
std::string segment_settings_digest(const Json& doc,
                                    const std::string& segment,
                                    bool preview = false);
// A segment's PREVIEW size (DESIGN §4aa Preview): 384 on the short side,
// the long side the plan's shape on the model's grid (`align`, 16 at
// least) -- 960 x 544 previews at 672 x 384.
std::pair<int, int> preview_size(int width, int height, int align);
std::string text_digest(const std::string& text);

// Each segment's STATES (DESIGN §4aa), by id: {"prompt": "none" |
// "built" | "stale", "enhanced", "generation": "none" | "current" |
// "stale" | "preview" (its chosen take a preview: Start makes it whole), "continuation": "none" | "current" | "stale", "take",
// "clip_start", "clip_frames", "guide"}.
Json plan_states(const Json& doc, const PlanModels& models);

// "MM:SS.mmm" of a time in seconds, as the guide writes cut times.
std::string guide_time(double seconds);

}  // namespace valtz::assist

#endif  // VALTZ_ASSIST_SHOT_PLAN_H
