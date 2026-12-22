// A MULTI-SHOT PLAN WRITTEN FROM A CLIP (DESIGN §4ab): Write Plan from
// Video. Three readings of the clip, each an asset operation of its own
// (its own task and command, its own text asset beside the clip):
//
//   1. its SHOTS and their camera -- Detect Shots (no model); without
//      them there is no plan;
//   2. what is SAID and HEARD -- Transcribe, where its models are here
//      and the clip has a sound (run beside the shots);
//   3. what each shot SHOWS -- Summarize Video cut at the shots (once
//      they are found), each described to be made again, in English,
//      where a model that watches video is here.
//
//   4. its TEMPO -- Detect Beats (no model), told on the music's blocks;
//   5. a GUIDE from the clip itself (its edges -- no model -- or its
//      depth or poses), asked for: every segment follows its motion;
//   6. its PEOPLE, where Detect Shots found them (PersonViT): each cut
//      from the clip where they are largest, named by a model that sees,
//      made a subject whose picture is in the plan's row -- and each
//      shot's action rewritten by the helper naming them;
//   7. the WORDS ON SCREEN in each shot (Apple's Vision, as it is
//      written).
//
// A reading already made of the clip is used again. As each task ends
// (video_plan_job_finished_) the run goes on; once none is left the plan
// is laid out (assist/video-plan.h) and kept as any plan is -- one
// command, "plan.from-video" -- in the tray where it was asked from Gen.
// What could not be read is said in the plan's `source.notes` and the
// event.

#include "valtz/controller/controller.h"

#include "valtz/assist/shot-plan.h"
#include "valtz/assist/video-plan.h"
#include "valtz/base/log.h"
#include "valtz/base/message.h"
#include "valtz/engine/engine.h"
#include "valtz/media/frame-read.h"
#include "valtz/media/shots.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace valtz {

namespace fs = std::filesystem;

namespace {

// A derived text of `clip`, made by `op`, made (its head written) with
// its data kept (its version's outputs `key`) -- the newest; `want` says
// more of its recipe.
std::optional<AssetId>
reading_of(const project::Project& p, AssetId clip, std::string_view op,
           const char* key,
           const std::function<bool(const project::Recipe&)>& want = {})
{
  auto assets = p.assets();
  if (!assets.ok()) {
    return std::nullopt;
  }
  std::optional<AssetId> found;
  for (const auto& a : *assets) {
    if (a.kind != project::AssetKind::Text || a.head == 0 ||
        a.origin != project::Origin::Derived) {
      continue;
    }
    auto r = p.recipe(a.recipe);
    if (!r.ok() || r->op != op) {
      continue;
    }
    const bool of = std::ranges::any_of(r->inputs, [&](const auto& in) {
      return in.role == "source" && in.asset == clip;
    });
    auto v = p.version(a.id, a.head);
    if (of && v.ok() && jget(v->outputs, key, Json()).is_object() &&
        (!want || want(*r))) {
      found = a.id;  // assets come oldest first: the last the newest
    }
  }
  return found;
}

Json
outputs_of(const project::Project& p, std::optional<AssetId> id,
           const char* key)
{
  if (!id) {
    return Json();
  }
  auto a = p.asset(*id);
  if (!a.ok() || a->head == 0) {
    return Json();
  }
  auto v = p.version(a->id, a->head);
  return v.ok() ? jget(v->outputs, key, Json()) : Json();
}

// The clip's shape at the planner's size: its short side 480, each side
// on a 16-pixel grid.
std::pair<int, int>
planned_size(int w, int h)
{
  if (w <= 0 || h <= 0) {
    return {848, 480};
  }
  const double k = 480.0 / std::min(w, h);
  const auto side = [&](int v) {
    return std::max(16, static_cast<int>(std::lround(v * k / 16.0)) * 16);
  };
  return {side(w), side(h)};
}

}

// What a run still reads, as the planner's note names it.
Json
Controller::video_plan_waiting_(const VideoPlanRun& run)
{
  return {{"shots", run.shots_job.has_value()},
          {"transcript", run.transcript_job || run.separate_job ||
                             (run.separate && !run.transcribe_asked &&
                              !run.transcript)},
          {"summary", run.summary_job.has_value() ||
                          (run.summarize && !run.summary_asked &&
                           !run.summary)},
          {"tempo", run.beats_job.has_value()},
          {"people", run.naming > 0 || run.rewriting || run.merging}};
}

Result<Json>
Controller::plan_from_video(ProjectId pid, AssetId clip, const Json& opts)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset src, p->asset(clip));
  const bool drawn = src.cls == project::AssetClass::Composition;
  if (src.kind != project::AssetKind::Video || (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kPlanFromVideoNeedsClip,
                      {{"name", src.name}});
  }
  VideoPlanRun run;
  run.project = pid;
  run.clip = clip;
  run.clip_name = src.name;
  run.scratch = jget(opts, "scratch", false);
  run.name = jget<std::string>(opts, "name", "");
  if (run.name.empty()) {
    run.name = std::format("{} plan", src.name);
  }
  run.segment_seconds = std::clamp(jget(opts, "segment_seconds", 15.0),
                                   1.0, 120.0);
  run.width = jget(opts, "width", 0);
  run.height = jget(opts, "height", 0);
  // Each part as asked, else as Settings › Agentic Helper › Plan Writing
  // has it.
  run.summarize = jget(opts, "summarize", _plan_summary);
  run.language = jget<std::string>(opts, "language", "English");
  // The plan's words: as asked, else as Plan Writing has it.
  run.plan_language =
      jget<std::string>(opts, "plan_language", _plan_language);
  if (run.plan_language != "en" && run.plan_language != "zh") {
    return make_error(Code::InvalidArgument,
                      "plan from video: plan_language en | zh");
  }
  run.read_text = jget(opts, "read_text", _plan_text);
  run.read_subtitles = jget(opts, "subtitles", _plan_subtitles);
  run.people = jget(opts, "people", _plan_people);
  const bool transcribe = jget(opts, "transcribe", _plan_transcript);
  const bool tempo = jget(opts, "tempo", _plan_tempo);
  run.id = AssetId::make().str();
  run.dir = fs::temp_directory_path() / "valtz-plan" / run.id;

  const auto start = [&](const char* op, Json options)
      -> Result<AssetOpResult> {
    AssetOpRequest req;
    req.project = pid;
    req.asset = clip;
    req.operation = op;
    req.options = std::move(options);
    return run_asset_operation(std::move(req));
  };
  // 1. The shots: found before, or now. One found before is taken only
  // where it is of this version (the picture's area, each person's views)
  // and looked for people as this run would: shots found before PersonViT
  // was here, reused, made a plan with no subjects and said nothing.
  const bool look_for_people = run.people && people_model_() != nullptr;
  run.shots = reading_of(
      *p, clip, engine::kOpDetectShots, "shots",
      [&](const project::Recipe& r) {
        return jget(r.params, "shots_version", 0) >= 2 &&
               r.params.contains("reid") == look_for_people;
      });
  if (!run.shots) {
    VALTZ_ASSIGN(AssetOpResult r,
                 start("shots", Json{{"people", run.people}}));
    run.shots = r.made.front();
    run.shots_job = r.job;
    if (run.scratch) {
      (void)mark_scratch(pid, *run.shots, true);
    }
  }
  // 2. What is said and heard: beside them, where it can be -- the voice
  // taken out of the music first where a separator is here (the speech
  // model mishears a line sung over, or spoken over a score), the sounds
  // still heard in the whole. A transcript made so before is taken; one
  // heard through the music is not, while the music can be taken out.
  run.separate = transcribe && jget(opts, "separate", _plan_separate) &&
                 operation_model_(
                     models::Capability::AudioSeparate, "", nullptr,
                     [](const models::ModelEntry& e) {
                       return jget<std::string>(
                                  jget(jget(e.engine, "vpipe",
                                            Json::object()),
                                       "separate", Json::object()),
                                  "split", "") == "vocals";
                     }) != nullptr;
  if (transcribe) {
    run.transcript = reading_of(
        *p, clip, engine::kOpTranscribeAudio, "transcript",
        [&](const project::Recipe& r) {
          return !run.separate ||
                 std::ranges::any_of(r.inputs, [](const auto& in) {
                   return in.role == "voice";
                 });
        });
    if (!run.transcript && run.separate) {
      auto r = start("separate", {{"split", "vocals"}});
      if (r.ok() && !r->made.empty()) {
        run.vocals = r->made.front();   // its sources: vocals first
        run.separate_job = r->job;
        if (run.scratch) {
          for (const auto& m : r->made) {
            (void)mark_scratch(pid, m, true);
          }
        }
      } else {
        run.separate = false;
        run.notes.push_back(std::format(
            "The music was not taken out before listening: {}",
            r.ok() ? std::string("nothing made") : r.error().message));
      }
    }
    if (!run.transcript && !run.separate) {
      run.transcribe_asked = true;
      auto r = start("transcribe", Json::object());
      if (r.ok()) {
        run.transcript = r->made.front();
        run.transcript_job = r->job;
        if (run.scratch) {
          (void)mark_scratch(pid, *run.transcript, true);
        }
      } else {
        run.notes.push_back(std::format("No transcript: {}",
                                        r.error().message));
      }
    }
  }
  // 4. The tempo: found before, or now (no model; a clip with no sound
  // has none -- said, not refused).
  if (tempo) {
    run.beats = reading_of(*p, clip, engine::kOpTrackBeats, "beats");
    if (!run.beats) {
      auto r = start("beats", Json::object());
      if (r.ok()) {
        run.beats = r->made.front();
        run.beats_job = r->job;
        if (run.scratch) {
          (void)mark_scratch(pid, *run.beats, true);
        }
      } else {
        run.notes.push_back(std::format("No tempo: {}", r.error().message));
      }
    }
  }
  // 3. Each shot told: once the shots are known (now, if they were).
  if (run.summarize) {
    run.summary = reading_of(*p, clip, engine::kOpSummarizeVideo, "summary",
                             [&](const project::Recipe& r) {
                               // Read as Plan Writing reads the shots now:
                               // its frame size, and its rate where one
                               // is set.
                               const auto most = video_frame_most(
                                   _plan_size.empty() ? _video_size
                                                      : _plan_size);
                               return jget<std::string>(r.params, "prompt",
                                                        "") == "shots" &&
                                      jget(r.params, "shot_prompt", 0) >= 6 &&
                                      std::max(jget(r.params, "max_width", 0),
                                               jget(r.params, "max_height",
                                                    0)) ==
                                          std::max(most.width,
                                                   most.height) &&
                                      jget(r.params, "every_frames", 0) ==
                                          _plan_every_frames &&
                                      (_plan_every <= 0 ||
                                       std::abs(jget(r.params, "every",
                                                     0.0) -
                                                _plan_every) < 1e-6);
                             });
  }
  Json out = {{"run", run.id},
              {"shots", run.shots->str()},
              {"transcript", run.transcript ? run.transcript->str() : ""}};
  bool ready = false;
  // The planner opened at once: a draft of the plan's frame while the
  // shots are read (the parts fill in as they land).
  if (run.shots_job) {
    if (auto d = video_plan_write_(run, Json::object(), false); d.ok()) {
      out["plan"] = d->str();
      run.drafted = "frame";
    } else {
      VALTZ_LOG_WARN("plan", "no first draft of {}: {}", run.clip_name,
                     d.error().message);
    }
  }
  {
    std::lock_guard lk(_video_plan_mu);
    _video_plans[run.id] = run;
  }
  if (!run.shots_job) {
    // Found before: the summary may begin at once.
    ready = video_plan_next_(run.id);
  }
  out["summary"] = run.summary ? run.summary->str() : "";
  out["notes"] = run.notes;
  if (ready) {
    out["written"] = true;
  }
  post_("video-plan.started", JobId{}, {{"project", pid},
                                        {"clip", clip},
                                        {"run", run.id}});
  if (out.contains("plan")) {
    post_("video-plan.progress", JobId{},
          {{"project", pid}, {"clip", clip}, {"run", run.id},
           {"plan", out["plan"]}, {"scratch", run.scratch},
           {"waiting", video_plan_waiting_(run)}});
  }
  return out;
}

void
Controller::video_plan_job_finished_(JobId job, JobState st)
{
  std::vector<std::string> go;
  std::lock_guard step(_video_plan_step_mu);
  {
    std::lock_guard lk(_video_plan_mu);
    for (auto& [id, run] : _video_plans) {
      const bool ok = st == JobState::Finished;
      if (run.shots_job == job) {
        run.shots_job.reset();
        if (!ok) {
          run.failed = st == JobState::Cancelled ? "stopped" : "failed";
        }
        go.push_back(id);
      } else if (run.separate_job == job) {
        run.separate_job.reset();
        if (!ok) {
          run.vocals.reset();
          run.notes.emplace_back(
              "The music was not taken out before listening: the "
              "separation did not finish.");
        }
        go.push_back(id);
      } else if (run.transcript_job == job) {
        run.transcript_job.reset();
        if (!ok) {
          run.transcript.reset();
          run.notes.emplace_back("No transcript: Transcribe did not finish.");
        }
        go.push_back(id);
      } else if (run.beats_job == job) {
        run.beats_job.reset();
        if (!ok) {
          run.beats.reset();
          run.notes.emplace_back("No tempo: Detect Beats did not finish.");
        }
        go.push_back(id);
      } else if (run.summary_job == job) {
        run.summary_job.reset();
        if (!ok) {
          run.summary.reset();
          run.notes.emplace_back(
              "No shot descriptions: Summarize Video did not finish.");
        }
        go.push_back(id);
      }
    }
  }
  for (const auto& id : go) {
    (void)video_plan_next_(id);
  }
}

bool
Controller::video_plan_next_(const std::string& id)
{
  std::lock_guard step(_video_plan_step_mu);
  VideoPlanRun run;
  {
    std::lock_guard lk(_video_plan_mu);
    auto it = _video_plans.find(id);
    if (it == _video_plans.end()) {
      return false;
    }
    run = it->second;
  }
  const auto store = [&] {
    std::lock_guard lk(_video_plan_mu);
    if (auto it = _video_plans.find(id); it != _video_plans.end()) {
      it->second = run;
    }
  };
  const auto drop = [&] {
    std::lock_guard lk(_video_plan_mu);
    _video_plans.erase(id);
  };
  if (!run.failed.empty()) {
    drop();
    video_plan_drop_draft_(run);
    const Error e = make_error(Code::Engine, msg::kPlanFromVideoNoShots,
                               {{"name", run.clip_name},
                                {"why", run.failed}});
    post_("video-plan.failed", JobId{},
          {{"project", run.project}, {"clip", run.clip},
           {"run", id}, {"message", e.message},
           {"refused", message_fields(e)}});
    return false;
  }
  if (run.shots_job) {
    return false;  // the shots first
  }
  project::Project* p = project(run.project);
  if (!p) {
    drop();
    return false;
  }
  const Json shots = outputs_of(*p, run.shots, "shots");
  // What is said, from the voice apart once the separator has made it
  // (or from the whole, where it did not).
  if (run.separate && !run.transcribe_asked && !run.separate_job &&
      !run.transcript) {
    run.transcribe_asked = true;
    AssetOpRequest req;
    req.project = run.project;
    req.asset = run.clip;
    req.operation = "transcribe";
    if (run.vocals) {
      req.options["voice"] = run.vocals->str();
    }
    CoreWrites core;
    auto r = run_asset_operation(std::move(req));
    if (r.ok()) {
      run.transcript = r->made.front();
      run.transcript_job = r->job;
      if (run.scratch) {
        (void)mark_scratch(run.project, *run.transcript, true);
      }
    } else {
      run.notes.push_back(std::format("No transcript: {}",
                                      r.error().message));
    }
    store();
  }
  // The summary, cut where the shots begin, now they are known.
  if (run.summarize && !run.summary && !run.summary_asked) {
    run.summary_asked = true;
    Json cuts = Json::array();
    const media::Shots s = media::shots_from_json(shots);
    double shortest = 1e9;
    for (std::size_t i = 0; i < s.shots.size(); ++i) {
      if (i > 0) {
        cuts.push_back(s.shots[i].start);
      }
      shortest = std::min(shortest, s.shots[i].end - s.shots[i].start);
    }
    AssetOpRequest req;
    req.project = run.project;
    req.asset = run.clip;
    req.operation = "summarize";
    req.options = {{"cuts", std::move(cuts)},
                   {"prompt", "shots"},
                   {"language", run.language}};
    // As often as Plan Writing says; Auto, two frames of the shortest
    // shot (never more than four a second, or fewer than one in two
    // seconds). As large as it says, else as the Video Summary does.
    if (_plan_every_frames > 0) {
      req.options["every_frames"] = _plan_every_frames;
    } else if (_plan_every > 0) {
      req.options["every"] = _plan_every;
    } else if (shortest < 1e8) {
      req.options["every"] = std::clamp(shortest / 2.0, 0.25, 2.0);
    }
    if (!_plan_size.empty()) {
      req.options["size"] = _plan_size;
    }
    CoreWrites core;
    auto r = run_asset_operation(std::move(req));
    if (r.ok()) {
      run.summary = r->made.front();
      run.summary_job = r->job;
      if (run.scratch) {
        (void)mark_scratch(run.project, *run.summary, true);
      }
    } else {
      run.notes.push_back(std::format("No shot descriptions: {}",
                                      r.error().message));
    }
    store();
  }
  // Its PEOPLE, once the shots are in: cut from the clip, each shown to
  // a model that sees, which names them.
  // First, the same people across shots made one.
  const bool told = run.summary || !run.summarize || run.summary_asked;
  if (!run.merge_asked && told) {
    run.merge_asked = true;
    video_plan_merge_(run, shots, *p);
    store();
  }
  if (!run.people_asked && run.merge_asked && !run.merging && told) {
    run.people_asked = true;
    video_plan_people_(run, shots, *p);
    store();
  }
  // Each shot's action rewritten naming them, once they are named and
  // each shot told -- and the places it is set in named (with no one in
  // it too).
  if (!run.rewrite_asked && run.people_asked && run.naming == 0 &&
      !run.summary_job && run.summary) {
    run.rewrite_asked = true;
    assist::VideoReading in;
    in.shots = media::shots_from_json(shots);
    in.summary = outputs_of(*p, run.summary, "summary");
    in.subjects = run.subjects;
    in.language = run.plan_language;
    // The model that told each shot (it is here and it reads), else the
    // helper.
    const models::ModelEntry* helper = nullptr;
    if (auto sa = p->asset(*run.summary); sa.ok()) {
      if (auto r = p->recipe(sa->recipe); r.ok()) {
        helper = _catalog.find(r->model);
      }
    }
    if (!helper || _store->info(*helper).state !=
                       models::InstallState::Installed) {
      helper = assistant_model();
    }
    if (helper && !in.summary.is_null()) {
      run.rewriting = true;
      const std::size_t n = in.shots.shots.size();
      const auto counts = assist::moments_asked(in);
      auto job = submit_micro_(
          JobId::make(), "Write the plan's actions",
          assist::actions_request(in), {}, 640 * static_cast<int>(n) + 768,
          [this, id, n, counts](std::optional<std::string> r) {
            {
              std::lock_guard step(_video_plan_step_mu);
              std::lock_guard lk(_video_plan_mu);
              if (auto it = _video_plans.find(id); it != _video_plans.end()) {
                it->second.rewriting = false;
                if (r) {
                  it->second.actions = assist::actions_reply(*r, n, counts);
                  it->second.environments =
                      assist::environments_reply(*r, n);
                  it->second.lighting = assist::lighting_reply(*r, n);
                } else {
                  it->second.notes.emplace_back(
                      "The actions keep the summary's words: the helper "
                      "did not write them.");
                }
              }
            }
            video_plan_later_(id);
          },
          true, helper);
      if (!job.ok()) {
        run.rewriting = false;
        run.notes.push_back(std::format(
            "The actions keep the summary's words: {}", job.error().message));
      }
    }
    store();
  }
  if (run.transcript_job || run.summary_job || run.beats_job ||
      run.separate_job ||
      (run.separate && !run.transcribe_asked && !run.transcript) ||
      run.naming > 0 || run.rewriting || run.merging) {
    // A DRAFT of what is in: the planner opened on it, filling in as the
    // parts land -- laid again only when something new came.
    const std::string now = std::format(
        "{}{}{}{}{}{}{}{}{}", run.transcript && !run.transcript_job,
        run.summary && !run.summary_job, run.beats && !run.beats_job,
        run.subjects.size(), run.actions.size(), run.naming,
        run.rewriting, run.merging, run.environments.size());
    if (now != run.drafted) {
      run.drafted = now;
      auto draft = video_plan_write_(run, shots, false);
      if (draft.ok()) {
        post_("video-plan.progress", JobId{},
              {{"project", run.project}, {"clip", run.clip}, {"run", id},
               {"plan", draft->str()}, {"scratch", run.scratch},
               {"waiting", video_plan_waiting_(run)}});
      }
      store();
    }
    return false;
  }
  drop();
  auto made = video_plan_write_(run, shots, true);
  if (!made.ok()) {
    video_plan_drop_draft_(run);
    VALTZ_LOG_WARN("plan", "no plan from {}: {}", run.clip_name,
                   made.error().message);
    post_("video-plan.failed", JobId{},
          {{"project", run.project}, {"clip", run.clip}, {"run", id},
           {"message", made.error().message},
           {"refused", message_fields(made.error())}});
    return false;
  }
  post_("video-plan.made", JobId{},
        {{"project", run.project}, {"clip", run.clip}, {"run", id},
         {"plan", made->str()}, {"notes", run.notes},
         {"scratch", run.scratch}});
  return true;
}

Result<AssetId>
Controller::video_plan_write_(VideoPlanRun& run, const Json& shots,
                              bool final)
{
  CoreWrites core;
  // The first write a command of its own; the later ones join it while
  // nothing came between.
  project::Workspace* ws = workspace_(run.project);
  auto undo = run.plan_seq && ws
                  ? ws->undo().join(run.plan_seq)
                  : command_(run.project, "plan.from-video", run.clip, "");
  project::Project* p = project(run.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset src, p->asset(run.clip));
  assist::VideoReading in;
  in.name = run.name;
  in.shots = media::shots_from_json(shots);
  // One person where the model that sees found the re-identifier's two.
  assist::merge_people(in.shots, run.same);
  // A draft before the shots are in is the plan's frame alone: the
  // planner opened on it at once, filling in.
  if (in.shots.shots.empty() && final) {
    return make_error(Code::Engine, msg::kPlanFromVideoNoShots,
                      {{"name", run.clip_name}, {"why", "none found"}});
  }
  in.seconds = in.shots.seconds;
  int w = 0, h = 0;
  if (src.head > 0) {
    if (auto v = p->version(src.id, src.head); v.ok()) {
      w = v->info.frame.width;
      h = v->info.frame.height;
      if (v->info.duration.valid()) {
        in.seconds = std::max(in.seconds, v->info.duration.seconds());
      }
    }
  }
  const auto [pw, ph] = planned_size(w, h);
  in.width = run.width > 0 ? run.width : pw;
  in.height = run.height > 0 ? run.height : ph;
  in.fps = {24, 1};  // the rate the video models make
  in.transcript = outputs_of(*p, run.transcript, "transcript");
  in.summary = outputs_of(*p, run.summary, "summary");
  in.segment_seconds = run.segment_seconds;
  // Its people's pictures, made assets of the project (beside the plan).
  in.subjects = run.subjects;
  run.subject_pictures.resize(in.subjects.size());
  run.more_pictures.resize(in.subjects.size());
  // A picture imported into the project: tagged, in the tray with a run's.
  const auto taken = [&](const fs::path& file, const std::string& name,
                         const char* tag) -> std::string {
    auto got = import_taken_(run.project, file, name, "");
    if (!got.ok()) {
      return {};
    }
    (void)p->update_asset(*got, [tag](project::Asset& a) {
      a.tags.push_back(tag);
      return ok_status();
    });
    if (run.scratch) {
      (void)mark_scratch(run.project, *got, true);
    }
    return got->str();
  };
  for (std::size_t k = 0; k < in.subjects.size() && k < run.crops.size();
       ++k) {
    if (!run.subject_pictures[k].empty()) {
      in.subjects[k].picture = run.subject_pictures[k];
      in.subjects[k].more = run.more_pictures[k];
      continue;
    }
    // Pictured once named (a draft before shows a subject unnamed).
    if (run.crops[k].empty() || !fs::exists(run.crops[k]) ||
        (!final && run.naming > 0)) {
      continue;
    }
    const std::string name =
        in.subjects[k].name.empty() ? std::format("Person {}", k + 1)
                                    : in.subjects[k].name;
    const std::string got = taken(
        run.crops[k], std::format("{} ({})", name, run.clip_name), "subject");
    if (!got.empty()) {
      in.subjects[k].picture = got;
      run.subject_pictures[k] = got;
      // Its other views: a profile, the full body.
      if (k < run.more_crops.size()) {
        for (std::size_t m = 0; m < run.more_crops[k].size(); ++m) {
          const auto& f = run.more_crops[k][m];
          if (f.empty() || !fs::exists(f)) {
            continue;
          }
          const std::string more = taken(
              f, std::format("{}, {} ({})", name, f.stem().string(),
                             run.clip_name),
              "subject");
          if (!more.empty()) {
            run.more_pictures[k].push_back(more);
          }
        }
      }
      in.subjects[k].more = run.more_pictures[k];
    }
  }
  in.actions = run.actions;
  in.lighting = run.lighting;
  in.language = run.plan_language;
  // The words on screen in each shot: its middle frame read.
  const auto clip_file = src.head > 0 ? p->media_path(src.id, src.head)
                                      : Result<fs::path>(make_error(
                                            Code::NotFound, "drawn"));
  // The words on screen, read once, at the end (seconds of reading).
  if (final && (run.read_text || run.read_subtitles) && clip_file.ok()) {
    // Its SUBTITLES: the centred lines under the picture (in its bar, if
    // letterboxed), where each shows.
    auto subs = run.read_subtitles
                    ? media::subtitles_in_movie(
                          *clip_file, in.seconds, in.shots.area,
                          in.shots.fps > 0 ? in.shots.fps : 24)
                    : Result<std::vector<media::Subtitle>>(
                          std::vector<media::Subtitle>{});
    if (subs.ok()) {
      for (auto& st : *subs) {
        in.subtitles.push_back({st.start, st.end, std::move(st.text)});
      }
    } else {
      VALTZ_LOG_WARN("plan", "no subtitles read in {}: {}", run.clip_name,
                     subs.error().message);
    }
    for (const auto& sh : in.shots.shots) {
      if (!run.read_text) {
        break;
      }
      // The picture alone, the subtitles apart.
      auto words = media::text_in_movie(*clip_file,
                                        0.5 * (sh.start + sh.end),
                                        in.shots.area, true);
      if (!words.ok()) {
        VALTZ_LOG_WARN("plan", "no words read in {} at {:.2f} s: {}",
                       run.clip_name, 0.5 * (sh.start + sh.end),
                       words.error().message);
      }
      in.screen_text.push_back(words.ok() ? std::move(*words)
                                          : std::vector<std::string>{});
    }
  } else if (final && (run.read_text || run.read_subtitles)) {
    VALTZ_LOG_WARN("plan", "no words read in {}: {}", run.clip_name,
                   clip_file.error().message);
  }
  // Where it is set: the helper's places, else -- written at last
  // without them -- the shots' settings grouped; each one's frame, from its
  // longest shot where its people fill least, the picture alone (bars
  // left out), imported once. (Not in a draft before the helper's: a
  // grouping laid then replaced would leave its pictures behind.)
  if (!run.environments.empty() || final) {
    in.environments = !run.environments.empty()
                          ? run.environments
                          : assist::environments_by_setting(in.summary,
                                                            in.shots);
    for (std::size_t k = 0; k < in.environments.size(); ++k) {
      auto& env = in.environments[k];
      std::string key = env.name;
      for (const int i : env.shots) {
        key += "," + std::to_string(i);
      }
      if (auto it = run.environment_pictures.find(key);
          it != run.environment_pictures.end()) {
        env.picture = it->second;
        continue;
      }
      if (!clip_file.ok() || env.shots.empty()) {
        continue;
      }
      const media::Shot* longest = nullptr;
      for (const int i : env.shots) {
        if (i >= 0 && static_cast<std::size_t>(i) < in.shots.shots.size()) {
          const auto& sh = in.shots.shots[static_cast<std::size_t>(i)];
          if (!longest || sh.end - sh.start > longest->end - longest->start) {
            longest = &sh;
          }
        }
      }
      if (!longest) {
        continue;
      }
      std::error_code ec;
      fs::create_directories(run.dir, ec);
      const fs::path file = run.dir / std::format("place-{}.png", k + 1);
      if (!media::write_movie_crop(*clip_file,
                                   assist::environment_frame(*longest),
                                   in.shots.area, file, 768, 0,
                                   in.shots.area)
               .ok()) {
        continue;
      }
      env.picture = taken(
          file,
          std::format("{} ({})",
                      env.name.empty() ? std::format("Place {}", k + 1)
                                       : env.name,
                      run.clip_name),
          "environment");
      run.environment_pictures[key] = env.picture;
    }
  }
  // The music's tempo.
  if (const Json b = outputs_of(*p, run.beats, "beats"); b.is_object()) {
    in.bpm = jget(b, "bpm", jget(b, "tempo", 0.0));
  }
  const auto models = [this](const std::string& m) { return plan_model_(m); };
  VALTZ_ASSIGN(Json doc, assist::plan_from_video(in, models));
  Json made_from = {{"clip", run.clip.str()}};
  if (run.shots) {
    made_from["shots"] = run.shots->str();
  }
  if (run.transcript) {
    made_from["transcript"] = run.transcript->str();
  }
  if (run.summary) {
    made_from["summary"] = run.summary->str();
  }
  if (run.beats) {
    made_from["beats"] = run.beats->str();
  }
  doc["source"]["asset"] = run.clip.str();
  doc["source"]["made_from"] = std::move(made_from);
  doc["source"]["notes"] = run.notes;
  // Still being written: the planner says so (its parts to come).
  if (!final) {
    doc["source"]["writing"] = true;
  }
  if (run.plan && p->asset(*run.plan).ok()) {
    if (auto u = p->update_text(*run.plan, to_text(doc, 1)); !u.ok()) {
      return u.error();
    }
    post_("assets.changed", JobId{}, {{"project", run.project},
                                      {"asset", run.plan->str()},
                                      {"reason", "edited"}});
    return *run.plan;
  }
  VALTZ_ASSIGN(project::Asset made,
               p->add_text(AssetId::make().str(), to_text(doc, 1),
                           {assist::kPlanTag}));
  (void)p->rename_unique(made.id, run.name, 120);
  if (run.scratch) {
    VALTZ_TRY(mark_scratch(run.project, made.id, true));
  } else {
    file_plan_(*p, made.id);
  }
  run.plan = made.id;
  if (ws) {
    run.plan_seq = ws->undo().recording();
  }
  post_("assets.changed", JobId{}, {{"project", run.project},
                                    {"asset", made.id},
                                    {"reason", "added"}});
  return made.id;
}

void
Controller::video_plan_drop_draft_(VideoPlanRun& run)
{
  if (!run.plan) {
    return;
  }
  CoreWrites core;
  project::Workspace* ws = workspace_(run.project);
  auto undo = run.plan_seq && ws
                  ? ws->undo().join(run.plan_seq)
                  : command_(run.project, "plan.from-video", run.clip, "");
  if (project::Project* p = project(run.project)) {
    if (p->remove_asset(*run.plan).ok()) {
      post_("assets.changed", JobId{}, {{"project", run.project},
                                        {"asset", run.plan->str()},
                                        {"reason", "removed"}});
    }
  }
  run.plan.reset();
}

void
Controller::video_plan_later_(const std::string& id)
{
  std::lock_guard lk(_bg_mu);
  _bg.emplace_back([this, id] { (void)video_plan_next_(id); });
}

Controller::Captioner
Controller::video_plan_seer_(const VideoPlanRun& run, project::Project& p)
{
  Captioner who;
  if (run.summary) {
    if (auto sa = p.asset(*run.summary); sa.ok()) {
      if (auto r = p.recipe(sa->recipe); r.ok()) {
        const auto* m = _catalog.find(r->model);
        if (m && _store->info(*m).state == models::InstallState::Installed) {
          who = {m, true};
        }
      }
    }
  }
  if (!who.model) {
    who = captioner_();
  }
  return who;
}

void
Controller::video_plan_merge_(VideoPlanRun& run, const Json& shots,
                              project::Project& p)
{
  if (!run.people) {
    return;
  }
  const media::Shots read = media::shots_from_json(shots);
  if (!read.people) {
    return;
  }
  // Everyone seen a few frames, a glimpse too (a close-up's few frames of
  // one later seen whole): each one's best view shown at once.
  const auto seen = assist::people_of(read, 12, 4, 0.005);
  const Captioner who = video_plan_seer_(run, p);
  {
    std::set<std::int64_t> all;
    for (const auto& sh : read.shots) {
      for (const auto& q : sh.people) {
        all.insert(q.id);
      }
    }
    std::string who_where;
    for (std::size_t i = 0; i < read.shots.size(); ++i) {
      who_where += std::format(" | shot {}:", i + 1);
      for (const auto& q : read.shots[i].people) {
        who_where += std::format(" {}({}f,{:.3f})", q.id, q.frames, q.cover);
      }
    }
    std::string ids;
    for (const auto& c : seen) {
      ids += std::format(" {}", c.id);
    }
    VALTZ_LOG_INFO("video-plan", "the same people: {} candidates of {} "
                   "seen:{}{}", seen.size(), all.size(), ids, who_where);
  }
  if (seen.size() < 2 || !who.model) {
    return;
  }
  auto src = p.asset(run.clip);
  const auto file = src.ok() && src->head > 0
                        ? p.media_path(src->id, src->head)
                        : Result<fs::path>(make_error(Code::NotFound, ""));
  if (!file.ok()) {
    return;
  }
  std::error_code ec;
  fs::create_directories(run.dir, ec);
  std::vector<engine::JobInput> pictures;
  std::vector<std::int64_t> ids;
  for (std::size_t k = 0; k < seen.size(); ++k) {
    std::vector<std::pair<double, std::array<double, 4>>> views;
    for (const auto& v : seen[k].views) {
      views.emplace_back(v.at, v.box);
    }
    double at = seen[k].at;
    std::array<double, 4> box = seen[k].box;
    if (auto b = media::best_view(*file, views, read.area); b.ok()) {
      at = views[b->index].first;
      box = views[b->index].second;
    }
    // Room round them, the one meant outlined (others share a close-up).
    const fs::path f = run.dir / std::format("seen-{}.png", k + 1);
    if (!media::write_movie_crop(*file, at, box, f, 384, 0.3, read.area,
                                 true)
             .ok()) {
      continue;
    }
    pictures.push_back({"image", f, {}, {}});
    ids.push_back(seen[k].id);
  }
  if (ids.size() < 2) {
    return;
  }
  run.merging = true;
  const std::string id = run.id;
  auto job = submit_micro_(
      JobId::make(), "Find the same people in the clip",
      assist::same_people_request(ids.size()), std::move(pictures), 2048,
      [this, id, ids, read](std::optional<std::string> r) {
        {
          std::lock_guard step(_video_plan_step_mu);
          std::lock_guard lk(_video_plan_mu);
          if (auto it = _video_plans.find(id); it != _video_plans.end()) {
            it->second.merging = false;
            if (r) {
              it->second.same = assist::same_people_reply(*r, ids, read);
              for (const auto& [a, b] : it->second.same) {
                VALTZ_LOG_INFO("video-plan", "person {} is person {}", a, b);
              }
            }
          }
        }
        video_plan_later_(id);
      },
      who.helper, who.helper ? who.model : nullptr);
  if (!job.ok()) {
    run.merging = false;
  }
}

void
Controller::video_plan_people_(VideoPlanRun& run, const Json& shots,
                               project::Project& p)
{
  // Why a plan has no subjects, said in its notes.
  if (!run.people) {
    return;  // turned off (Settings › Agentic Helper › Plan Writing)
  }
  media::Shots read = media::shots_from_json(shots);
  assist::merge_people(read, run.same);
  if (!read.people) {
    run.notes.emplace_back(
        "No subjects: no person re-identifier here (download PersonViT "
        "MSMT17 ViT-B in Settings > Capabilities > Pose Estimation).");
    return;
  }
  const auto seen = assist::people_of(read);
  if (seen.empty()) {
    run.notes.emplace_back(
        "No subjects: no one is on screen long enough to be one.");
    return;
  }
  auto src = p.asset(run.clip);
  const auto file = src.ok() && src->head > 0
                        ? p.media_path(src->id, src->head)
                        : Result<fs::path>(make_error(Code::NotFound, ""));
  std::error_code ec;
  fs::create_directories(run.dir, ec);
  // Shown to the model that watched the clip for its summary (it sees),
  // else whoever captions pictures here.
  const Captioner who = video_plan_seer_(run, p);
  run.more_crops.assign(seen.size(), {});
  for (std::size_t k = 0; k < seen.size(); ++k) {
    assist::VideoSubject sj;
    sj.person = seen[k].id;
    sj.name = std::format("Person {}", k + 1);
    run.subjects.push_back(sj);
    fs::path crop;
    if (file.ok()) {
      crop = run.dir / std::format("person-{}.png", k + 1);
      // Their best view: a sharp face, facing, of a fair size -- else the
      // largest box -- cut within the picture (no bars, no subtitles).
      double at = seen[k].at;
      std::array<double, 4> box = seen[k].box;
      std::vector<std::pair<double, std::array<double, 4>>> views;
      for (const auto& v : seen[k].views) {
        views.emplace_back(v.at, v.box);
      }
      if (auto b = media::best_view(*file, views, read.area); b.ok()) {
        at = views[b->index].first;
        box = views[b->index].second;
        VALTZ_LOG_INFO("video-plan", "person {}: view {} of {} at {:.2f} s, "
                       "face {} ({:.2f})", seen[k].id, b->index,
                       views.size(), at, b->face, b->quality);
      }
      // Their views of other kinds where the clip shows them: a face
      // close-up (the first picture, in the best view's place), a
      // profile, the full body -- each cut apart.
      double aspect = 0;
      const auto looks = media::view_looks(*file, views, read.area, &aspect);
      const media::SubjectViews kinds =
          media::subject_views(looks, read.area, aspect);
      double cut_margin = 0.12;
      if (kinds.close) {
        at = views[kinds.close->index].first;
        box = kinds.close->face_box;
        cut_margin = 0.6;
      }
      if (!media::write_movie_crop(*file, at, box, crop, 512, cut_margin,
                                   read.area)
               .ok()) {
        crop.clear();
      }
      const fs::path more = run.dir / std::format("person-{}", k + 1);
      fs::create_directories(more, ec);
      if (kinds.profile) {
        const fs::path f = more / "profile.png";
        if (media::write_movie_crop(*file, views[kinds.profile->index].first,
                                    kinds.profile->face_box, f, 512, 0.6,
                                    read.area)
                .ok()) {
          run.more_crops[k].push_back(f);
        }
      }
      if (kinds.body) {
        const fs::path f = more / "full body.png";
        if (media::write_movie_crop(*file, views[kinds.body->index].first,
                                    kinds.body->box, f, 768, 0.06,
                                    read.area)
                .ok()) {
          run.more_crops[k].push_back(f);
        }
      }
      VALTZ_LOG_INFO("video-plan", "person {}: close-up {} profile {} full "
                     "body {}", seen[k].id, kinds.close.has_value(),
                     kinds.profile.has_value(), kinds.body.has_value());
    }
    run.crops.push_back(crop);
    if (crop.empty() || !who.model) {
      continue;
    }
    ++run.naming;
    const std::string id = run.id;
    auto job = submit_micro_(
        JobId::make(), "Name a person in the clip",
        assist::person_request(run.plan_language),
        {{"image", crop, {}, {}}}, 120,
        [this, id, k](std::optional<std::string> r) {
          {
            std::lock_guard step(_video_plan_step_mu);
            std::lock_guard lk(_video_plan_mu);
            if (auto it = _video_plans.find(id); it != _video_plans.end()) {
              auto& run = it->second;
              --run.naming;
              if (r && k < run.subjects.size()) {
                auto [name, look] = assist::person_reply(*r);
                if (!name.empty()) {
                  run.subjects[k].name = name;
                }
                run.subjects[k].look = look;
              }
            }
          }
          video_plan_later_(id);
        },
        who.helper, who.helper ? who.model : nullptr);
    if (!job.ok()) {
      --run.naming;
    }
  }
  if (!who.model) {
    run.notes.emplace_back(
        "The people are not named: no model here that sees pictures.");
  }
}

}
