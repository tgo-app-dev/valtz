// A clip's shots kept as data (media/shots.h) and a multi-shot plan laid
// on what was read of a clip (assist/video-plan.h, DESIGN §4ab).

#include "testing.h"

#include "valtz/assist/video-plan.h"
#include "valtz/media/frame-read.h"
#include "valtz/media/shots.h"

#include <string>

using namespace valtz;

namespace {

media::Shot
shot(double s, double e, const char* how, std::vector<std::string> words)
{
  media::Shot x;
  x.start = s;
  x.end = e;
  x.transition = how;
  x.camera.words = std::move(words);
  x.camera.measured = 1;
  return x;
}

}

// Kept and read back; told; bookmarks a shot each.
TEST(video_plan, shots_are_kept_told_and_bookmarked)
{
  media::Shots s;
  s.seconds = 9;
  s.fps = 24;
  s.shots = {shot(0, 4, "start", {"pan right"}),
             shot(4, 9, "dissolve", {"zoom in", "handheld"})};
  s.shots[1].transition_frames = 12;
  const Json j = media::to_json(s);
  const media::Shots back = media::shots_from_json(j);
  REQUIRE(back.shots.size() == 2);
  CHECK(back.seconds == 9 && back.fps == 24);
  CHECK(back.shots[1].transition == "dissolve");
  CHECK(back.shots[1].transition_frames == 12);
  CHECK(back.shots[1].camera.words ==
        (std::vector<std::string>{"zoom in", "handheld"}));
  const std::string text = media::shots_text("clip", s);
  CHECK(text.find("2 shots over 9.00 s") != std::string::npos);
  CHECK(text.find("0:04.000-0:09.000 (5.00 s), after a dissolve -- "
                  "zoom in, handheld") != std::string::npos);
  const auto marks = media::bookmarks_from_shots(j);
  REQUIRE(marks.size() == 2);
  CHECK(marks[0].kind == media::Bookmark::Kind::Scene);
  CHECK(marks[1].start == 4 && marks[1].end == 9);
  CHECK(marks[1].text == "Shot 2: zoom in, handheld");
  // The stage's beat: a shot, or not.
  media::Shot one;
  CHECK(!media::shot_from_beat({{"kind", "progress"}, {"end", 3.0}}, one));
  CHECK(media::shot_from_beat({{"kind", "shot"}, {"start", 1.0},
                               {"end", 2.0}}, one));
}

TEST(video_plan, sounds_heard_go_on_their_tracks)
{
  using assist::sound_track_of;
  CHECK(sound_track_of("Speech", 2) == "");
  CHECK(sound_track_of("Male speech, man speaking", 3) == "");
  CHECK(sound_track_of("Music", 1) == "music");
  CHECK(sound_track_of("Acoustic guitar", 1) == "music");
  CHECK(sound_track_of("Rain on surface", 1) == "ambience");
  CHECK(sound_track_of("Door", 1) == "foley");
  CHECK(sound_track_of("Hum", 9) == "ambience");
}

// The plan: an action and a camera block a shot, dialogue a line, sounds
// on their tracks, segments of whole shots within the most a segment
// makes -- a shot longer than that cut into equal parts.
TEST(video_plan, a_plan_is_laid_on_a_clips_shots)
{
  assist::VideoReading in;
  in.name = "Fox plan";
  in.fps = {24, 1};
  in.width = 848;
  in.height = 480;
  in.seconds = 30;
  in.segment_seconds = 10;
  in.shots.seconds = 30;
  in.shots.shots = {shot(0, 4, "start", {"pan right"}),
                    shot(4, 8, "cut", {"static"}),
                    shot(8, 14, "cut", {}),
                    shot(14, 30, "fade", {})};
  in.summary = {{"scenes", Json::array({
                    {{"start", 0.0}, {"end", 4.0}, {"text", "A fox runs."}},
                    {{"start", 4.0}, {"end", 8.0}, {"text", "It stops."}},
                    {{"start", 8.0}, {"end", 14.0}, {"text", "Dusk."}},
                    {{"start", 14.0}, {"end", 30.0}, {"text", "Night."}}})},
                {"overall", "A fox's night."}};
  in.transcript = {
      {"lines", Json::array({{{"start", 1.0}, {"end", 2.5},
                              {"text", "Look at it go."}}})},
      {"events", Json::array({
           {{"start", 0.0}, {"end", 10.0}, {"label", "Speech"}},
           {{"start", 10.0}, {"end", 20.0}, {"label", "Music"}},
           {{"start", 19.8}, {"end", 30.0}, {"label", "Music"}},
           {{"start", 12.0}, {"end", 12.5}, {"label", "Door"}}})}};
  auto doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const Json& d = *doc;
  CHECK(jget<std::string>(d, "name", "") == "Fox plan");
  CHECK(jget(d, "width", 0) == 848 && jget(d, "height", 0) == 480);
  const Json acts = d["actions"];
  REQUIRE(acts.size() == 4);
  CHECK(jget<std::string>(acts[0], "text", "") == "A fox runs.");
  CHECK(jget<std::string>(acts[2], "text", "") == "Dusk.");
  CHECK(jget<std::int64_t>(acts[1], "start", 0) == 96);
  CHECK(jget<std::int64_t>(acts[3], "end", 0) == 720);
  for (const auto& a : acts) {
    CHECK(jget<std::string>(a, "shot", "") == "new");
  }
  // The camera: a block a shot with words (none measured, none).
  const Json cam = d["camera"];
  REQUIRE(cam.size() == 2);
  CHECK(jget<std::string>(cam[0], "text", "") == "pan right");
  CHECK(jget<std::string>(cam[1], "text", "") == "static");
  REQUIRE(d["dialogue"].size() == 1);
  CHECK(jget<std::int64_t>(d["dialogue"][0], "start", 0) == 24);
  // Speech the dialogue's; music heard twice in a row one block; a door.
  REQUIRE(d["music"].size() == 1);
  CHECK(jget<std::int64_t>(d["music"][0], "start", 0) == 240);
  CHECK(jget<std::int64_t>(d["music"][0], "end", 0) == 720);
  REQUIRE(d["foley"].size() == 1);
  CHECK(jget<std::string>(d["foley"][0], "text", "") == "door");
  // Segments: the first two shots (8 s) together, the third (6 s, 14 in
  // all past 10) apart, the 16 s one in two halves.
  const Json segs = d["segments"];
  REQUIRE(segs.size() == 4);
  CHECK(jget<std::int64_t>(segs[0], "end", 0) == 192);
  CHECK(jget<std::int64_t>(segs[1], "end", 0) == 336);
  CHECK(jget<std::int64_t>(segs[2], "end", 0) == 528);
  CHECK(jget<std::int64_t>(segs[3], "end", 0) == 720);
  CHECK(jget<std::string>(d, "story", "") == "A fox's night.");
  CHECK(jget(d["source"], "shots", 0) == 4);
  // Nothing but the shots: blocks with no words, the camera still told.
  in.summary = Json();
  in.transcript = Json();
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  CHECK((*doc)["actions"].size() == 4);
  CHECK(jget<std::string>((*doc)["actions"][0], "text", "x").empty());
  CHECK((*doc)["dialogue"].empty());
}

// A shot's lighting line comes apart from its description, on its own line
// or at its end.
TEST(video_plan, a_shots_lighting_comes_apart)
{
  auto [a, l] = assist::split_lighting(
      "A woman waits on a dock.\nShe smiles.\n**Lighting:** soft overcast "
      "daylight from the left.");
  CHECK(a == "A woman waits on a dock. She smiles.");
  CHECK(l == "soft overcast daylight from the left");
  auto [b, m] = assist::split_lighting("A fox runs. Lighting: moonlight.");
  CHECK(b == "A fox runs.");
  CHECK(m == "moonlight");
  // A line of its own in the middle: the lines either side kept.
  auto [d, o] = assist::split_lighting("A dock.\nLighting: dusk\nIt rains.");
  CHECK(d == "A dock. It rains.");
  CHECK(o == "dusk");
  auto [c, n] = assist::split_lighting("No light said.");
  CHECK(c == "No light said." && n.empty());
}

// The people across the shots, each once, by when they first appear; a
// glimpse left out. A model's replies read leniently.
TEST(video_plan, people_are_gathered_and_their_replies_read)
{
  media::Shots s;
  s.shots = {shot(0, 4, "start", {}), shot(4, 8, "cut", {}),
             shot(8, 12, "cut", {})};
  s.shots[0].people = {{7, 90, 0.9, 1.0, {0.1, 0.1, 0.3, 0.9}, 0, {}},
                       {9, 5, 0.05, 2.0, {0.5, 0.5, 0.6, 0.6}, 0, {}}};
  s.shots[1].people = {{3, 80, 0.8, 5.0, {0.2, 0.0, 0.8, 1.0}, 0, {}}};
  s.shots[2].people = {{7, 40, 0.4, 9.0, {0.0, 0.0, 0.9, 1.0}, 0, {}}};
  const auto p = assist::people_of(s);
  REQUIRE(p.size() == 2);
  CHECK(p[0].id == 7 && p[0].frames == 130);
  CHECK(p[0].at == 9.0);  // where largest
  CHECK(p[1].id == 3);
  // An extra on screen as long, a corner of the picture: no subject -- and
  // a person's views gathered from every shot.
  s.shots[1].people.push_back({11, 80, 0.8, 5.0, {0, 0, 0.1, 0.1}, 0.005,
                               {{5.0, {0, 0, 0.1, 0.1}}}});
  s.shots[0].people[0].views = {{1.0, {0.1, 0.1, 0.3, 0.9}}};
  s.shots[2].people[0].views = {{9.0, {0, 0, 0.9, 1}}, {10.0, {0, 0, 1, 1}}};
  const auto q = assist::people_of(s);
  REQUIRE(q.size() == 2);
  CHECK(q[0].id == 7 && q[1].id == 3);
  CHECK(q[0].views.size() == 3);
  const auto [name, look] = assist::person_reply(
      "Sure!\n```json\n{\"name\": \"Woman in green coat\", \"look\": "
      "\"Long brown hair.\"}\n```");
  CHECK(name == "Woman in green coat");
  CHECK(look == "Long brown hair.");
  CHECK(assist::person_reply("no idea").first.empty());
  const auto acts = assist::actions_reply(
      "{\"shots\": [\"<Person 1> runs.\", 3, \"It stops.\"]}", 4);
  REQUIRE(acts.size() == 4);
  CHECK(acts[0] == "<Person 1> runs.");
  CHECK(acts[1].empty() && acts[3].empty());
  CHECK(acts[2] == "It stops.");
}

// Subjects with their pictures in the row, their blocks over the shots
// they are in; actions naming them; lighting; the camera a phase a block;
// words on screen; the tempo on the music.
TEST(video_plan, subjects_lighting_phases_and_words_are_laid)
{
  assist::VideoReading in;
  in.name = "Dock";
  in.width = 848;
  in.height = 480;
  in.seconds = 12;
  in.shots.seconds = 12;
  in.shots.shots = {shot(0, 4, "start", {"pan right"}),
                    shot(4, 8, "cut", {"static"}),
                    shot(8, 12, "cut", {"zoom in"})};
  in.shots.shots[0].people = {{5, 90, 0.9, 1, {0, 0, 1, 1}, 0, {}}};
  in.shots.shots[2].people = {{5, 90, 0.9, 9, {0, 0, 1, 1}, 0, {}},
                              {8, 60, 0.6, 9, {0, 0, 1, 1}, 0, {}}};
  in.shots.shots[1].phases = {{4, 6, {"pan left"}}, {6, 8, {"static"}}};
  in.summary = {{"scenes", Json::array({
      {{"start", 0.0}, {"end", 4.0},
       {"text", "A man walks.\nLighting: low sun behind"}},
      {{"start", 4.0}, {"end", 8.0}, {"text", "A dock."}},
      {{"start", 8.0}, {"end", 12.0}, {"text", "Two talk."}}})}};
  in.subjects = {{5, "pic-a", "Man in hat", "A tall man in a hat.", {}},
                 {8, "", "Woman", "", {}}};
  in.actions = {"<Person 1> walks to the dock.", "",
                "<Person 1> talks to <Person 2>."};
  in.screen_text = {{}, {"OPEN DAILY"}, {}};
  in.subtitles = {{1.0, 2.5, "Where are we going"}, {9.0, 10.0, "Home"}};
  in.bpm = 112;
  in.transcript = {{"events", Json::array({{{"start", 0.0}, {"end", 12.0},
                                            {"label", "Music"}}})}};
  auto doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const Json d = *doc;
  // The row: the one picture; the subjects, the first naming it.
  REQUIRE(d["refs"].size() == 1);
  CHECK(jget<std::string>(d["refs"][0], "asset", "") == "pic-a");
  REQUIRE(d["subjects"].size() == 2);
  const Json& s1 = d["subjects"][0];
  const Json& s2 = d["subjects"][1];
  CHECK(jget<std::string>(s1, "name", "") == "Man in hat");
  REQUIRE(s1["blocks"].size() == 2);  // shots 1 and 3, not 2
  CHECK(jget<std::int64_t>(s1["blocks"][0], "start", -1) == 0);
  CHECK(jget<std::int64_t>(s1["blocks"][0], "end", -1) == 96);
  CHECK(jget<std::int64_t>(s1["blocks"][1], "start", -1) == 192);
  CHECK(jget<std::string>(s1["blocks"][0], "text", "")
            .starts_with("<valtz_ref_img_0> A tall man"));
  REQUIRE(s2["blocks"].size() == 1);
  CHECK(jget<std::int64_t>(s2["blocks"][0], "start", -1) == 192);
  {
    // Named in a shot's words where the re-identifier missed them (a
    // close-up's edge): in that shot too.
    assist::VideoReading named = in;
    named.actions[0] = "<Person 1> walks; <Person 2> watches at the edge.";
    auto d2 = assist::plan_from_video(named);
    REQUIRE_OK(d2);
    const Json& w = (*d2)["subjects"][1];
    REQUIRE(w["blocks"].size() == 2);
    CHECK(jget<std::int64_t>(w["blocks"][0], "start", -1) == 0);
    CHECK(jget<std::int64_t>(w["blocks"][0], "end", -1) == 96);
  }
  CHECK(jget<std::int64_t>(s2["blocks"][0], "end", -1) == 288);
  // Actions: the helper's words, tagged; the summary's where it gave none
  // -- with the words on screen.
  const std::string t1 = "<valtz_subject_" +
                         jget<std::string>(s1, "id", "") + ">";
  const std::string t2 = "<valtz_subject_" +
                         jget<std::string>(s2, "id", "") + ">";
  CHECK(jget<std::string>(d["actions"][0], "text", "") ==
        t1 + " walks to the dock.");
  CHECK(jget<std::string>(d["actions"][1], "text", "") ==
        "A dock. Words on screen: \"OPEN DAILY\".");
  CHECK(jget<std::string>(d["actions"][2], "text", "") ==
        t1 + " talks to " + t2 + ".");
  // Lighting where told; the camera: shot 2 in two phases.
  REQUIRE(d["lighting"].size() == 1);
  CHECK(jget<std::string>(d["lighting"][0], "text", "") == "low sun behind");
  REQUIRE(d["camera"].size() == 4);
  CHECK(jget<std::string>(d["camera"][1], "text", "") == "pan left");
  CHECK(jget<std::int64_t>(d["camera"][2], "start", -1) == 144);
  CHECK(jget<std::string>(d["music"][0], "text", "") ==
        "music, about 112 bpm");
  CHECK(jget(d["source"], "bpm", 0.0) == 112.0);
  // The subtitles on their own track, where they show; no action's.
  REQUIRE(d["subtitles"].size() == 2);
  CHECK(jget<std::int64_t>(d["subtitles"][0], "start", -1) == 24);
  CHECK(jget<std::int64_t>(d["subtitles"][0], "end", -1) == 60);
  CHECK(jget<std::string>(d["subtitles"][1], "text", "") == "Home");
  CHECK(jget<std::string>(d["actions"][0], "text", "").find("Where are") ==
        std::string::npos);
  // A subject in a shot the helper's words left out: said to be there.
  in.actions[2] = "<Person 1> waves.";
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  CHECK(jget<std::string>((*doc)["actions"][2], "text", "") ==
        t1 + " waves. " + t2 + " is there.");
  // With no words from the helper: the people named before the summary's.
  in.actions.clear();
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  CHECK(jget<std::string>((*doc)["actions"][2], "text", "") ==
        "<valtz_subject_" + jget<std::string>((*doc)["subjects"][0], "id", "") +
            "> and <valtz_subject_" +
            jget<std::string>((*doc)["subjects"][1], "id", "") +
            ">: Two talk.");
}

// Phases and people kept with the shots and read back.
TEST(video_plan, a_shots_phases_and_people_are_kept)
{
  media::Shots s;
  s.seconds = 8;
  s.people = true;
  s.shots = {shot(0, 8, "start", {"pan right", "static"})};
  s.shots[0].phases = {{0, 4, {"pan right"}}, {4, 8, {"static"}}};
  s.shots[0].people = {{2, 100, 0.5, 3.5, {0.1, 0.2, 0.3, 0.9}, 0.12,
                        {{1.5, {0.1, 0.2, 0.3, 0.9}}, {6, {0, 0, 1, 1}}}}};
  s.shots[0].camera.parallax = 0.31;
  s.area = {0, 0.12, 1, 0.88};
  const auto back = media::shots_from_json(media::to_json(s));
  REQUIRE(back.shots.size() == 1);
  CHECK(back.people);
  REQUIRE(back.shots[0].phases.size() == 2);
  CHECK(back.shots[0].phases[1].start == 4);
  CHECK(back.shots[0].phases[1].words.front() == "static");
  REQUIRE(back.shots[0].people.size() == 1);
  CHECK(back.shots[0].people[0].id == 2);
  CHECK(back.shots[0].people[0].box[3] == 0.9);
  CHECK(back.shots[0].camera.parallax == 0.31);
  CHECK(back.shots[0].people[0].cover == 0.12);
  REQUIRE(back.shots[0].people[0].views.size() == 2);
  CHECK(back.shots[0].people[0].views[1].at == 6);
  CHECK(back.shots[0].people[0].views[0].box[1] == 0.2);
  CHECK(back.area[1] == 0.12 && back.area[3] == 0.88);
  const std::string t = media::shots_text("c", s);
  CHECK(t.find("in turn: pan right (0:00.000-0:04.000); static") !=
        std::string::npos);
  CHECK(t.find("people: person 2 (50%)") != std::string::npos);
}

// A shot told in MOMENTS: read from its words, laid on it from its own
// start to the next's, the helper asked a line a moment -- and its action
// split there, the first a new shot, the rest within it.
TEST(video_plan, a_shots_action_is_split_at_its_moments)
{
  const auto t = assist::shot_told(
      "The sea; a woman is found.\nLighting: soft daylight\n**Moments:**\n"
      "- 0.0-5.2: Gulls fly over the sea.\n2. [5.2s - 9.0s] The woman comes "
      "into view.\n0:09-0:16 \xe2\x80\x93 She turns.\nShe smiles.");
  CHECK(t.prose == "The sea; a woman is found.");
  CHECK(t.light == "soft daylight");
  REQUIRE(t.moments.size() == 3);
  CHECK(t.moments[0].start == 0.0 && t.moments[0].end == 5.2);
  CHECK(t.moments[0].text == "Gulls fly over the sea.");
  CHECK(t.moments[1].start == 5.2 && t.moments[1].end == 9.0);
  CHECK(t.moments[1].text == "The woman comes into view.");
  CHECK(t.moments[2].start == 9.0 && t.moments[2].end == 16.0);
  CHECK(t.moments[2].text == "She turns. She smiles.");
  // split_lighting leaves them out.
  CHECK(assist::split_lighting("A dock.\nMoments:\n0-2: x\n2-4: y").first ==
        "A dock.");
  CHECK(assist::shot_told("No moments here.").moments.empty());

  // On a shot [20, 36): from its own start to the next's; times written
  // from the shot's start moved there; a moment too short joined to the
  // one before; one alone, none.
  auto on = assist::moments_on(t.moments, 20, 36);
  REQUIRE(on.size() == 3);
  CHECK(on[0].start == 20 && on[1].start == 25.2 && on[2].start == 29);
  CHECK(on[0].end == 25.2 && on[2].end == 36);
  on = assist::moments_on({{0, 3, "a"}, {3, 3.2, "b"}, {3.2, 6, "c"}}, 0, 6);
  REQUIRE(on.size() == 2);
  CHECK(on[0].text == "a b" && on[1].start == 3.2 && on[0].end == 3.2);
  CHECK(assist::moments_on({{0, 6, "a"}}, 0, 6).empty());
  CHECK(assist::moments_on({{0, 3, "a"}, {5.8, 6, "b"}}, 0, 6).empty());

  // Laid: shot 1 in two moments, the helper's lines naming the woman in
  // the second alone; shot 2 one action.
  assist::VideoReading in;
  in.name = "Sea";
  in.seconds = 12;
  in.shots.seconds = 12;
  in.shots.shots = {shot(0, 8, "start", {}), shot(8, 12, "cut", {})};
  in.shots.shots[0].people = {{5, 90, 0.9, 6, {0, 0, 1, 1}, 0, {}}};
  in.summary = {{"scenes", Json::array({
      {{"start", 0.0}, {"end", 8.0},
       {"text", "Gulls, then a woman.\nMoments:\n0.0-3.0: Gulls fly.\n"
                "3.0-8.0: A woman looks at the sea."}},
      {{"start", 8.0}, {"end", 12.0}, {"text", "A dock."}}})}};
  in.subjects = {{5, "", "Woman", "", {}}};
  const std::string ask = assist::actions_request(in);
  CHECK(ask.find("Moment 2 (3.0-8.0 s): A woman looks at the sea.") !=
        std::string::npos);
  CHECK(ask.find("Gulls, then a woman.") != std::string::npos);
  CHECK(ask.find("Moments:") == std::string::npos);
  in.actions = assist::actions_reply(
      "{\"shots\": [[\"Gulls fly over the sea.\", \"<Person 1> looks at the "
      "sea.\"], \"A dock.\"]}", 2);
  REQUIRE(in.actions.size() == 2);
  CHECK(in.actions[0] ==
        "Gulls fly over the sea.\n<Person 1> looks at the sea.");
  // Every moment in one FLAT list (Qwen4, 2026-12-21): put back shot by
  // shot, as each was asked -- not its first three taken as three shots.
  const std::vector<std::size_t> asked{2, 1};
  CHECK(assist::moments_asked(in) == asked);
  const auto flat = assist::actions_reply(
      "{\"shots\": [\"Gulls fly over the sea.\", \"<Person 1> looks at "
      "the sea.\", \"A dock.\"]}", 2, assist::moments_asked(in));
  CHECK(flat == in.actions);
  CHECK(assist::actions_reply(
            "{\"shots\": [\"a\", \"b\", \"c\"]}", 2, {1, 1})[0] == "a");
  // A shot in moments written TWICE -- its prose, then its moments
  // (Qwen4 in Chinese, 2026-12-21): the moments taken, the next shot
  // after them.
  const auto twice = assist::actions_reply(
      "{\"shots\": [\"Gulls, then a woman.\", [\"Gulls fly over the "
      "sea.\", \"<Person 1> looks at the sea.\"], \"A dock.\"]}", 2,
      assist::moments_asked(in));
  CHECK(twice == in.actions);
  // ...not where the list is not its moments' count.
  CHECK(assist::actions_reply(
            "{\"shots\": [\"p\", [\"x\"], \"d\"]}", 2, {2, 1})[0] == "p");
  auto doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const Json& acts = (*doc)["actions"];
  REQUIRE(acts.size() == 3);
  const std::string tag = "<valtz_subject_" +
      jget<std::string>((*doc)["subjects"][0], "id", "") + ">";
  CHECK(jget<std::string>(acts[0], "text", "") == "Gulls fly over the sea.");
  CHECK(jget<std::int64_t>(acts[0], "start", -1) == 0);
  CHECK(jget<std::int64_t>(acts[0], "end", -1) == 72);
  CHECK(jget<std::string>(acts[0], "shot", "") == "new");
  CHECK(jget<std::string>(acts[1], "text", "") == tag + " looks at the sea.");
  CHECK(jget<std::int64_t>(acts[1], "start", -1) == 72);
  CHECK(jget<std::int64_t>(acts[1], "end", -1) == 192);
  CHECK(jget<std::string>(acts[1], "shot", "") == "append");
  CHECK(jget<std::string>(acts[2], "shot", "") == "new");
  // The helper's lines not one a moment: the summary's moments, the
  // people said there in the last.
  in.actions[0] = "<Person 1> looks at the sea.";
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  REQUIRE((*doc)["actions"].size() == 3);
  CHECK(jget<std::string>((*doc)["actions"][0], "text", "") == "Gulls fly.");
  CHECK(jget<std::string>((*doc)["actions"][1], "text", "") ==
        "A woman looks at the sea. " + tag + " is there.");
  // Only a GLIMPSE of her beside another who fills the shot: not said.
  in.subjects.push_back({6, "", "Man", "", {}});
  in.shots.shots[0].people = {{6, 90, 0.9, 6, {0, 0, 1, 1}, 0.6, {}},
                              {5, 30, 0.3, 6, {0, 0, 0.1, 1}, 0.04, {}}};
  in.actions[0] = "<Person 2> looks at the sea.";
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const std::string man = "<valtz_subject_" +
      jget<std::string>((*doc)["subjects"][1], "id", "") + ">";
  CHECK(jget<std::string>((*doc)["actions"][1], "text", "") ==
        "A woman looks at the sea. " + man + " is there.");
}

// Where a clip is set: each shot's Setting read; the helper's PLACES read
// (each shot in one, in order); without them, the shots grouped by their
// settings; laid as ENVIRONMENT tracks over the shots seen there, each
// one's frame in the row after the subjects' pictures -- a subject's other
// views beside its first.
TEST(video_plan, environments_and_a_subjects_views_are_laid)
{
  const auto t = assist::shot_told(
      "A deck.\nLighting: soft daylight\nSetting: the bow of a ship at "
      "sea.\nMoments:\n0-2: a\n2-4: b");
  CHECK(t.setting == "the bow of a ship at sea");
  CHECK(t.prose == "A deck.");
  CHECK(t.moments.size() == 2);

  assist::VideoReading in;
  in.name = "Ship";
  in.seconds = 12;
  in.shots.seconds = 12;
  in.shots.shots = {shot(0, 4, "start", {}), shot(4, 8, "cut", {}),
                    shot(8, 12, "cut", {})};
  in.shots.shots[0].people = {{5, 90, 0.9, 1, {0, 0, 1, 1}, 0, {}}};
  in.summary = {{"scenes", Json::array({
      {{"start", 0.0}, {"end", 4.0},
       {"text", "Sea.\nSetting: the bow of a ship"}},
      {{"start", 4.0}, {"end", 8.0},
       {"text", "A cabin.\nSetting: a dim cabin"}},
      {{"start", 8.0}, {"end", 12.0},
       {"text", "Deck again.\nSetting: the bow of a ship"}}})}};
  // The helper asked for them with the actions, each shot's setting told.
  in.subjects = {{5, "", "Woman", "", {}}};
  const std::string ask = assist::actions_request(in);
  CHECK(ask.find("  Setting: a dim cabin") != std::string::npos);
  CHECK(ask.find("\"environments\"") != std::string::npos);
  // Its reply: a shot twice, a number past the shots, a place with no
  // shot -- each left out; in order of first shot.
  auto envs = assist::environments_reply(
      "{\"shots\": [\"a\", \"b\", \"c\"], \"environments\": ["
      "{\"name\": \"Cabin\", \"look\": \"A dim cabin.\", \"shots\": [2]},"
      "{\"name\": \"Bow deck\", \"look\": \"The bow.\", \"shots\": [3, 1, 2, "
      "9]},{\"name\": \"Nowhere\", \"shots\": []}]}", 3);
  REQUIRE(envs.size() == 2);
  CHECK(envs[0].name == "Bow deck");
  CHECK((envs[0].shots == std::vector<int>{0, 2}));
  CHECK(envs[1].name == "Cabin");
  CHECK((envs[1].shots == std::vector<int>{1}));
  // Shots written as objects -- a description, or its moments -- read.
  const auto objs = assist::actions_reply(
      "{\"shots\": [{\"shot_number\": 1, \"description\": \"A sails.\"},"
      "{\"description\": [\"B one\", {\"text\": \"B two\"}]}, 7]}", 3);
  REQUIRE(objs.size() == 3);
  CHECK(objs[0] == "A sails.");
  CHECK(objs[1] == "B one\nB two");
  CHECK(objs[2].empty());
  // Without it: grouped by the settings' words -- one place told in
  // other words one (the bow's again, as a "ship's bow deck"), its name the
  // place before what is said of it.
  in.summary["scenes"][2]["text"] =
      "Deck again.\nSetting: the open bow deck of a ship, with rope coils";
  in.summary["scenes"][0]["text"] =
      "Sea.\nSetting: the bow of a ship, with railings and a hazy sea";
  const auto by = assist::environments_by_setting(in.summary, in.shots);
  REQUIRE(by.size() == 2);
  CHECK((by[0].shots == std::vector<int>{0, 2}));
  CHECK(by[0].name == "Bow of a ship");
  CHECK(by[1].name == "A dim cabin");
  // A long one cut at a word.
  in.summary["scenes"][1]["text"] =
      "C.\nSetting: an enormous vaulted subterranean reading room lit by "
      "lamps";
  const auto cut = assist::environments_by_setting(in.summary, in.shots);
  REQUIRE(cut.size() == 2);
  CHECK(cut[1].name == "An enormous vaulted");

  // Laid: the subject's picture and its two views, then the places'.
  in.subjects = {{5, "pic-a", "Woman", "A woman.", {"pic-b", "pic-c"}}};
  envs[0].picture = "env-a";
  in.environments = envs;
  auto doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const Json& d = *doc;
  REQUIRE(d["refs"].size() == 4);
  CHECK(jget<std::string>(d["refs"][1], "asset", "") == "pic-b");
  CHECK(jget<std::string>(d["refs"][3], "asset", "") == "env-a");
  REQUIRE(d["subjects"].size() == 3);
  CHECK(jget<std::string>(d["subjects"][0]["blocks"][0], "text", "")
            .starts_with("<valtz_ref_img_0> <valtz_ref_img_1> "
                         "<valtz_ref_img_2> A woman."));
  const Json& bow = d["subjects"][1];
  CHECK(jget<std::string>(bow, "kind", "") == "environment");
  CHECK(jget<std::string>(bow, "name", "") == "Bow deck");
  REQUIRE(bow["blocks"].size() == 2);
  CHECK(jget<std::int64_t>(bow["blocks"][0], "start", -1) == 0);
  CHECK(jget<std::int64_t>(bow["blocks"][0], "end", -1) == 96);
  CHECK(jget<std::int64_t>(bow["blocks"][1], "start", -1) == 192);
  CHECK(jget<std::string>(bow["blocks"][0], "text", "")
            .starts_with("<valtz_ref_img_3> The bow."));
  const Json& cabin = d["subjects"][2];
  REQUIRE(cabin["blocks"].size() == 1);
  CHECK(jget<std::int64_t>(cabin["blocks"][0], "start", -1) == 96);
  CHECK(jget<std::string>(cabin["blocks"][0], "text", "") == "A dim cabin.");

  // Its frame: where the shot's people fill least.
  media::Shot sh = shot(0, 10, "start", {});
  sh.people = {{1, 100, 1, 1, {0, 0, 1, 1}, 0,
                {{1.0, {0, 0, 1, 1}}, {3.0, {0, 0, 1, 1}},
                 {5.0, {0, 0, 0.5, 0.5}}, {7.0, {0, 0, 0.2, 0.2}},
                 {9.0, {0, 0, 1, 1}}}}};
  CHECK(assist::environment_frame(sh) == 7.0);
  CHECK(assist::environment_frame(shot(2, 6, "cut", {})) == 2.4);
}

// The same person the re-identifier told apart: the model's groups read
// -- never two seen in one shot, each once -- mapped to the first; the
// shots' people merged so.
TEST(video_plan, the_same_people_are_made_one)
{
  media::Shots s;
  s.shots = {shot(0, 4, "start", {}), shot(4, 8, "cut", {})};
  s.shots[0].people = {{1, 40, 0.4, 1, {0, 0, 0.3, 0.3}, 0.2,
                        {{1.0, {0, 0, 0.3, 0.3}}}},
                       {2, 30, 0.3, 2, {0.5, 0, 0.8, 0.3}, 0.2,
                        {{1.2, {0.5, 0, 0.8, 0.3}}}}};
  s.shots[1].people = {{3, 60, 0.6, 5, {0, 0, 0.5, 1}, 0.3,
                        {{5.0, {0, 0, 0.5, 1}}}},
                       {4, 20, 0.2, 6, {0.6, 0, 1, 1}, 0.1, {}}};
  const std::vector<std::int64_t> ids{1, 2, 3, 4};
  CHECK(!assist::same_people_request(4).empty());
  // 1 and 3 one person; 1 and 2 seen at once, so not; 4 alone; 3 and 4
  // in one shot but apart in time (a track broken): one.
  s.shots[1].people[1].at = 7.5;
  auto same = assist::same_people_reply(
      "```json\n{\"same\": [[1, 2, 3], [4], [3, 4]]}\n```", ids, s);
  REQUIRE(same.size() == 1);
  CHECK(same.at(3) == 1);
  const auto first = same;
  same = assist::same_people_reply("{\"same\": [[3, 4]]}", ids, s);
  REQUIRE(same.size() == 1);
  CHECK(same.at(4) == 3);
  // Their times overlapping in a shot: two.
  s.shots[1].people[1].at = 5.1;
  CHECK(assist::same_people_reply("{\"same\": [[3, 4]]}", ids, s).empty());
  // ... unless one is a GLIMPSE beside the other -- an arm at the
  // frame's edge, under a tenth of the picture and a fifth of what the
  // other fills: the model's word taken (a lying girl and a sliver of
  // her, 2026-12-21). Not where it fills more.
  s.shots[1].people[1].cover = 0.05;
  same = assist::same_people_reply("{\"same\": [[3, 4]]}", ids, s);
  REQUIRE(same.size() == 1);
  CHECK(same.at(4) == 3);
  s.shots[1].people[1].cover = 0.08;
  CHECK(assist::same_people_reply("{\"same\": [[3, 4]]}", ids, s).empty());
  // Nor where it fills a tenth of the picture or more, however much
  // the other fills.
  s.shots[1].people[0].cover = 0.95;
  s.shots[1].people[1].cover = 0.15;
  CHECK(assist::same_people_reply("{\"same\": [[3, 4]]}", ids, s).empty());
  s.shots[1].people[0].cover = 0.3;
  s.shots[1].people[1].cover = 0.1;
  CHECK(assist::same_people_reply("no", ids, s).empty());
  assist::merge_people(s, first);
  REQUIRE(s.shots[1].people.size() == 2);
  CHECK(s.shots[1].people[0].id == 1);
  CHECK(s.shots[1].people[0].frames == 60);
  // Twice in one shot, after a merge: one entry, summed, views joined.
  s.shots[0].people[1].id = 9;
  assist::merge_people(s, {{9, 1}});
  REQUIRE(s.shots[0].people.size() == 1);
  CHECK(s.shots[0].people[0].frames == 70);
  CHECK(s.shots[0].people[0].views.size() == 2);
  const auto seen = assist::people_of(s, 6, 1, 0);
  REQUIRE(!seen.empty());
  CHECK(seen[0].id == 1);
}

// A subject's views of each kind: a facing close-up, a profile, the full
// body -- each only where it is there, the best of its kind.
TEST(video_plan, a_subjects_views_are_chosen_by_kind)
{
  using media::ViewLook;
  const std::array<double, 4> all{0, 0, 1, 1};
  std::vector<ViewLook> looks;
  // 0: a medium shot, facing, the face small.
  looks.push_back({0, {0.3, 0.2, 0.6, 0.9}, true, {0.4, 0.25, 0.5, 0.38},
                   0.1, 0.8});
  // 1: a close-up, facing.
  looks.push_back({1, {0.1, 0, 0.9, 1}, true, {0.3, 0.1, 0.7, 0.6}, 0.2,
                   0.7});
  // 2: a profile.
  looks.push_back({2, {0.1, 0, 0.9, 1}, true, {0.3, 0.1, 0.55, 0.5}, 1.2,
                   0.3});
  // 3: the whole figure, standing, in frame.
  looks.push_back({3, {0.45, 0.1, 0.55, 0.9}, false, {}, 0, 0});
  // 4: a figure cut by the frame's foot.
  looks.push_back({4, {0.4, 0.05, 0.6, 1.0}, false, {}, 0, 0});
  auto v = media::subject_views(looks, all, 16.0 / 9);
  REQUIRE(v.close);
  CHECK(v.close->index == 1);
  REQUIRE(v.profile);
  CHECK(v.profile->index == 2);
  REQUIRE(v.body);
  CHECK(v.body->index == 3);
  // None of a kind there: none.
  looks.resize(1);
  v = media::subject_views(looks, all, 16.0 / 9);
  CHECK(!v.close && !v.profile && !v.body);
  // A lying figure (wider than tall) is no standing body.
  looks = {{0, {0.1, 0.2, 0.9, 0.75}, false, {}, 0, 0}};
  CHECK(!media::subject_views(looks, all, 16.0 / 9).body);
}

// IN CHINESE (Plan Writing's language "zh"): the people and places named,
// the actions and lighting asked for so and taken; the camera told as a
// crew says it; the plan's own few words so -- what is said as said.
TEST(video_plan, a_plan_is_written_in_chinese)
{
  // Asked for: the person's words, the actions with each shot's lighting.
  CHECK(assist::person_request().find("Chinese") == std::string::npos);
  CHECK(assist::person_request("zh").find("Simplified Chinese") !=
        std::string::npos);
  assist::VideoReading in;
  in.name = "Dock";
  in.seconds = 8;
  in.shots.seconds = 8;
  in.shots.shots = {shot(0, 4, "start", {"pan right", "handheld"}),
                    shot(4, 8, "cut", {"dolly in"})};
  in.shots.shots[1].people = {{5, 90, 0.9, 5, {0, 0, 1, 1}, 0, {}},
                              {8, 60, 0.6, 5, {0, 0, 1, 1}, 0, {}}};
  in.summary = {{"scenes", Json::array({
      {{"start", 0.0}, {"end", 4.0},
       {"text", "A man walks.\nLighting: low sun behind"}},
      {{"start", 4.0}, {"end", 8.0}, {"text", "Two talk."}}})}};
  in.subjects = {{5, "", "戴帽子的男人", "", {}}, {8, "", "", "", {}}};
  const std::string en = assist::actions_request(in);
  CHECK(en.find("Simplified Chinese") == std::string::npos);
  CHECK(en.find("Lighting: low sun") == std::string::npos);  // not asked
  in.language = "zh";
  const std::string zh = assist::actions_request(in);
  CHECK(zh.find("SIMPLIFIED CHINESE") != std::string::npos);
  CHECK(zh.find("  Lighting: low sun behind") != std::string::npos);
  CHECK(zh.find("\"lighting\"") != std::string::npos);
  // Its reply's lighting read, a line a shot; none given, "".
  const auto light = assist::lighting_reply(
      R"({"shots": ["走", "谈"], "lighting": ["身后低垂的夕阳", ""]})", 2);
  REQUIRE(light.size() == 2);
  CHECK(light[0] == "身后低垂的夕阳");
  CHECK(light[1].empty());
  CHECK(assist::lighting_reply("no json", 2) ==
        std::vector<std::string>(2));

  in.actions = {"一个男人走向码头。", "<Person 1> 挥手。"};
  in.lighting = light;
  in.screen_text = {{"OPEN DAILY"}, {}};
  auto doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  const Json d = *doc;
  // The lighting the helper's; the camera a crew's words.
  REQUIRE(d["lighting"].size() == 1);
  CHECK(jget<std::string>(d["lighting"][0], "text", "") == "身后低垂的夕阳");
  REQUIRE(d["camera"].size() == 2);
  CHECK(jget<std::string>(d["camera"][0], "text", "") ==
        "镜头右摇，手持镜头");
  CHECK(jget<std::string>(d["camera"][1], "text", "") == "推镜头");
  // The plan's own words: the words on screen as written, framed so; a
  // subject the words left out said to be there; an unnamed one named.
  CHECK(jget<std::string>(d["actions"][0], "text", "") ==
        "一个男人走向码头。 画面文字：\"OPEN DAILY\"。");
  const std::string t2 = "<valtz_subject_" +
                         jget<std::string>(d["subjects"][1], "id", "") + ">";
  CHECK(jget<std::string>(d["actions"][1], "text", "").ends_with(
      t2 + "也在画面中。"));
  CHECK(jget<std::string>(d["subjects"][0], "name", "") == "戴帽子的男人");
  CHECK(jget<std::string>(d["subjects"][1], "name", "") == "人物 2");
  // A shot told in moments whose Chinese moments do not match: the
  // helper's words whole -- never the summary's English moments.
  {
    assist::VideoReading m = in;
    m.summary["scenes"][0]["text"] =
        "A man walks.\nMoments:\n0.0-2.0: He walks.\n2.0-4.0: He stops.";
    m.actions[0] = "一个男人走向码头。";
    auto dm = assist::plan_from_video(m);
    REQUIRE_OK(dm);
    CHECK(jget<std::string>((*dm)["actions"][0], "text", "")
              .starts_with("一个男人走向码头。"));
    m.actions[0] = "他走。\n他停下。";  // as many: a moment each
    dm = assist::plan_from_video(m);
    REQUIRE_OK(dm);
    CHECK(jget<std::string>((*dm)["actions"][0], "text", "")
              .starts_with("他走。"));
    CHECK(jget<std::string>((*dm)["actions"][1], "text", "") == "他停下。");
  }
  // English: the summary's lighting, the camera's own words.
  in.language.clear();
  in.lighting.clear();
  doc = assist::plan_from_video(in);
  REQUIRE_OK(doc);
  CHECK(jget<std::string>((*doc)["lighting"][0], "text", "") ==
        "low sun behind");
  CHECK(jget<std::string>((*doc)["camera"][0], "text", "") ==
        "pan right, handheld");
  CHECK(jget<std::string>((*doc)["subjects"][1], "name", "") == "Person 2");
  // A shot whose camera did one thing then another: a block a phase,
  // each told so.
  {
    assist::VideoReading m = in;
    m.language = "zh";
    m.shots.shots[1].phases = {{4, 6, {"pan left"}}, {6, 8, {"static"}}};
    auto dm = assist::plan_from_video(m);
    REQUIRE_OK(dm);
    REQUIRE((*dm)["camera"].size() == 3);
    CHECK(jget<std::string>((*dm)["camera"][1], "text", "") == "镜头左摇");
    CHECK(jget<std::string>((*dm)["camera"][2], "text", "") == "固定镜头");
  }
  // A camera word not known: as it is.
  CHECK(assist::camera_told({"orbit left", "static"}, "zh") ==
        "orbit left，固定镜头");
}
