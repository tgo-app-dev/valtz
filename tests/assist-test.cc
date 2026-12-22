#include "testing.h"

#include <cmath>

#include "valtz/assist/assistant.h"
#include "valtz/assist/attention-map.h"
#include "valtz/assist/micro.h"
#include "valtz/assist/drama3.h"
#include "valtz/assist/magi2.h"
#include "valtz/assist/moss-image.h"
#include "valtz/assist/segments.h"
#include "valtz/assist/shot-plan.h"
#include "valtz/assist/transcript.h"
#include "valtz/assist/video-summary.h"
#include "valtz/assist/vidu.h"
#include "valtz/base/text.h"
#include "valtz/models/catalog.h"

using namespace valtz;
using namespace valtz::assist;

TEST(assist, extracts_json_from_chatty_replies)
{
  auto r = extract_json_object(
      "Sure! Here you go:\n```json\n{\"prompt\": \"a {braced} fox\", "
      "\"negative\": \"blur\"}\n```\nEnjoy.");
  REQUIRE_OK(r);
  CHECK(jget<std::string>(*r, "prompt", "") == "a {braced} fox");
  CHECK(!extract_json_object("no json here").ok());
  CHECK(!extract_json_object("{broken").ok());
}

TEST(assist, parses_enhance_reply)
{
  auto r = parse_enhance_reply(
      "{\"prompt\": \"A red fox in fresh snow at dawn, low sun\", "
      "\"negative\": \"blurry\", \"title\": \"Fox at dawn\"}");
  REQUIRE_OK(r);
  CHECK(r->title == "Fox at dawn");
  CHECK(!parse_enhance_reply("{\"prompt\": \"\"}").ok());
}

TEST(assist, parses_intent_reply)
{
  auto r = parse_intent_reply(
      "{\"intent\": \"animate-image\", \"confidence\": 1.7, "
      "\"params\": {\"aspect\": \"16:9\"}}");
  REQUIRE_OK(r);
  CHECK(r->intent == Intent::AnimateImage);
  CHECK(r->confidence <= 1.0f);
  CHECK(!parse_intent_reply("{\"intent\": \"fly\"}").ok());
}

TEST(assist, heuristic_intents)
{
  std::vector<Attachment> img = {{"image", "cat.png", ""}};
  CHECK(heuristic_intent("a castle at night", {}).intent ==
        Intent::GenerateImage);
  CHECK(heuristic_intent("make the sky purple", img).intent ==
        Intent::EditImage);
  CHECK(heuristic_intent("animate this, slow pan", img).intent ==
        Intent::AnimateImage);
  CHECK(heuristic_intent("a 10 second clip of waves", {}).intent ==
        Intent::GenerateVideo);
  CHECK(heuristic_intent("upscale to 4k", img).intent == Intent::Upscale);
  CHECK(heuristic_intent("", img).intent == Intent::Describe);
  // Word boundaries: "addition" is not "add", "cliparts" not "clip".
  CHECK(heuristic_intent("cliparts of an addition sign", img).intent !=
        Intent::GenerateVideo);
  CHECK(jget<std::string>(heuristic_intent("cinematic wide shot", {}).params,
                          "aspect", "") == "16:9");
}

// An inline picture becomes what the model calls it; the base at the
// very start needs no name, and one the model is not given is dropped
// with its space.
// A song's words: the lines before the first section header are its
// style, the rest its lyrics; a [Style] section is the style wherever it
// is; none, and the description alone makes the music.
TEST(assist, a_song_s_style_and_lyrics)
{
  SongText t = split_song("Indie pop, warm female vocal,\n"
                          "acoustic guitar\n\n[Intro]\n\n[Verse]\n"
                          "Streetlights hum a quiet tune\r\n"
                          "Shadows dancing with the moon\n\n"
                          "[Chorus 2]\nStay awake with me tonight\n\n");
  CHECK(t.style == "Indie pop, warm female vocal, acoustic guitar");
  CHECK(t.lyrics == "[Intro]\n\n[Verse]\nStreetlights hum a quiet tune\n"
                    "Shadows dancing with the moon\n\n[Chorus 2]\n"
                    "Stay awake with me tonight");
  CHECK(t.sections == 3 && t.lines == 3);
  SongText d = split_song("  Lo-fi hip hop, rainy night  ");
  CHECK(d.style == "Lo-fi hip hop, rainy night");
  CHECK(d.lyrics.empty() && d.sections == 0);
  // Lyrics alone; a style section after them.
  SongText l = split_song("[Verse]\nla la\n[Style]\njazz\nswing\n");
  CHECK(l.style == "jazz, swing");
  CHECK(l.lyrics == "[Verse]\nla la");
  // Brackets inside a line are words, not a header.
  SongText w = split_song("[Verse]\nsing [softly] now\n[not a] header]");
  CHECK(w.sections == 1 && w.lines == 2);
  CHECK(split_song("").style.empty());
  // A CAPTION model's style (MiniMax-Music3's): its lines kept, one under
  // another, commas and all; the lyrics as ever.
  const std::string cap =
      "Global Metadata\nBasic Attributes: bpm is 96. Acoustic Pop,\n\n"
      "Vocal Details\nVocal Gender & Timbre: Singer A (Female).\n\n"
      "[Verse]\nMorning light\n\n[Instrumental]\n";
  SongText m = split_song(cap, true);
  CHECK(m.style == "Global Metadata\nBasic Attributes: bpm is 96. "
                   "Acoustic Pop,\nVocal Details\nVocal Gender & Timbre: "
                   "Singer A (Female).");
  CHECK(m.lyrics == "[Verse]\nMorning light\n\n[Instrumental]");
  CHECK(m.sections == 2 && m.lines == 1);
  CHECK(split_song(cap).style.find('\n') == std::string::npos);
}

// A clip's references, named as its model names them, where they are
// mentioned; one it does not read is dropped with its space.
TEST(assist, inline_media_become_their_tags)
{
  const std::string P(kInlinePicture);
  CHECK(tag_inline(P + " sings " + P + " on " + P,
                   {"<Picture 1>", "<Audio 1>", ""}) ==
        "<Picture 1> sings <Audio 1> on");
  CHECK(tag_inline("as " + P + "  moves", {}) == "as moves");
}

// A prompt's references (DESIGN §10c): a mention becomes the tag of
// where its medium sits in the row, counted within its kind; a tag names
// whatever is at its place -- or nothing yet; back in the mention form,
// each names its medium's place in the row, for the model's own tagging.
TEST(assist, positional_reference_tags)
{
  const std::string P(kInlinePicture);
  using K = RefKind;
  const std::vector<K> row = {K::Image, K::Video, K::Image, K::Audio};
  CHECK(ref_tag(K::Image, 0) == "<valtz_ref_img_0>");
  // The row's 3rd medium is its 2nd picture; the 2nd its 1st clip.
  CHECK(positional_prompt("put " + P + " in " + P, {2, 1}, row) ==
        "put <valtz_ref_img_1> in <valtz_ref_vid_0>");
  // A mention of nothing in the row is dropped with its space.
  CHECK(positional_prompt("a " + P + " b", {-1}, row) == "a b");
  const std::string text = "<valtz_ref_img_1> sings <valtz_ref_aud_0> "
                           "over <valtz_ref_aud_1> <valtz_ref_x_0>";
  const auto tags = find_ref_tags(text);
  REQUIRE(tags.size() == 3u);
  CHECK(tags[0].kind == K::Image && tags[0].index == 1);
  CHECK(tags[2].kind == K::Audio && tags[2].index == 1);
  CHECK((unbound_ref_tags(text, row) ==
         std::vector<std::string>{"<valtz_ref_aud_1>"}));
  // Mentions and tags in one text: each a U+FFFC with its row index.
  std::vector<int> at;
  const std::string m = mention_form(P + " then <valtz_ref_img_0>", row,
                                     {3}, &at);
  CHECK(m == P + " then " + P);
  CHECK((at == std::vector<int>{3, 0}));
  // The words alone.
  CHECK(prompt_words("<valtz_ref_img_0> in the " + P + " rain") ==
        "in the rain");
  CHECK(prompt_words("the cat from <valtz_ref_img_0>, sitting") ==
        "the cat from, sitting");
}

TEST(assist, inline_pictures_become_tags)
{
  const std::string P(kInlinePicture);
  const std::string fmt = "<image{n}>";
  // [base] put the fox [ref] in the boat
  CHECK(tag_pictures(P + " put the fox " + P + " in the boat",
                     {{1, true}, {2, false}}, fmt) ==
        "put the fox <image2> in the boat");
  // The base named in the middle is tagged too.
  CHECK(tag_pictures("make " + P + " look like " + P,
                     {{1, true}, {2, false}}, fmt) ==
        "make <image1> look like <image2>");
  // Only space before it still counts as the start.
  CHECK(tag_pictures("  " + P + "\tsnow", {{1, true}}, fmt) == "snow");
  // A video, or a picture past what the model takes: dropped.
  CHECK(tag_pictures("a " + P + " b " + P + " c",
                     {{0, false}, {3, false}}, fmt) == "a b <image3> c");
  // No tags for the model (or not an edit): the words alone.
  CHECK(tag_pictures(P + " fox " + P + " boat", {{1, true}, {2, false}},
                     "") == "fox boat");
  // More markers than assets: the extra ones are dropped.
  CHECK(tag_pictures("x " + P, {}, fmt) == "x");
}

// A model maker's rewriter: its instructions verbatim, the pictures named
// as the model names them, the request after; and its reply shape.
// The helper's language: English for a model that reads only English
// (Krea 2, FLUX.2), the request translated; otherwise the request's own
// -- Qwen-Image, MiniMax H3 and YuE2 read Chinese as they read English.
TEST(assist, the_helper_writes_in_the_model_s_language)
{
  EnhanceRequest r;
  r.prompt = "雪地里的狐狸";
  r.english = true;
  CHECK(build_enhance_prompt(r).find(
            "Write the prompt in English, translating the request") !=
        std::string::npos);
  r.english = false;
  CHECK(build_enhance_prompt(r).find(
            "Write the prompt in Chinese, the language of the request") !=
        std::string::npos);
  r.target = "video";
  CHECK(build_enhance_prompt(r).find("video generation model") !=
        std::string::npos);
  CHECK(build_enhance_prompt(r).find("in Chinese") != std::string::npos);
  r.target = "audio";
  CHECK(build_enhance_prompt(r).find(
            "write the rest in Chinese, the language of the request") !=
        std::string::npos);
  r.target = "image";
  r.prompt = "a fox in snow";
  r.english = true;
  CHECK(build_enhance_prompt(r).find("Write the prompt in English, 60") !=
        std::string::npos);
  // A maker's rewriter keeps its own rules, told the language -- and,
  // for an English-only model, to write in English.
  EnhanceRequest m;
  m.system = "Rewrite the prompt.";
  m.prompt = "雪地里的狐狸";
  m.english = true;
  CHECK(build_enhance_prompt(m).starts_with(
      "The user's request below is written in Chinese.\n"
      "Write the rewritten prompt in English.\n"));
  m.english = false;
  CHECK(build_enhance_prompt(m).find("Write the rewritten prompt") ==
        std::string::npos);
}

// FLUX.3 Image Klein's prompt writer (core/resources/skills/flux3-*),
// written as BFL's own upsampler writes for it: a full scene caption to
// generate, a real photograph's convention opening it unless a style is
// asked for; an edit an expanded instruction -- its voice by the task's
// shape, the end state and its effects, a closing clause of what stays
// -- the pictures called by order (the model is told no tags). The
// catalog names both; FLUX.3 is prompted in English.
TEST(assist, flux3_klein_is_written_a_caption)
{
  const std::string_view t2i = rewrite_prompt("flux3-klein-t2i");
  const std::string_view edit = rewrite_prompt("flux3-klein-edit");
  CHECK(t2i.find("detailed, self-contained caption") !=
        std::string_view::npos);
  CHECK(t2i.find("\"Full-color outdoor photograph, ...\"") !=
        std::string_view::npos);
  CHECK(t2i.find("TEXT IN THE PICTURE") != std::string_view::npos);
  CHECK(edit.find("CHOOSE THE VOICE BY WHAT IS ASKED") !=
        std::string_view::npos);
  CHECK(edit.find("\"the first image\", \"the second image\"") !=
        std::string_view::npos);
  CHECK(edit.find("never <image1>, \"image 1\" or any tag") !=
        std::string_view::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto* m = cat->find("flux3-klein");
  REQUIRE(m);
  const Json en = jget(m->prompting, "enhance", Json::object());
  CHECK(!rewrite_prompt(jget<std::string>(en, "generate", "")).empty());
  CHECK(!rewrite_prompt(jget<std::string>(en, "edit", "")).empty());
  CHECK(jget<std::string>(m->prompting, "language", "") == "english");
  auto r = parse_enhance_reply(
      "{\"prompt\": \"Change the daylight street in the first image to "
      "night under a full moon. Keep the buildings unchanged.\", "
      "\"title\": \"Night\"}");
  REQUIRE_OK(r);
  CHECK(r->title == "Night");
}

// IDEOGRAM 4.6's prompt writer (skills/ideogram46-t2i.md, after
// Ideogram's prompting guide): prose, or its JSON caption given back as
// an object -- the prompt that object's text, streamed as it is written.
TEST(assist, ideogram46_is_written_prose_or_a_json_caption)
{
  const std::string_view t2i = rewrite_prompt("ideogram46-t2i");
  CHECK(t2i.find("\"high_level_description\"") != std::string_view::npos);
  CHECK(t2i.find("[y_min, x_min, y_max, x_max]") != std::string_view::npos);
  CHECK(t2i.find("WORDS IN THE PICTURE") != std::string_view::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto* m = cat->find("ideogram46-dev");
  REQUIRE(m);
  const Json en = jget(m->prompting, "enhance", Json::object());
  CHECK(jget<std::string>(en, "generate", "") == "ideogram46-t2i");
  CHECK(jget<std::string>(en, "edit", "") == "ideogram46-edit");
  const std::string_view ed = rewrite_prompt("ideogram46-edit");
  CHECK(ed.find("\"instruction_caption\"") != std::string_view::npos);
  CHECK(ed.find("\"image 1\", \"image 2\"") != std::string_view::npos);
  // An edit's instruction caption comes back as written.
  auto ic = parse_enhance_reply(
      "{\"json_prompt\": {\"instruction_caption\": "
      "{\"high_level_instruction\": \"The same photo as image 1.\", "
      "\"content_change_instructions\": [], "
      "\"content_that_stay_the_same\": [], "
      "\"style_change_instructions\": [], "
      "\"style_that_stay_the_same\": []}}, \"title\": \"Sharper\"}");
  REQUIRE_OK(ic);
  CHECK(ic->prompt.find("\"instruction_caption\"") != std::string::npos);
  // A title written inside the caption (a small helper's slip) is lifted
  // out of it.
  auto nested = parse_enhance_reply(
      "{\"json_prompt\": {\"instruction_caption\": "
      "{\"high_level_instruction\": \"x\"}, \"title\": \"Inside\"}}");
  REQUIRE_OK(nested);
  CHECK(nested->title == "Inside");
  CHECK(nested->prompt.find("Inside") == std::string::npos);
  CHECK(ic->prompt.find("high_level_instruction") <
        ic->prompt.find("content_change_instructions"));
  auto prose = parse_enhance_reply(
      "{\"prompt\": \"A watercolor painting of a fox.\", "
      "\"title\": \"Fox\"}");
  REQUIRE_OK(prose);
  CHECK(prose->prompt == "A watercolor painting of a fox.");
  const std::string reply =
      "{\"json_prompt\": {\"high_level_description\": \"A jazz poster.\", "
      "\"compositional_deconstruction\": {\"background\": \"navy\", "
      "\"elements\": [{\"type\": \"text\", \"text\": \"BLUE NOTE\", "
      "\"desc\": \"bold condensed sans-serif\", "
      "\"bbox\": [80, 100, 250, 900]}]}}, \"title\": \"Jazz Night\"}";
  auto r = parse_enhance_reply(reply);
  REQUIRE_OK(r);
  CHECK(r->title == "Jazz Night");
  const Json back = Json::parse(r->prompt, nullptr, false);
  CHECK(jget<std::string>(back, "high_level_description", "") ==
        "A jazz poster.");
  // In the writer's order, laid out.
  CHECK(r->prompt.find("high_level_description") <
        r->prompt.find("compositional_deconstruction"));
  CHECK(r->prompt.find('\n') != std::string::npos);
  // A misspelt required block is put right.
  std::string slip = reply;
  slip.replace(slip.find("deconstruction"), 14, "decomposition");
  auto fixed = parse_enhance_reply(slip);
  REQUIRE_OK(fixed);
  CHECK(fixed->prompt.find("\"compositional_deconstruction\"") !=
        std::string::npos);
  // Streamed: the caption so far, then whole.
  const std::string part = partial_enhance_reply(reply.substr(0, 60));
  CHECK(part.starts_with("{\"high_level_description\""));
  CHECK(partial_enhance_reply(reply).find("BLUE NOTE") !=
        std::string::npos);
}

// MOSS-IMAGE's prompt (assist/moss-image.h): a draft as its makers'
// skill has a model write it, compiled as their scripts/compile_prompt.py
// compiles it -- these expectations are that script's own tests, and its
// output for the same draft, byte for byte.
// MAGI-2-PREVIEW's templates (3rd-party/magi2): each filled as their
// enhancer.py fills it, and the JSON reply rendered as their
// pe_markdown.render_markdown renders it with enhancer.py's options --
// the expected text below is that function's own output for this reply
// (headings past six levels italic, scalars first, primitive lists on a
// line, newlines and tabs escaped, empty values and the containers they
// empty dropped, false and 0 kept, the reply's own key order).
TEST(assist, magi2s_templates_are_filled_and_their_reply_rendered)
{
  const std::string t2v = assist::magi2_request(false, "a fox in snow");
  const std::string i2v = assist::magi2_request(true, "she waves");
  CHECK(t2v.find("a fox in snow") != std::string::npos);
  CHECK(t2v.find("{user_input_text}") == std::string::npos);
  CHECK(t2v.find("{variation_seed}") == std::string::npos);
  CHECK(t2v.find("global_layer") != std::string::npos);
  CHECK(i2v.find("she waves") != std::string::npos);
  CHECK(i2v.find("shot_timeline") != std::string::npos);
  CHECK(i2v.find("{user_input_text}") == std::string::npos);
  CHECK(t2v.size() > 70000 && i2v.size() > 11000);

  const std::string reply = std::string("Here it is:\n```json\n") +
      R"JS({"global_layer": {"aesthetics": {"style": "photograph", "palette": ["teal", "amber"]}, "context": "A harbour at dawn.\nGulls overhead.", "duration": 10.0, "loop": false, "count": 0, "empty": "", "none": null, "gone": {"a": [], "b": {}}},
 "dynamic_layer": [{"time": "0.0-5.0", "objects": [{"name": "boat", "motion": "drifts\tleft", "deep": {"l3": {"l4": {"l5": {"l6": {"l7": "seven"}}}}}}], "audio": ["gulls", "waves"]},
                   {"time": "5.0-10.0", "objects": [], "mix": [1, "two", [3, 4], {"k": "v", "n": {"x": 1}}], "text_render": [["a", "b"]]}],
 "trailing": "  spaced   "})JS" + "\n```\n";
  auto md = assist::magi2_prompt(reply, false);
  REQUIRE_OK(md);
  CHECK(*md == R"MD(# global_layer

context:A harbour at dawn.\nGulls overhead.
duration:10.0
loop:false
count:0

## aesthetics

style:photograph

palette:teal | amber

# dynamic_layer

## dynamic_layer1

time:0.0-5.0

audio:gulls | waves

### objects

#### objects1

name:boat
motion:drifts\tleft

##### deep

###### l3

*l4*

*l5*

*l6*

l7:seven

## dynamic_layer2

time:5.0-10.0

### mix

mix1:1
mix2:two
#### mix3

item1:3
item2:4
#### mix4

k:v

##### n

x:1

### text_render

#### text_render1

item1:a
item2:b

trailing:  spaced
)MD");
  // Another schema's reply, or none, is refused; part of this one's is
  // rendered as it is.
  CHECK(!assist::magi2_prompt(reply, true).ok());
  CHECK(!assist::magi2_prompt("No JSON at all.", false).ok());
  auto part = assist::magi2_prompt(
      R"({"global_layer": {"context": "A harbour."}})", false);
  REQUIRE_OK(part);
  CHECK(*part == "# global_layer\n\ncontext:A harbour.\n");
}

TEST(assist, a_moss_image_draft_compiles_as_its_script)
{
  const Json draft = Json::parse(R"({
    "width": 1536, "height": 1024,
    "bbox_coord_space": "abs", "bbox_format": "xyxy",
    "summary": {"meta": ["poster"], "canvas": "single",
                "caption": "A ceramic campaign."},
    "items": [
      {"label": "text", "caption": "Dark-green lettering.",
       "text": "把日常，过成诗。\n\"MOSS\" 🪴", "bbox": [928, 272, 1408, 448]},
      {"label": "object", "caption": "An ivory ceramic cup.",
       "bbox": [176, 224, 800, 864], "tags": ["ceramic"]}]})");
  auto p = moss_image_prompt(draft, 1536, 1024);
  REQUIRE_OK(p);
  CHECK(*p ==
        R"({"summary":{"meta":["poster"],"canvas":"single","caption":)"
        R"("A ceramic campaign."},"items":[{"label":"text","caption":)"
        R"("Dark-green lettering.","text":"把日常，过成诗。\n\"MOSS\" 🪴",)"
        R"("bbox":[-240,160,-64,640]},{"label":"object","caption":)"
        R"("An ivory ceramic cup.","bbox":[-288,-592,352,32],"tags":)"
        R"(["ceramic"]}],"bbox_coord_space":"abs_centralized",)"
        R"("bbox_format":"yxyx"})");
  CHECK(p->find('\n') == std::string::npos);
  CHECK(moss_layout_caption(*p) == "A ceramic campaign.");
  CHECK(moss_layout_caption("a red fox").empty());
  // Fractional edges enclosed, left / top floored, right / bottom ceiled;
  // a hair past a whole pixel is that pixel (round to 9 places first).
  auto box = [](Json b, int w, int h) {
    Json d = {{"summary", {{"caption", "x"}}},
              {"items", Json::array({{{"label", "object"},
                                      {"caption", "y"},
                                      {"bbox", b}}})}};
    auto r = moss_image_prompt(d, w, h);
    return r.ok() ? Json::parse(*r)["items"][0]["bbox"] : Json();
  };
  CHECK(box({0, 0, 768, 1344}, 768, 1344) ==
        Json::array({-672, -384, 672, 384}));
  CHECK(box({10.9, 20.1, 100.01, 200.99}, 768, 1344) ==
        Json::array({-652, -374, -471, -283}));
  CHECK(box({1.00000000001, 2, 100, 200}, 768, 1344) ==
        Json::array({-670, -383, -472, -284}));
  // A caption is the prompt, its wording exact.
  const std::string caption =
      "An ivory cup marked \"茶\".\nPreserve this second line.";
  auto c = moss_image_prompt({{"caption", caption}}, 1024, 1024);
  REQUIRE_OK(c);
  CHECK(*c == caption);
  CHECK(!moss_image_prompt({{"caption", ""}}, 1024, 1024).ok());
  CHECK(!moss_image_prompt({{"caption", caption}, {"items", Json::array()}},
                           1024, 1024)
             .ok());
  // The canvas is the picture's: a multiple of 16 a side.
  CHECK(!moss_image_prompt(draft, 1530, 1024).ok());
  // The enhancer's reply read: a caption draft is a prompt.
  auto r = parse_enhance_reply("{\"caption\": \"A fox at dawn.\"}");
  REQUIRE_OK(r);
  CHECK(r->prompt == "A fox at dawn.");
  CHECK(partial_enhance_reply("{\"caption\": \"A fox at d") == "A fox at d");
}

// Where the script refuses, a helper's slip is mended -- it has no
// second try: a draft laid out on another canvas, or in fractions of it,
// is scaled to the picture's; a box past the edge clipped; unknown fields
// left out; a text item without its words an object.
TEST(assist, a_moss_image_draft_is_mended_where_it_can_be)
{
  auto items = [](const std::string& prompt) {
    return Json::parse(prompt)["items"];
  };
  // Half the size: the boxes doubled -- the cup lands where it would.
  auto half = moss_image_prompt(Json::parse(R"({
    "width": 768, "height": 512, "summary": {"caption": "c"},
    "items": [{"label": "object", "caption": "cup",
               "bbox": [88, 112, 400, 432]}]})"), 1536, 1024);
  REQUIRE_OK(half);
  CHECK(items(*half)[0]["bbox"] == Json::array({-288, -592, 352, 32}));
  // Fractions of the canvas.
  auto frac = moss_image_prompt(Json::parse(R"({
    "summary": {"caption": "c"},
    "items": [{"label": "object", "caption": "o",
               "bbox": [0.25, 0.25, 0.75, 0.75]}]})"), 1024, 1024);
  REQUIRE_OK(frac);
  CHECK(items(*frac)[0]["bbox"] == Json::array({-256, -256, 256, 256}));
  // Past the edge: clipped. Unknown fields: left out. A text item with
  // no words: an object. A box with nothing left: dropped.
  auto mended = moss_image_prompt(Json::parse(R"({
    "width": 1024, "height": 1024, "summary": {"caption": "c",
                                               "font": "x"},
    "items": [
      {"label": "text", "caption": "a sign", "bbox": [-10, 0, 100, 1100],
       "font_size": 32, "children": []},
      {"label": "banner", "caption": "a flag", "bbox": [0, 0, 10, 10]},
      {"label": "object", "caption": "gone", "bbox": [1100, 0, 1200, 10]},
      {"label": "object", "bbox": [0, 0, 10, 10]}]})"), 1024, 1024);
  REQUIRE_OK(mended);
  const Json m = items(*mended);
  REQUIRE(m.size() == 2);
  CHECK(m[0]["label"] == "object");
  CHECK(m[0]["bbox"] == Json::array({-512, -512, 512, -412}));
  CHECK(!m[0].contains("font_size"));
  CHECK(m[1]["label"] == "object");
  CHECK(mended->find("\"font\"") == std::string::npos);
  // Nothing to compile: refused.
  CHECK(!moss_image_prompt(Json::parse(R"({"summary": {"caption": ""},
    "items": [{"label": "object", "caption": "o",
               "bbox": [0, 0, 10, 10]}]})"), 1024, 1024).ok());
  CHECK(!moss_image_prompt(Json::parse(R"({"summary": {"caption": "c"},
    "items": []})"), 1024, 1024).ok());
}

// MOSS-Image's own prompt-enhancer skill, as its makers publish it
// (3rd-party/moss-image), composed as an agent reads it: SKILL.md, then
// the layout reference it points to.
TEST(assist, moss_image_is_enhanced_by_its_makers_skill)
{
  const std::string_view s = rewrite_prompt("moss-image");
  CHECK(s.find("# MOSS-Image Prompt Enhancer") != std::string_view::npos);
  CHECK(s.find("# File: references/layout.md") != std::string_view::npos);
  CHECK(s.find("# Pixel Layout draft") != std::string_view::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"moss-image-sft", "moss-image-base"}) {
    const auto* m = cat->find(id);
    REQUIRE(m);
    CHECK(jget<std::string>(jget(m->prompting, "enhance", Json::object()),
                            "generate", "") == "moss-image");
  }
  EnhanceRequest er;
  er.prompt = "a poster for a tea shop";
  er.system = std::string(s);
  er.skill_note = "Reply with the draft itself.";
  er.size = "1024x768";
  const std::string text = build_enhance_prompt(er);
  CHECK(text.find("Reply with the draft itself.\n\nThe user's request "
                  "is:\na poster for a tea shop (Output size: 1024x768.)") !=
        std::string::npos);
}

// Qwen-Image's prompt writer, generate and edit: Valtz's own guides
// (core/resources/skills/qwen-image-*.md) unless QwenLM's rewriters are
// downloaded (Controller::skill_text). Either way the request is framed
// alike -- its language, the pictures by the model's names -- and either
// reply is read: Valtz's {"prompt", ...} or QwenLM's {"rewritten_prompt",
// ...}, each with the shape it picked.
TEST(assist, qwen_images_writer_frames_the_request)
{
  const std::string_view edit = rewrite_prompt("qwen-image-2.1-edit");
  const std::string_view t2i = rewrite_prompt("qwen-image-2.1-t2i");
  CHECK(edit.find("<image1> is the picture being edited") !=
        std::string_view::npos);
  CHECK(edit.find("Edit text in the picture") != std::string_view::npos);
  CHECK(t2i.find("TEXT IN THE PICTURE") != std::string_view::npos);
  CHECK(rewrite_prompt("nope").empty());

  EnhanceRequest r;
  r.system = std::string(edit);
  r.prompt = "put the fox <image2> in the boat";
  r.pictures = 2;
  r.size = "1024x768";
  const std::string s = build_enhance_prompt(r);
  CHECK(s.starts_with("The user's request below is written in English.\n"
                      "The input images above are, in order: <image1>, "
                      "<image2>. <image1> is the image being edited."));
  r.prompt = "把<image2>放到船上";
  CHECK(build_enhance_prompt(r).starts_with(
      "The user's request below is written in Chinese."));
  CHECK(s.find("THE KINDS OF EDIT") != std::string::npos);
  CHECK(s.ends_with("\n\nThe user's request is:\nput the fox <image2> in "
                    "the boat (Output size: 1024x768.)"));

  EnhanceRequest t;
  t.system = std::string(t2i);
  t.prompt = "a fox in snow";
  CHECK(build_enhance_prompt(t).ends_with(
      "\n\nThe user's request is:\na fox in snow"));

  auto ours = parse_enhance_reply(
      "{\"prompt\": \"Put the red fox from <image2> in the boat.\", "
      "\"wh_ratio\": \"\", \"ratio_follow\": \"<image1>\", "
      "\"title\": \"Fox in the boat\"}");
  REQUIRE_OK(ours);
  CHECK(ours->prompt == "Put the red fox from <image2> in the boat.");
  CHECK(ours->follow == "<image1>" && ours->aspect.empty());
  CHECK(ours->title == "Fox in the boat");
  auto theirs = parse_enhance_reply(
      "{\"rewritten_prompt\": \"The image is a wide photograph of a fox.\", "
      "\"wh_ratio\": \"3:2\", \"ratio_follow\": \"\"}");
  REQUIRE_OK(theirs);
  CHECK(theirs->prompt == "The image is a wide photograph of a fox.");
  CHECK(theirs->aspect == "3:2");
  CHECK(theirs->follow.empty());
}

// YuE2's song writer (core/resources/skills/yue2-song.md, compiled in):
// named by YuE2's catalog entry, told the song's length, and replied in
// parts -- the style line, then the lyrics -- which make the prompt a
// song is held in. Lyrics the person wrote under headers are put back as
// written, whatever the reply did with them.
TEST(assist, yue2_s_song_writer)
{
  const std::string_view skill = rewrite_prompt("yue2-song");
  REQUIRE(!skill.empty());
  CHECK(skill.find("[Pre-Chorus]") != std::string_view::npos);
  CHECK(skill.find("\"lyrics\"") != std::string_view::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto* yue = cat->find("yue2-3b");
  REQUIRE(yue);
  CHECK(jget<std::string>(jget(yue->prompting, "enhance", Json::object()),
                          "generate", "") == "yue2-song");

  EnhanceRequest r;
  r.target = "audio";
  r.system = std::string(skill);
  r.prompt = "一首关于夏天海边的摇滚歌曲";
  r.seconds = 90;
  std::string s = build_enhance_prompt(r);
  CHECK(s.starts_with("The user's request below is written in Chinese.\n"));
  CHECK(s.find("The user's request is:\n一首关于夏天海边的摇滚歌曲\n\n"
               "Song length: about 1:30.") != std::string::npos);
  r.seconds = 0;
  CHECK(build_enhance_prompt(r).ends_with(
      "Song length: not given (about 2 to 3 minutes)."));

  // The reply in parts; a small model's lists; music without words.
  auto e = parse_enhance_reply(
      R"({"style": "English, warm female vocal, city pop, 96 BPM",)"
      R"( "lyrics": "[Verse]\nla la la\n", "title": "City Lights"})");
  REQUIRE_OK(e);
  CHECK(e->prompt ==
        "English, warm female vocal, city pop, 96 BPM\n\n[Verse]\nla la la");
  CHECK(e->title == "City Lights");
  const SongText song = split_song(e->prompt);
  CHECK(song.style == "English, warm female vocal, city pop, 96 BPM");
  CHECK(song.sections == 1 && song.lines == 1);
  e = parse_enhance_reply(
      R"({"style": ["Chinese", "rock", "128 BPM"],)"
      R"( "lyrics": ["[Verse]", "海风卷起狂沙 烈日灼烧脸颊"]})");
  REQUIRE_OK(e);
  CHECK(e->prompt == "Chinese, rock, 128 BPM\n\n[Verse]\n"
                     "海风卷起狂沙 烈日灼烧脸颊");
  e = parse_enhance_reply(
      R"({"style": "instrumental, jazz piano trio, 120 BPM",)"
      R"( "lyrics": "", "title": "Smoky Club"})");
  REQUIRE_OK(e);
  CHECK(e->prompt == "instrumental, jazz piano trio, 120 BPM");

  // The person's sectioned lyrics, kept as written.
  const std::string asked =
      "dreamy synthwave\n\n[Verse]\nneon on the water\n\n[Chorus]\n"
      "stay, stay with me";
  const std::string polished =
      "English, warm female vocal, synthwave\n\n[Verse]\nNeon lights "
      "reflect on water\n\n[Chorus]\nStay with me tonight";
  CHECK(keep_song_lyrics(polished, asked) ==
        "English, warm female vocal, synthwave\n\n[Verse]\nneon on the "
        "water\n\n[Chorus]\nstay, stay with me");
  // No lyrics of its own (or only empty headers): the suggestion's.
  CHECK(keep_song_lyrics(polished, "a synthwave song") == polished);
  CHECK(keep_song_lyrics(polished, "synthwave\n\n[Intro]\n[Verse]") ==
        polished);
  // A caption's lines stay lines as the lyrics are put back.
  CHECK(keep_song_lyrics("Global Metadata\nBasic Attributes: bpm is 90.\n\n"
                         "[Verse]\npolished",
                         asked, true) ==
        "Global Metadata\nBasic Attributes: bpm is 90.\n\n[Verse]\nneon "
        "on the water\n\n[Chorus]\nstay, stay with me");
}

// A name made from a prompt written in Markdown (the Prompt Editor's):
// its words without the markers -- an underscore inside a word kept.
// SPEECH (MOSS-TTS): the prompt's fields at its top, then the words --
// hints left as they were and "None" unset; the language guessed by the
// words' script; the voice director's skill and its reply, whole or as
// it comes, put back in that form.
TEST(assist, speech_s_fields_and_words)
{
  SpeechText s = split_speech(
      "Instruction: A warm, unhurried narrator.\n"
      "- quality: Studio recording\n"
      "Sound event: (e.g. Laughter)\n"
      "AMBIENT_SOUND: None\n"
      "Language\xef\xbc\x9a English\n"
      "\n"
      "Once upon a time, [pause 0.8s] there was a fox.\n"
      "It lived by the sea.\n"
      "(The words to speak.)");
  CHECK(s.instruction == "A warm, unhurried narrator.");
  CHECK(s.quality == "Studio recording");
  CHECK(s.sound_event.empty() && s.ambient_sound.empty());
  CHECK(s.language == "English");
  CHECK(s.text ==
        "Once upon a time, [pause 0.8s] there was a fox.\n"
        "It lived by the sea.");
  // Words alone; a colon in them is not a field.
  CHECK(split_speech("Note: this is spoken.").text ==
        "Note: this is spoken.");
  CHECK(split_speech("Note: this is spoken.").instruction.empty());
  // Put back together, the set fields only.
  CHECK(speech_prompt(s) ==
        "Instruction: A warm, unhurried narrator.\n"
        "Quality: Studio recording\nLanguage: English\n\n"
        "Once upon a time, [pause 0.8s] there was a fox.\n"
        "It lived by the sea.");
  CHECK(split_speech(speech_prompt(s)).text == s.text);

  CHECK(speech_language("Hello there.") == "English");
  CHECK(speech_language("今天天气很好。") == "Chinese");
  CHECK(speech_language("今日はいい天気ですね。") == "Japanese");
  CHECK(speech_language("안녕하세요") == "Korean");
  CHECK(speech_language("Привет, мир") == "Russian");
  CHECK(speech_language("Ça va très bien.").empty());

  const std::string_view skill = rewrite_prompt("moss-tts");
  REQUIRE(!skill.empty());
  CHECK(skill.find("sound_event") != std::string_view::npos);
  CHECK(skill.find("[pause") != std::string_view::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"moss-tts-v1.5", "moss-tts-v1.5-w8g64"}) {
    const auto* m = cat->find(id);
    REQUIRE(m);
    CHECK(jget<std::string>(jget(m->prompting, "enhance", Json::object()),
                            "generate", "") == "moss-tts");
  }
  EnhanceRequest r;
  r.target = "audio";
  r.system = std::string(skill);
  r.speech = true;
  r.voice = true;
  r.prompt = "a bedtime story about a fox";
  r.seconds = 20;
  const std::string q = build_enhance_prompt(r);
  CHECK(q.find("Length: about 20 seconds of speech -- about 50 words") !=
        std::string::npos);
  CHECK(q.find("A reference voice is given") != std::string::npos);
  CHECK(q.find("Song length") == std::string::npos);

  auto e = parse_enhance_reply(
      R"({"instruction": "Soft and slow.", "quality": "",)"
      R"( "sound_event": "", "ambient_sound": "", "language": "English",)"
      R"( "text": "Good night, little fox.", "title": "Good Night"})");
  REQUIRE_OK(e);
  CHECK(e->prompt == "Instruction: Soft and slow.\nLanguage: English\n\n"
                     "Good night, little fox.");
  CHECK(e->title == "Good Night");
  CHECK(partial_enhance_reply(
            R"({"instruction": "Soft and slow.", "language": "English",)"
            R"( "text": "Good ni)") ==
        "Instruction: Soft and slow.\nLanguage: English\n\nGood ni");
}

// DRAMA 3: a scene written as Fish Audio's guide writes it -- "Name:
// line" -- made speaker tags in the order the names first speak, a line
// without a name going on with the one before; taken for a scene only
// when it surely is one; a tagged text or any other as written.
TEST(assist, drama3_s_names_are_its_speakers)
{
  const Drama3Script s = drama3_script(
      "Narrator: [calm, measured storyteller voice] The ship had been "
      "silent for three days.\n"
      "Captain: [low, gravelly] Status report.\n"
      "Engineer: [fast, nervous] Uh, sir, the reactor is not great.\n"
      "It is going to <emphasis>blow</emphasis>.\n"
      "Captain\xef\xbc\x9a [slow, dangerously quiet] Define \"not great.\"");
  REQUIRE(s.names.size() == 3);
  CHECK(s.names[0] == "Narrator" && s.names[2] == "Engineer");
  CHECK(s.text ==
        "<|speaker:0|>[calm, measured storyteller voice] The ship had been "
        "silent for three days.\n"
        "<|speaker:1|>[low, gravelly] Status report.\n"
        "<|speaker:2|>[fast, nervous] Uh, sir, the reactor is not great.\n"
        "It is going to <emphasis>blow</emphasis>.\n"
        "<|speaker:1|>[slow, dangerously quiet] Define \"not great.\"");
  // Two names each once: a scene only with a voice for each.
  const std::string two = "Anna: Hi.\nBen: Hello there.";
  CHECK(drama3_script(two).names.empty());
  CHECK(drama3_script(two).text == two);
  CHECK(drama3_script(two, 2).text ==
        "<|speaker:0|>Hi.\n<|speaker:1|>Hello there.");
  // Steps, a heading, prose, a tagged text: spoken as written.
  const std::string steps = "Step one: mix the flour.\nStep two: add water.";
  CHECK(drama3_script(steps).text == steps);
  CHECK(drama3_script("Note: this is spoken.").names.empty());
  CHECK(drama3_script("Chapter 1: The Storm\nIt was a dark night.")
            .names.empty());
  CHECK(drama3_script("[sighs] Fine. If we miss it, it's on you.").text ==
        "[sighs] Fine. If we miss it, it's on you.");
  CHECK(drama3_script("Well, he said: go home.\nAnd so: we went.")
            .names.empty());
  const std::string tagged =
      "<|speaker:0|> The door opened. <|speaker:1|> Is anyone there?";
  CHECK(drama3_script(tagged, 2).text == tagged);
}

// A voice's WORDS for Drama 3: its transcript's lines from its start,
// whole, as long as they end within the seconds kept; the clip cut a
// little past the last, before the next; a first line longer than that
// alone.
TEST(assist, drama3_s_voice_is_cut_to_its_words)
{
  Transcript t;
  t.seconds = 30;
  t.lines = {{6.1, 11.0, "And then the tide came in.", "English"},
             {0.4, 5.6, "We asked over twenty different people.", "English"},
             {11.1, 14.0, "Nobody saw it.", "English"}};
  const Drama3Voice v = drama3_voice(t);
  CHECK(v.text ==
        "We asked over twenty different people. And then the tide came "
        "in.");
  CHECK(std::abs(v.seconds - 11.08) < 1e-6);   // up to the next line
  const Drama3Voice all = drama3_voice(t, 20);
  CHECK(all.text.ends_with("Nobody saw it."));
  CHECK(std::abs(all.seconds - 14.3) < 1e-6);
  t.lines = {{0.2, 15.5, "A very long first sentence.", "English"}};
  CHECK(drama3_voice(t).text == "A very long first sentence.");
  CHECK(std::abs(drama3_voice(t).seconds - 15.8) < 1e-6);
  // Nothing said.
  t.lines.clear();
  CHECK(drama3_voice(t).text.empty());
  // From a transcript asset's data.
  t.lines = {{0.0, 3.9, "Hello.", "English"}};
  t.seconds = 4.0;
  CHECK(drama3_voice(to_json(t)).text == "Hello.");
  CHECK(std::abs(drama3_voice(to_json(t)).seconds - 4.0) < 1e-6);
}

// Drama 3's script writer: Valtz's instructions, then Fish Audio's guide
// as plain text -- its directing sections, examples as lines, no web
// service (no API, voice IDs, curl, components) -- and the enhancer
// told the voices; its reply the script.
TEST(assist, drama3_is_written_a_script_by_its_makers_guide)
{
  const std::string_view skill = rewrite_prompt("drama3");
  REQUIRE(!skill.empty());
  CHECK(skill.find("Fish Audio's guide: Drama 3") != std::string_view::npos);
  CHECK(skill.find("## Direct the performance") != std::string_view::npos);
  CHECK(skill.find("Example (Sheila): [barely holding it together, forcing "
                   "a smile] I'm fine.") != std::string_view::npos);
  CHECK(skill.find("Captain: [low, gravelly, tired but in control] Status "
                   "report.") != std::string_view::npos);
  CHECK(skill.find("Note: Language tags are experimental.") !=
        std::string_view::npos);
  CHECK(skill.find("<|phoneme_start|>") != std::string_view::npos);
  for (const char* gone : {"curl", "import ", "<AudioClip", "Voice cast",
                           "bf322df2096a46f18c579d0baa36f41d", "---\ntitle",
                           "<Support", "/developer-guide/"}) {
    CHECK(skill.find(gone) == std::string_view::npos);
  }
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  for (const char* id : {"drama-3", "drama-3-int4"}) {
    const auto* m = cat->find(id);
    REQUIRE(m);
    CHECK(m->has(models::Capability::TextToSpeech));
    CHECK(jget<std::string>(jget(m->prompting, "enhance", Json::object()),
                            "generate", "") == "drama3");
  }
  EnhanceRequest r;
  r.target = "audio";
  r.system = std::string(skill);
  r.speech = true;
  r.speakers = true;
  r.voice = true;
  r.voices = 2;
  r.prompt = "a captain and an engineer argue as the reactor fails";
  std::string q = build_enhance_prompt(r);
  CHECK(q.find("2 reference voices are given, in the order the script's "
               "speakers first speak") != std::string::npos);
  CHECK(q.find("instruction describes") == std::string::npos);
  r.voices = 0;
  r.voice = false;
  q = build_enhance_prompt(r);
  CHECK(q.find("the model chooses each voice") != std::string::npos);

  auto e = parse_enhance_reply(
      R"({"prompt": "Captain: [tired] Status report.\nEngineer: [nervous])"
      R"( Not great.", "title": "Reactor"})");
  REQUIRE_OK(e);
  CHECK(e->prompt ==
        "Captain: [tired] Status report.\nEngineer: [nervous] Not great.");
  CHECK(partial_enhance_reply(R"({"prompt": "Captain: [tired] Sta)") ==
        "Captain: [tired] Sta");
}

TEST(assist, names_leave_markdown_out)
{
  CHECK(without_markdown("# Harbour at dawn\n\nA **red** *boat*, "
                         "<u>snake_case</u> ~~old~~ `seed` _soft_ "
                         "***both***") ==
        "Harbour at dawn\n\nA red boat, snake_case old seed soft both");
  CHECK(without_markdown("## Shot 2: open sea") == "Shot 2: open sea");
  CHECK(without_markdown("镜头推进，海面泛着**金色**的光") ==
        "镜头推进，海面泛着金色的光");
  CHECK(without_markdown("plain words") == "plain words");
}

// The suggestion as it is written: every cut of a reply reads as the
// prompt so far, and the whole reply as parse_enhance_reply reads it.
TEST(assist, a_reply_is_read_as_it_comes)
{
  const std::string reply =
      "```json\n{\"title\": \"Harbour\", \"prompt\": \"A **red** boat,\\n"
      "\\\"calm\\\" \\u00e9t\\u00e9 \\ud83d\\udea2 港口\", "
      "\"negative\": \"blur\"}\n```";
  auto whole = parse_enhance_reply(reply);
  CHECK(whole.ok());
  std::string last;
  for (std::size_t n = 0; n <= reply.size(); ++n) {
    const std::string now = partial_enhance_reply(reply.substr(0, n));
    // Valid UTF-8 at every cut, and it only ever grows.
    std::size_t i = 0;
    bool valid = true;
    while (i < now.size()) {
      if (utf8_next(now, i) == U'�') {
        valid = false;
      }
    }
    CHECK(valid);
    CHECK(now.starts_with(last));
    last = now;
  }
  CHECK(last == whole->prompt);
  CHECK(last == "A **red** boat,\n\"calm\" été \U0001F6A2 港口");
  // Nothing of the prompt yet: empty.
  CHECK(partial_enhance_reply("{\"title\": \"Harb").empty());
  CHECK(partial_enhance_reply("Sure! Here").empty());
  // An escape cut short is left out until it is whole.
  CHECK(partial_enhance_reply("{\"prompt\": \"a\\") == "a");
  CHECK(partial_enhance_reply("{\"prompt\": \"a\\u00") == "a");
  CHECK(partial_enhance_reply("{\"prompt\": \"a\\ud83d\\ude") == "a");
  // A rewriter's key; a song's parts, lists included.
  CHECK(partial_enhance_reply("{\"rewritten_prompt\": \"a fox") == "a fox");
  CHECK(partial_enhance_reply("{\"style\": \"Indie pop, warm\", "
                              "\"lyrics\": \"[Verse]\\nRain on") ==
        "Indie pop, warm\n\n[Verse]\nRain on");
  CHECK(partial_enhance_reply("{\"style\": [\"jazz\", \"trio\"], "
                              "\"lyrics\": [\"[Verse]\", \"la") ==
        "jazz, trio\n\n[Verse]\nla");
  // A value of no interest, nested, is passed over.
  CHECK(partial_enhance_reply("{\"meta\": {\"a\": [1, \"}\"]}, "
                              "\"prompt\": \"ok") == "ok");
}

// A model's prompt outline, written for what the prompt's row holds: a
// line per medium where it names one, its subjects numbered alike in
// each section, conditional lines kept or dropped -- in the UI's
// language, English otherwise.
TEST(assist, a_prompt_outline_follows_the_row)
{
  const Json outline = Json::array({
      "subjects:",
      "<Subject {subject}> is in {image}.",
      "<Subject {subject}> is in {video}.",
      "{audio} is a sound.",
      "{if none}<Subject 1> is someone.",
      "",
      "kept:",
      "{each image}<Subject {subject}>: fully_preserved",
      "{each video}<Subject {subject}>: weak_reference",
      "{if audio}The sound follows.",
      "",
      "{if video}only with a clip",
  });
  using K = RefKind;
  CHECK(prompt_outline(outline, "en", {K::Image, K::Audio, K::Image,
                                       K::Video}) ==
        "subjects:\n"
        "<Subject 1> is in <valtz_ref_img_0>.\n"
        "<Subject 2> is in <valtz_ref_img_1>.\n"
        "<Subject 3> is in <valtz_ref_vid_0>.\n"
        "<valtz_ref_aud_0> is a sound.\n"
        "\n"
        "kept:\n"
        "<Subject 1>: fully_preserved\n"
        "<Subject 2>: fully_preserved\n"
        "<Subject 3>: weak_reference\n"
        "The sound follows.\n"
        "\n"
        "only with a clip");
  // Nothing in the row: the general lines; a section left empty closes
  // up, with no blank line at the end.
  CHECK(prompt_outline(outline, "en", {}) ==
        "subjects:\n"
        "<Subject 1> is someone.\n"
        "\n"
        "kept:");
  // By language: the UI's, its language alone, then English.
  const Json by_lang = {{"en", "Style: ..."}, {"zh-Hans", Json::array({
                            "风格：", "", "[Verse]"})}};
  CHECK(prompt_outline(by_lang, "zh-Hans", {}) == "风格：\n\n[Verse]");
  CHECK(prompt_outline({{"en", "E"}, {"zh", "Z"}}, "zh-Hans", {}) == "Z");
  CHECK(prompt_outline(by_lang, "fr", {}) == "Style: ...");
  CHECK(prompt_outline(Json(), "en", {}).empty());
}

// The built-in outlines are MiniMax's own prompt forms: Ref2VA's six
// sections, in order (VIDEO_PROMPT_WRITING_GUIDE_ref), FL2VA's three --
// and a song's style before its sections.
TEST(assist, built_in_outlines_follow_their_guides)
{
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto outline = [&](const char* id, const char* lang) {
    const auto* m = cat->find(id);
    return m ? prompt_outline(jget(m->prompting, "outline", Json()), lang,
                              {RefKind::Image, RefKind::Audio}, {0})
             : std::string();
  };
  for (const char* lang : {"en", "zh-Hans"}) {
    const std::string ref = outline("minimax-h3-ref2va", lang);
    std::size_t at = 0;
    for (const char* s : {"subject_definitions:\n", "summary:\n",
                          "retention_analysis:\n", "detailed_description:\n",
                          "overall_soundscape:\n", "non_diegetic_music:\n"}) {
      const auto next = ref.find(s, at);
      CHECK(next != std::string::npos);
      at = next == std::string::npos ? at : next;
    }
    CHECK(ref.find("<valtz_ref_img_0>") != std::string::npos);
    CHECK(ref.find("<valtz_ref_aud_0>") != std::string::npos);
    CHECK(ref.find("{") == std::string::npos);  // every marker spent
    // FL2VA opening on the row's picture: the base guide's I2VA line,
    // word for word; the fields with their text on their lines.
    const std::string fl = outline("minimax-h3-fl2va", lang);
    CHECK(fl.starts_with("For the target video, at 0.00 seconds into the "
                         "target video, <valtz_ref_img_0> (from [Shot 1]) "
                         "is fully referenced.\n\n"
                         "integrated_multimodal_description: [Shot 1]"));
    CHECK(fl.find("\n\noverall_soundscape:") != std::string::npos);
    CHECK(fl.find("\n\nnon_diegetic_music:") != std::string::npos);
    CHECK(fl.find("{") == std::string::npos);
    const std::string song = outline("yue2-3b", lang);
    CHECK(split_song(song).sections == 4);
  }
  CHECK(outline("krea2-turbo", "en").empty());
  // From words alone: no instruction line.
  const auto* fl2va = cat->find("minimax-h3-fl2va");
  REQUIRE(fl2va != nullptr);
  const Json fl_outline = jget(fl2va->prompting, "outline", Json());
  CHECK(prompt_outline(fl_outline, "en", {})
            .starts_with("integrated_multimodal_description: [Shot 1] ("));
  // Opening on one picture and ending on another (FL2VA): the base
  // guide's FL2VA line, its pictures bare as that case names them, at
  // the clip's length; one shot, reaching the last frame.
  for (const char* lang : {"en", "zh-Hans"}) {
    const std::string fl =
        prompt_outline(fl_outline, lang,
                       {RefKind::Image, RefKind::Audio, RefKind::Image},
                       {2, 0, 124.0 / 24.0});
    CHECK(fl.starts_with(
        "How the reference pictures align with the target video — "
        "<valtz_ref_img_1> (from Shot 1) aligns with the 0.00-second mark "
        "of the target video; <valtz_ref_img_0> (from Shot 1) aligns with "
        "the 5.17-second mark of the target video.\n\n"
        "integrated_multimodal_description: [Shot 1]"));
    CHECK(fl.find("fully referenced") == std::string::npos);
    CHECK(fl.find("[Shot 2]") == std::string::npos);
    CHECK(fl.find("{") == std::string::npos);
    const auto desc = fl.find("integrated_multimodal_description");
    CHECK(fl.find("<valtz_ref_img_1>", desc) < fl.find("<valtz_ref_img_0>",
                                                       desc));
  }
  // A last frame alone: the base guide's L2VA line -- <Picture 1> at the
  // clip's end, of its final shot -- and a shot that lands on it.
  {
    const std::string l2 = prompt_outline(fl_outline, "en",
                                          {RefKind::Image}, {-1, 0, 6.0});
    CHECK(l2.starts_with(
        "How the reference pictures align with the target video — "
        "<valtz_ref_img_0> (from [Shot 1]) aligns with the 6.00-second "
        "mark of the target video.\n\n"
        "integrated_multimodal_description: [Shot 1] (Begin from a "
        "plausible earlier moment"));
    CHECK(l2.find("settling into its pose") != std::string::npos);
    CHECK(l2.find("fully referenced") == std::string::npos);
    CHECK(l2.find("[Shot 2]") == std::string::npos);
    CHECK(l2.find("{") == std::string::npos);
  }
  // A keyframe that is no picture is none.
  CHECK(prompt_outline(fl_outline, "en", {RefKind::Audio, RefKind::Image},
                       {0, -1})
            .starts_with("integrated_multimodal_description: [Shot 1] ("));
  CHECK(prompt_outline(fl_outline, "en", {RefKind::Image, RefKind::Audio},
                       {-1, 1})
            .starts_with("integrated_multimodal_description: [Shot 1] ("));
}

// Stacked markers at a line's head must all hold; {first} and {last}
// name the keyframes wherever they are in the row.
TEST(assist, an_outline_s_keyframe_markers)
{
  const Json outline = Json::array({
      "{if first}{unless last}opens on {first}",
      "{if first}{if last}{first} to {last} in {seconds} s",
      "{unless first}from words",
  });
  using K = RefKind;
  CHECK(prompt_outline(outline, "en", {K::Video, K::Image}, {1}) ==
        "opens on <valtz_ref_img_0>");
  CHECK(prompt_outline(outline, "en", {K::Image, K::Video, K::Image},
                       {0, 2, 2.5}) ==
        "<valtz_ref_img_0> to <valtz_ref_img_1> in 2.50 s");
  CHECK(prompt_outline(outline, "en", {K::Image}) == "from words");
}

// MiniMax H3's own prompt-writing skill is built in, as an agent reads
// it -- SKILL.md, then the guide files it names -- and the catalog gives
// it to both H3 models: FL2VA the base guide, Ref2VA the full-reference
// one too.
TEST(assist, h3_s_own_skill_is_built_in)
{
  const std::string_view base = rewrite_prompt("minimax-h3-base");
  const std::string_view ref = rewrite_prompt("minimax-h3-ref");
  CHECK(base.starts_with("---\nname: h3-prompt-writing"));
  CHECK(base.find("# File: references/base-en.txt") != std::string::npos);
  CHECK(base.find("For the target video, at 0.00 seconds into the target "
                  "video, <Picture 1> (from [Shot 1]) is fully "
                  "referenced.") != std::string::npos);
  CHECK(base.find("# File: references/ref-en.txt") == std::string::npos);
  CHECK(ref.find("# File: references/base-en.txt") != std::string::npos);
  CHECK(ref.find("# File: references/ref-en.txt") != std::string::npos);
  CHECK(ref.find("| `retention_analysis` |") != std::string::npos);
  auto cat = models::Catalog::builtin();
  REQUIRE_OK(cat);
  const auto skill = [&](const char* id) {
    const auto* m = cat->find(id);
    return m ? jget<std::string>(jget(m->prompting, "enhance", Json()),
                                 "generate", "")
             : std::string();
  };
  CHECK(skill("minimax-h3-fl2va") == "minimax-h3-base");
  CHECK(skill("minimax-h3-ref2va") == "minimax-h3-ref");
}

// A clip asked of the assistant through its makers' guide: the guide
// whole, then what Valtz knows that the guide leaves to the writer --
// the mode, the length, the frame, the references by the model's names,
// the kinds there are none of -- and a reply section by section.
TEST(assist, a_clip_is_asked_for_through_its_guide)
{
  EnhanceRequest r;
  r.target = "video";
  r.system = std::string(rewrite_prompt("minimax-h3-base"));
  r.prompt = "she waves";
  r.seconds = 124.0 / 24.0;
  r.size = "832x480";
  r.video_mode = "I2VA";
  r.references = {"<Picture 1>: the picture the video opens on, "
                  "\"cat.jpg\" -- image 1 shown above"};
  const std::string i2va = build_enhance_prompt(r);
  CHECK(i2va.find("=== The skill ===") != std::string::npos);
  CHECK(i2va.find("# File: references/base-en.txt") != std::string::npos);
  CHECK(i2va.find("Mode: I2VA") != std::string::npos);
  CHECK(i2va.find("Valtz writes the I2VA instruction line itself") !=
        std::string::npos);
  CHECK(i2va.find("Length: 5.17 seconds. The video ends at 00:05.167") !=
        std::string::npos);
  CHECK(i2va.find("Frame: 832x480 (landscape).") != std::string::npos);
  CHECK(i2va.find("- <Picture 1>: the picture the video opens on") !=
        std::string::npos);
  CHECK(i2va.find("There is no <Video N> here.") != std::string::npos);
  CHECK(i2va.find("There is no <Picture N> here.") == std::string::npos);
  CHECK(i2va.find("{\"integrated_multimodal_description\": ") !=
        std::string::npos);
  CHECK(i2va.find("write every section in English") != std::string::npos);
  CHECK(i2va.ends_with("The user's request:\nshe waves"));

  r.system = std::string(rewrite_prompt("minimax-h3-ref"));
  r.video_mode = "Ref2VA";
  r.video_tasks = "video continuation + audio reference";
  r.references = {"<Video 1>: a clip, \"fox.mp4\" -- the clip the target "
                  "video continues from; its sound is <Audio 1>"};
  const std::string ref = build_enhance_prompt(r);
  CHECK(ref.find("Mode: full-reference (Ref2VA)") != std::string::npos);
  CHECK(ref.find("[video continuation + audio reference]") !=
        std::string::npos);
  CHECK(ref.find("There is no <Picture N> here.") != std::string::npos);
  CHECK(ref.find("There is no <Audio N> here.") == std::string::npos);
  CHECK(ref.find("{\"subject_definitions\": ") != std::string::npos);
  CHECK(ref.find("\"detailed_description\": ") != std::string::npos);

  // Opening on one picture and ending on another: the FL2VA case, its
  // pictures bare as the guide names them there -- none missing.
  r.system = std::string(rewrite_prompt("minimax-h3-base"));
  r.video_mode = "FL2VA";
  r.video_tasks.clear();
  r.references = {"Picture 1: the picture the video opens on (its first "
                  "frame), \"a.png\" -- image 1 shown above",
                  "Picture 2: the picture the video ends on (its last "
                  "frame), \"b.png\" -- image 2 shown above"};
  const std::string fl2va = build_enhance_prompt(r);
  CHECK(fl2va.find("Mode: FL2VA -- the video opens on Picture 1") !=
        std::string::npos);
  CHECK(fl2va.find("ends on Picture 2, its last frame at 5.17 seconds") !=
        std::string::npos);
  CHECK(fl2va.find("Valtz writes the FL2VA instruction line itself") !=
        std::string::npos);
  CHECK(fl2va.find("- Picture 2: the picture the video ends on") !=
        std::string::npos);
  CHECK(fl2va.find("There is no <Picture N> here.") == std::string::npos);
  CHECK(fl2va.find("There is no <Video N> here.") != std::string::npos);
  CHECK(fl2va.find("{\"integrated_multimodal_description\": ") !=
        std::string::npos);

  // Ending on one alone: the L2VA case, <Picture 1> its last frame, the
  // shot leading up to it.
  r.video_mode = "L2VA";
  r.references = {"<Picture 1>: the picture the video ends on (its last "
                  "frame), \"b.png\" -- image 1 shown above"};
  const std::string l2va = build_enhance_prompt(r);
  CHECK(l2va.find("Mode: L2VA -- the video ENDS on <Picture 1>, its last "
                  "frame at 5.17 seconds") != std::string::npos);
  CHECK(l2va.find("Do not open on the picture.") != std::string::npos);
  CHECK(l2va.find("Valtz writes the L2VA instruction line itself") !=
        std::string::npos);
  CHECK(l2va.find("There is no <Picture N> here.") == std::string::npos);
  CHECK(l2va.find("Mode: FL2VA") == std::string::npos);

  r.video_mode = "T2VA";
  r.references.clear();
  r.seconds = 0;
  const std::string t2va = build_enhance_prompt(r);
  CHECK(t2va.find("Mode: T2VA") != std::string::npos);
  CHECK(t2va.find("Length:") == std::string::npos);

  // Another video skill (an extension's) keeps the rewriter's framing
  // and reply (docs/EXTENSIONS.md).
  EnhanceRequest other;
  other.target = "video";
  other.system = "Rewrite the request. Reply {\"rewritten_prompt\": ...}";
  other.prompt = "a kite";
  const std::string own = build_enhance_prompt(other);
  CHECK(own.find("=== The skill ===") == std::string::npos);
  CHECK(own.find("Rewrite the request.") != std::string::npos);
}

// A clip's reply comes section by section and is put together in its
// guide's order and form, whatever order it came in -- a section a
// small model wrote inside another taken out, a timestamp on the first
// shot dropped -- also while it is still being written.
TEST(assist, a_clip_s_sections_are_put_together)
{
  auto base = parse_enhance_reply(
      "{\"non_diegetic_music\": \"N/A\", \"overall_soundscape\": "
      "\"Rain.\", \"integrated_multimodal_description\": "
      "\"[Shot 1] At 00:00.000, a fox runs. [Shot 2] At 00:03.000, it "
      "stops.\", \"title\": \"Fox\"}");
  REQUIRE_OK(base);
  CHECK(base->prompt ==
        "integrated_multimodal_description: [Shot 1] A fox runs. [Shot 2] "
        "At 00:03.000, it stops.\n\n"
        "overall_soundscape: Rain.\n\n"
        "non_diegetic_music: N/A");
  CHECK(base->title == "Fox");

  auto ref = parse_enhance_reply(
      "{\"subject_definitions\": [\"<Subject 1> is the fox in <Picture "
      "1>.\"], \"summary\": \"[reference generation] It runs.\", "
      "\"retention_analysis\": \"retention_analysis: <Subject 1> "
      "(appears in [Shot 1]): fully_preserved - its fur.\", "
      "\"detailed_description\": \"Live-action.\\n[Shot 1] The fox "
      "runs.\\n\\noverall_soundscape: Wind.\\n\\nnon_diegetic_music:"
      " N/A\"}");
  REQUIRE_OK(ref);
  CHECK(ref->prompt ==
        "subject_definitions:\n<Subject 1> is the fox in <Picture 1>.\n\n"
        "summary:\n[reference generation] It runs.\n\n"
        "retention_analysis:\n<Subject 1> (appears in [Shot 1]): "
        "fully_preserved - its fur.\n\n"
        "detailed_description:\nLive-action.\n[Shot 1] The fox runs.\n\n"
        "overall_soundscape:\nWind.\n\n"
        "non_diegetic_music:\nN/A");

  // As it comes: the sections so far, the last one cut where it is.
  CHECK(partial_enhance_reply(
            "{\"integrated_multimodal_description\": \"[Shot 1] A fox\", "
            "\"overall_soundscape\": \"Ra") ==
        "integrated_multimodal_description: [Shot 1] A fox\n\n"
        "overall_soundscape: Ra");
  CHECK(partial_enhance_reply("{\"subject_definitions\": \"<Sub") ==
        "subject_definitions:\n<Sub");
}

// Valtz's own SEGMENTS of a prompt (DESIGN §4q): "regenerate_prompt:" at
// a line's start, any case, to the end -- the model reads what is before.
TEST(assist, a_prompt_s_segments_are_valtz_s)
{
  const auto none = prompt_segments("a fox in snow\n");
  CHECK(none.body == "a fox in snow\n");
  CHECK(none.segments.empty());
  // A model's own section is no segment of Valtz's.
  CHECK(prompt_segments("overall_soundscape: wind").segments.empty());
  const auto one = prompt_segments(
      "<Picture 1> walks on.\n\n  Regenerate_Prompt : a woman in red\n"
      "walks along the shore.\n");
  CHECK(one.body == "<Picture 1> walks on.");
  REQUIRE(one.segments.contains("regenerate_prompt"));
  CHECK(one.segments.at("regenerate_prompt") ==
        "a woman in red\nwalks along the shore.");
  // An empty one is none; the words are written back as read.
  CHECK(prompt_segments("a fox\nregenerate_prompt:  \n").segments.empty());
  CHECK(prompt_segments("a fox\nregenerate_prompt:").body == "a fox");
  CHECK(with_segments("a fox ", one.segments) ==
        "a fox\n\nregenerate_prompt: a woman in red\nwalks along the "
        "shore.");
  CHECK(with_segments("a fox", {}) == "a fox");
  const auto back = prompt_segments(with_segments("a fox", one.segments));
  CHECK(back.body == "a fox");
  CHECK(back.segments == one.segments);
}

// What a REFINE on FL2VA reads where none is given, made from a Ref2VA
// prompt: its six sections as the base guide's three, its labels words.
TEST(assist, a_refine_s_words_are_made_from_the_prompt)
{
  CHECK(refine_prompt(
            "subject_definitions:\n<Subject 1> is the woman in <Picture "
            "1>.\n\nsummary:\n[reference generation] She walks.\n\n"
            "retention_analysis:\n<Subject 1>: fully_preserved.\n\n"
            "detailed_description:\nLive-action.\n[Shot 1] <Subject 1> "
            "walks along the shore.\n\noverall_soundscape:\nWaves.\n\n"
            "non_diegetic_music:\nN/A") ==
        "integrated_multimodal_description: subject 1 is the woman in "
        "picture 1.\nLive-action.\n[Shot 1] subject 1 walks along the "
        "shore.\n\noverall_soundscape: Waves.\n\n"
        "non_diegetic_music: N/A");
  CHECK(refine_prompt("<Picture 1> sings <Audio 1> into a microphone ") ==
        "picture 1 sings audio 1 into a microphone");
  // Not a label: as it is.
  CHECK(refine_prompt("a <b>bold</b> <Picture x>") ==
        "a <b>bold</b> <Picture x>");
  CHECK(refine_prompt("  ").empty());
}

// THE MICRO AGENT's name for a prompt (DESIGN §9c): asked of its words
// alone -- segments, Markdown and the row's tags as words -- and its
// reply read leniently: a label, quotes, end punctuation off; a sentence
// is no title.
// A TRAINING SAMPLE's caption (the trainer's auto captions): the request
// names the trigger, what it means, the frames of a clip; the reply is
// read leniently -- its label, quotes and thinking off, its first
// paragraph alone, the trigger as given.
TEST(assist, a_training_sample_is_captioned_by_its_trigger)
{
  const std::string q = assist::training_caption_request(
      "sks", "a red tin robot", 3);
  CHECK(q.find("3 frames") != std::string::npos);
  CHECK(q.find("BEGINS with the word \"sks\"") != std::string::npos);
  CHECK(q.find("a red tin robot") != std::string::npos);
  CHECK(q.find("how things move") != std::string::npos);
  CHECK(assist::training_caption_request("", "", 1).find("ohwx") !=
        std::string::npos);
  CHECK(assist::training_caption(
            "Caption: \"SKS sits on a bench in the rain.\"", "sks") ==
        "sks sits on a bench in the rain.");
  CHECK(assist::training_caption(
            "<think>look</think>\n\nsks walks a beach.\n\nNote: sunny",
            "sks") == "sks walks a beach.");
  CHECK(assist::training_caption("\u201csks at dusk\u201d", "sks") ==
        "sks at dusk");
  CHECK(assist::training_caption("   \n", "sks").empty());
}

TEST(assist, a_micro_agents_name_is_asked_and_read)
{
  const std::string q = micro_name_request(
      "**A red fox** beside <valtz_ref_img_0> in the snow\n\n"
      "regenerate_prompt: not for it");
  CHECK(q.find("A red fox beside picture 1 in the snow") !=
        std::string::npos);
  CHECK(q.find("regenerate_prompt") == std::string::npos);
  CHECK(q.find("**") == std::string::npos);
  CHECK(micro_name("Fox in the Snow") == "Fox in the Snow");
  CHECK(micro_name("\n  Title: \"Fox at Dawn.\"\nmore") == "Fox at Dawn");
  CHECK(micro_name("**Fox at Dawn**") == "Fox at Dawn");
  CHECK(micro_name("\xe2\x80\x9c\xe9\x9b\xaa\xe5\x9c\xb0\xe7\x8b\x90"
                   "\xe7\x8b\xb8\xe3\x80\x82\xe2\x80\x9d") ==
        "\xe9\x9b\xaa\xe5\x9c\xb0\xe7\x8b\x90\xe7\x8b\xb8");
  CHECK(micro_name("A red fox trotting through fresh snow at dawn while "
                   "the camera tracks beside it")
            .empty());
  CHECK(micro_name("  \n ").empty());
  CHECK(micro_name("\"\"").empty());
}

// A Ref2VA clip's words for its 2K pass, with the micro agent (DESIGN
// §9c): asked only what each picture shows -- a casting note's phrase --
// its reply read leniently (a pose or a place left out, an article put
// before it), the phrases put in the labels' place by Valtz, the
// prompt's action as it was.
TEST(assist, a_micro_agents_pictures_take_the_labels_place)
{
  const std::string q = micro_refine_request(2);
  CHECK(q.find("Picture 1 to Picture 2") != std::string::npos);
  CHECK(q.find("Picture 2: <phrase>") != std::string::npos);
  CHECK(micro_refine_request(1).find("Picture 1: <phrase>\n") !=
        std::string::npos);
  const auto ph = micro_pictures(
      "Here:\n* Picture 2: A sleeping orange fox with white markings, "
      "curled up in the snow.\nPicture 1: red fox with thick fur, "
      "black-tipped ears\nPicture 3: out of range", 2);
  REQUIRE(ph.size() == 2);
  CHECK(ph[0] == "a red fox with thick fur, black-tipped ears");
  CHECK(ph[1] == "an orange fox with white markings");
  CHECK(micro_pictures("nothing", 1) == std::vector<std::string>{""});
  CHECK(micro_refine_words(
            "<Picture 1> wakes up. Then <Picture 2> trots after "
            "<Picture 1>'s tail.", ph) ==
        "A red fox with thick fur, black-tipped ears wakes up. Then an "
        "orange fox with white markings trots after a red fox with thick "
        "fur, black-tipped ears's tail.");
  // The full-reference six as the base three, the labels the phrases.
  CHECK(micro_refine_words(
            "subject_definitions:\n<Subject 1> is <Picture 1>.\n\n"
            "detailed_description:\n[Shot 1] <Subject 1> runs.\n\n"
            "overall_soundscape:\nWind.",
            {"a red fox"}) ==
        "integrated_multimodal_description: subject 1 is a red fox.\n"
        "[Shot 1] subject 1 runs.\n\noverall_soundscape: Wind.");
  // No phrase: no words of the micro agent's.
  CHECK(micro_refine_words("<Picture 1> runs.", {""}).empty());
}

// A Ref2VA clip refined on another model: the enhancer is asked for its
// words too, and they land after the clip's sections as Valtz's segment
// -- the reply whole, and as it comes.
TEST(assist, a_regenerated_clip_s_words_are_written_by_the_enhancer)
{
  EnhanceRequest r;
  r.target = "video";
  r.system = "The skill.";
  r.video_mode = "Ref2VA";
  r.prompt = "she walks along the shore";
  CHECK(build_enhance_prompt(r).find("regenerate_prompt") ==
        std::string::npos);
  r.regenerate = true;
  CHECK(build_enhance_prompt(r).find("\"regenerate_prompt\"") !=
        std::string::npos);
  auto reply = parse_enhance_reply(
      "{\"subject_definitions\": \"<Subject 1> is the woman in <Picture "
      "1>.\", \"detailed_description\": \"[Shot 1] She walks.\", "
      "\"overall_soundscape\": \"Waves.\", \"non_diegetic_music\": "
      "\"N/A\", \"regenerate_prompt\": \"A woman in a red coat walks "
      "along a grey shore at dusk.\", \"title\": \"Shore\"}");
  REQUIRE_OK(reply);
  const auto segs = prompt_segments(reply->prompt);
  CHECK(segs.body.starts_with("subject_definitions:\n<Subject 1>"));
  CHECK(segs.body.ends_with("non_diegetic_music:\nN/A"));
  CHECK(segs.segments.at("regenerate_prompt") ==
        "A woman in a red coat walks along a grey shore at dusk.");
  CHECK(partial_enhance_reply(
            "{\"detailed_description\": \"[Shot 1] She walks.\", "
            "\"regenerate_prompt\": \"A woman in a red") ==
        "detailed_description:\n[Shot 1] She walks.\n\n"
        "regenerate_prompt: A woman in a red");
}

// The model's names in a suggestion made the row's tags, in one pass:
// what the prompt box binds; names not listed stay.
TEST(assist, a_suggestion_s_names_become_the_row_s_tags)
{
  const std::vector<std::pair<std::string, std::string>> names = {
    {"<Picture 1>", "<valtz_ref_img_0>"},
    {"<Picture 10>", "<valtz_ref_img_9>"},
    {"<Audio 1>", "<valtz_ref_aud_0>"},
  };
  CHECK(retag("<Subject 1> is in <Picture 1>; <Picture 10> and <Audio 1>, "
              "<Audio 2>.", names) ==
        "<Subject 1> is in <valtz_ref_img_0>; <valtz_ref_img_9> and "
        "<valtz_ref_aud_0>, <Audio 2>.");
  CHECK(retag("<Picture 1>", {}) == "<Picture 1>");
  // FL2VA's bare names: whole words only.
  const std::vector<std::pair<std::string, std::string>> bare = {
    {"Picture 1", "<valtz_ref_img_1>"},
    {"Picture 2", "<valtz_ref_img_0>"},
  };
  CHECK(retag("Picture 1 (from Shot 1); Picture 2. Picture 10, "
              "APicture 1, Picture 1x", bare) ==
        "<valtz_ref_img_1> (from Shot 1); <valtz_ref_img_0>. Picture 10, "
        "APicture 1, Picture 1x");
}

// A sound TRANSCRIBED (DESIGN §4h): Qwen3-ASR's lines, their language
// taken off their words; BEATs' windows joined into events, each label's
// touching windows one span at its best score; the summary of both.
TEST(assist, a_transcript_is_summarized)
{
  using namespace valtz::assist;
  auto l = transcript_line(
      {{"text", "language English<asr_text> Hello there. "},
       {"start_us", 400000}, {"end_us", 3200000}});
  REQUIRE(l.has_value());
  CHECK(l->text == "Hello there.");
  CHECK(l->language == "English");
  CHECK(std::abs(l->start - 0.4) < 1e-9 && std::abs(l->end - 3.2) < 1e-9);
  CHECK(!transcript_line({{"text", "language None<asr_text>  "}}));
  const std::vector<Json> windows = {
    {{"timestamp_us", 0}, {"duration_us", 10000000},
     {"tags", {{{"label", "Speech"}, {"score", 0.9}},
               {{"label", "Music"}, {"score", 0.2}}}}},
    {{"timestamp_us", 8000000}, {"duration_us", 10000000},
     {"tags", {{{"label", "Speech"}, {"score", 0.8}},
               {{"label", "Music"}, {"score", 0.5}}}}},
    {{"timestamp_us", 30000000}, {"duration_us", 10000000},
     {"tags", {{{"label", "Speech"}, {"score", 0.7}}}}},
  };
  auto ev = sound_events(windows);
  REQUIRE(ev.size() == 3);
  CHECK(ev[0].label == "Speech" && ev[0].start == 0 && ev[0].end == 18 &&
        std::abs(ev[0].score - 0.9) < 1e-9);
  CHECK(ev[1].label == "Music" && ev[1].start == 8 && ev[1].end == 18);
  CHECK(ev[2].label == "Speech" && ev[2].start == 30);
  Transcript t;
  t.seconds = 40;
  t.tagged = true;
  t.lines = {*l};
  t.events = ev;
  const auto s = transcript_summary("talk.wav", t);
  CHECK(s.starts_with("# Transcript of talk.wav (00:40) · English\n"));
  CHECK(s.find("[00:00.4 - 00:03.2] Hello there.\n") != std::string::npos);
  CHECK(s.find("## Sound events\n[00:00 - 00:18] Speech (90%)") !=
        std::string::npos);
  t.lines.clear();
  t.tagged = false;
  const auto quiet = transcript_summary("talk.wav", t);
  CHECK(quiet.find("(no speech)") != std::string::npos);
  CHECK(quiet.find("Sound events") == std::string::npos);
}


// A clip summarized (DESIGN §4i): the stage's beats read as scenes and
// the whole, written as Markdown -- the whole first, then each scene with
// its span, the last kept within the clip -- and the language the model
// writes in named from the interface's.
TEST(assist, a_video_summary_is_written)
{
  const auto sc = assist::summary_scene(
      {{"kind", "scene"}, {"index", 0}, {"start", 0.0}, {"end", 11.0},
       {"frames", 11}, {"at_cut", true}, {"text", "A woman holds a bird."}});
  REQUIRE(sc);
  CHECK(sc->end == 11.0);
  CHECK(sc->frames == 11);
  CHECK(sc->at_cut);
  CHECK(!assist::summary_scene({{"kind", "scene"}, {"text", ""}}));
  // A model that reasoned first, thinking off: its words after it alone.
  const auto th = assist::summary_scene(
      {{"kind", "scene"},
       {"text", "Let me look.<|__vpipe_think_end__|>\nA dock."}});
  REQUIRE(th);
  CHECK(th->text == "A dock.");
  CHECK(!assist::summary_scene(
      {{"kind", "scene"}, {"text", "Still thinking<|__vpipe_think_end__|>"}}));
  CHECK(!assist::summary_scene({{"kind", "overall"}, {"text", "x"}}));
  CHECK(assist::summary_overall({{"kind", "overall"}, {"text", "All."}}) ==
        "All.");
  CHECK(assist::summary_overall({{"kind", "scene"}, {"text", "x"}}).empty());

  assist::VideoSummary v;
  v.seconds = 37.8;
  v.every = 1;
  v.overall = "A clockmaker and her bird.";
  v.scenes.push_back(*sc);
  v.scenes.push_back({11.0, 39.0, 28, false, "A kitchen counter."});
  const std::string t = assist::summary_text("montage.mp4", v);
  CHECK(t.starts_with("# Summary of montage.mp4 (0:37)\n\n"
                      "A clockmaker and her bird.\n"));
  CHECK(t.find("**0:00 - 0:11** A woman holds a bird.") !=
        std::string::npos);
  // The last scene's end, at the clip's.
  CHECK(t.find("**0:11 - 0:37** A kitchen counter.") != std::string::npos);
  CHECK(assist::to_json(v)["scenes"][1]["end"].get<double>() == 37.8);
  v.scenes.clear();
  CHECK(assist::summary_text("x", v).find("(nothing seen)") !=
        std::string::npos);

  CHECK(assist::language_name("zh-Hans") == "Simplified Chinese");
  CHECK(assist::language_name("zh-Hant-TW") == "Traditional Chinese");
  CHECK(assist::language_name("fr-CA") == "French");
  CHECK(assist::language_name("en") == "English");
  CHECK(assist::language_name("") == "English");
  CHECK(assist::language_name("tlh") == "English");
}

// A reference the subjects never name by its label -- "Fox Character is
// the fox" -- is defined all the same, after the subjects given; a sound
// reused is the soundtrack, in its guide's words.
TEST(assist, a_reference_the_subjects_leave_out_is_defined)
{
  assist::ShotText t;
  t.description = "[Shot 1] The fox says hello in a forest clearing.";
  t.subjects = "Fox Character is the fox character.";
  t.clips = {"<Video 1>"};
  t.sounds = {"<Audio 1>"};
  t.sound_reused = true;
  const std::string p = assist::shot_prompt(t);
  CHECK(p.find("Fox Character is the fox character.\n<Subject 1> is who "
               "or what <Video 1> shows.") != std::string::npos);
  CHECK(p.find("<Audio 1> is reused 1:1 as the target video's complete "
               "final audio track.") != std::string::npos);
  CHECK(p.find("[reference generation + audio reuse]") !=
        std::string::npos);
  // Named in them: nothing added.
  t.subjects = "<Subject 1> is the fox in <Video 1>.";
  const std::string q = assist::shot_prompt(t);
  CHECK(q.find("who or what <Video 1> shows") == std::string::npos);
}

// A SHOT's prompt (the agent's generate_video): the description's shots
// are its own clip's -- a model writing a scene numbers them through it --
// and a continuation given no subjects names what its clip shows.
TEST(assist, a_shot_counts_its_own_shots)
{
  ShotText t;
  t.description = "[Shot 2] At 00:04.000, he looks up. [Shot 3] At "
                  "00:06.500, the beam sweeps over him.";
  t.continued = "<Video 1>";
  t.continued_sound = "<Audio 1>";
  const std::string p = shot_prompt(t);
  CHECK(p.find("[Shot 1] The shot continues seamlessly from the final "
               "moment of <Video 1>. he looks up. [Shot 2] At 00:02.500, "
               "the beam sweeps over him.") != std::string::npos);
  CHECK(p.find("[Shot 3]") == std::string::npos);
  CHECK(p.find("<Subject 1> is everyone and everything seen in <Video 1>") !=
        std::string::npos);
  CHECK(p.find("<Subject 1> (appears in [Shot 1]): fully_preserved") !=
        std::string::npos);
  // No summary given: what the description says happens, its markers
  // and times left out.
  CHECK(p.find("[video continuation + audio reference] The target video "
               "continues directly from the end of <Video 1>. he looks up. "
               "the beam sweeps over him.\n") != std::string::npos);
  // Already its own: as written.
  ShotText w;
  w.description = "[Shot 1] A pier at dusk. [Shot 2] At 00:02.000, closer.";
  const std::string q = shot_prompt(w);
  CHECK(q.find("integrated_multimodal_description: [Shot 1] A pier at "
               "dusk. [Shot 2] At 00:02.000, closer.") != std::string::npos);
  // A picture referred to, no subjects: who or what it shows.
  ShotText r;
  r.description = "[Shot 1] He waves.";
  r.pictures = {"<Picture 1>"};
  CHECK(shot_prompt(r).find("<Subject 1> is who or what <Picture 1> "
                            "shows.") != std::string::npos);
  // Ending on a picture alone (L2VA): the guide's line, of the
  // description's final shot, at the clip's length.
  ShotText e;
  e.description = "[Shot 1] A door, closed. [Shot 2] At 00:03.000, it "
                  "swings open onto <Picture 1>.";
  e.last = "<Picture 1>";
  e.seconds = 5.17;
  CHECK(shot_prompt(e).starts_with(
      "How the reference pictures align with the target video — <Picture "
      "1> (from [Shot 2]) aligns with the 5.17-second mark of the target "
      "video.\n\nintegrated_multimodal_description: [Shot 1] A door"));
}

// A model that thinks streams its reasoning between vpipe's markers: the
// suggestion is what it says after. And a model maker's task prompt takes
// the request as Python's str.format does; MiniMax-H3-Image-PE's answer
// reads as a caption and the ratio it was written for.
TEST(assist, an_expanders_reply_is_read_after_its_thinking)
{
  using namespace valtz::assist;
  const std::string s(kThinkStart), e(kThinkEnd);
  CHECK(outside_thinking("plain {\"prompt\": \"x\"}") ==
        "plain {\"prompt\": \"x\"}");
  CHECK(outside_thinking(s + "a {draft}" + e + "{\"a\": 1}") ==
        "{\"a\": 1}");
  CHECK(outside_thinking(s + "still thinking {\"x\":") == "");
  // A stream that began inside its block: everything before the end.
  CHECK(outside_thinking("reasoning" + e + " answer") == " answer");
  CHECK(outside_thinking("a" + s + "b" + e + "c" + s + "d" + e + "e") ==
        "ace");
  // What is inside, for the person: blocks joined, trimmed, an open one
  // to the end, a stream that began inside one from its start.
  CHECK(inside_thinking("plain") == "");
  CHECK(inside_thinking("a" + s + " b " + e + "c" + s + "\nd\n" + e) ==
        "b\n\nd");
  CHECK(inside_thinking(s + "still thinking" ) == "still thinking");
  CHECK(inside_thinking("reasoning " + e + " answer") == "reasoning");
  CHECK(py_format("x {{\"k\":\"v\"}} input: {}\nout:", "a {fox}") ==
        "x {\"k\":\"v\"} input: a {fox}\nout:");
  const std::string reply =
      s + "draft {\"expanded_caption\": \"no\"}" + e +
      "{\"expanded_caption\": \"A white lighthouse.\", "
      "\"aspect_ratio\": \"3:4\"}";
  auto r = parse_enhance_reply(outside_thinking(reply));
  REQUIRE_OK(r);
  CHECK(r->prompt == "A white lighthouse.");
  CHECK(r->aspect == "3:4");
  CHECK(partial_enhance_reply(outside_thinking(
            s + "x" + e + "{\"expanded_caption\": \"A white li")) ==
        "A white li");
  CHECK(partial_enhance_reply(outside_thinking(
            s + "{\"expanded_caption\": \"no")) == "");
}

// A reply's room in a helper's context: as asked where it fits; past it
// the answer and the reasoning sharing what is left, the answer never
// below half its budget -- else it does not fit (refused before it
// runs). MAGI-2's measured template on a 24 GB Mac's 32,768.
TEST(assist, a_reply_is_fitted_to_the_helpers_context)
{
  using namespace valtz::assist;
  auto r = reply_room(2048, 0, 32768, 3000);
  CHECK(r.fits && r.answer == 2048 && r.reasoning == 0);
  // Unknown context: as asked.
  r = reply_room(16384, 8192, 0, 50000);
  CHECK(r.fits && r.answer == 16384 && r.reasoning == 8192);
  // MAGI-2: 16,245 read, 16,384 asked -- the answer what is left.
  r = reply_room(16384, 0, 32768, 16245);
  CHECK(r.fits && r.answer == 32768 - 16245 - 512);
  // With thinking: the two in proportion, within the room.
  r = reply_room(16384, 8192, 32768, 16245);
  CHECK(r.fits);
  CHECK(r.answer + r.reasoning == 32768 - 16245 - 512);
  CHECK(r.answer >= 8192 && r.reasoning > 0);
  // Not even half the answer's budget left: refused.
  r = reply_room(4096, 0, 8192, 6500);
  CHECK(!r.fits);
  // A small budget whole, or nothing.
  r = reply_room(200, 0, 8192, 7400);
  CHECK(r.fits && r.answer == 200);
  CHECK(prompt_tokens(std::string(3000, 'a'), 0) == 750 + 64);
  CHECK(prompt_tokens("", 416) == 480);
  // A picture by its size: a clip's frame upright or not, a thumbnail, one
  // past the tower's most, one not read.
  CHECK(picture_tokens(576, 320) == 208);
  CHECK(picture_tokens(320, 576) == 208);
  CHECK(picture_tokens(1152, 640) == 728);
  CHECK(picture_tokens(512, 384) == 208);
  CHECK(picture_tokens(513, 513) == 17 * 17 + 8);
  CHECK(picture_tokens(8192, 8192) == kMostPictureTokens + 8);
  CHECK(picture_tokens(0, 0) == 1600);
  // A CJK character a token, whatever its three bytes.
  CHECK(prompt_tokens("\xE7\x8B\x90\xE7\x8B\xB8", 0) == 2 + 64);
}

// A reply's JSON mended where a helper breaks it plainly (2026-12-08,
// reported: Qwen4 35B-A3B thinking at "low", one H3 clip in five): a key
// folded into the value before it, the guide's text form written inside
// the JSON -- the sections in the first value too -- and raw line breaks
// in a string. Read as meant; nothing else guessed.
TEST(assist, a_reply_with_a_key_folded_into_a_value_is_mended)
{
  using namespace valtz::assist;
  const std::string reply =
      "{\"integrated_multimodal_description\": \"[Shot 1] A red fox trots "
      "through the pines.\\n\\noverall_soundscape: Snow crunches.\\n\\n"
      "non_diegetic_music: Low strings.\\n\\ntitle: Dawn Fox\", "
      "\"overall_soundscape\": \"Muffled snow crunches under its paws."
      "\\n\\nnon_diegetic_music\": \"Sustained low strings, then a "
      "single held note.\", \"title\": \"Dawn Fox in Pines\"}";
  auto r = parse_enhance_reply(reply);
  REQUIRE_OK(r);
  CHECK(r->title == "Dawn Fox in Pines");
  // Each section once, its own key's words.
  CHECK(r->prompt ==
        "integrated_multimodal_description: [Shot 1] A red fox trots "
        "through the pines.\n\noverall_soundscape: Muffled snow crunches "
        "under its paws.\n\nnon_diegetic_music: Sustained low strings, "
        "then a single held note.");
  // A key left bare after the value before it: its quote read as the
  // value's end (one in ten, the same helper).
  const std::string bare =
      "{\"integrated_multimodal_description\": \"[Shot 1] A fox stops."
      "\\n\\noverall_soundscape: Snow crunches.\\n\\n"
      "non_diegetic_music: Low strings.\\n\\n\"title\": \"Fox at Dawn\"}";
  auto b = parse_enhance_reply(bare);
  REQUIRE_OK(b);
  CHECK(b->title == "Fox at Dawn");
  CHECK(b->prompt ==
        "integrated_multimodal_description: [Shot 1] A fox stops.\n\n"
        "overall_soundscape: Snow crunches.\n\nnon_diegetic_music: Low "
        "strings.");
  // Quotes inside a value unescaped, its title written among its
  // sections (two in twenty, the same helper): read, the title no
  // section's words.
  const std::string quoted =
      "{\"integrated_multimodal_description\": \"[Shot 1] A fox stops."
      "\\n\\noverall_soundscape: Snow crunches.\\n\\n"
      "non_diegetic_music: Low strings.\\n\\ntitle: \"Fox at Dawn\"\", "
      "\"overall_soundscape\": \"\", \"title\": \"\"}";
  auto q = parse_enhance_reply(quoted);
  REQUIRE_OK(q);
  CHECK(q->prompt ==
        "integrated_multimodal_description: [Shot 1] A fox stops.\n\n"
        "overall_soundscape: Snow crunches.\n\nnon_diegetic_music: Low "
        "strings.");
  // A value written as several strings, a line each (2026-12-17:
  // Ternary-Bonsai 2, three in ten of a clip with several subjects):
  // joined; a list's strings left a list's.
  auto l = extract_json_object(
      "{\n  \"subject_definitions\": \"<Subject 1> is a fox.\",\n  "
      "\"<Subject 2> is a \"red\" boat.\",\n\"<Subject 3> is a pier.\",\n"
      "  \"tags\": [\"a\", \"b\"],\n  \"title\": \"Fox\", \"at Dawn\"}");
  REQUIRE_OK(l);
  CHECK(l->size() == 3);
  CHECK((*l)["subject_definitions"] ==
        "<Subject 1> is a fox.\n<Subject 2> is a \"red\" boat.\n"
        "<Subject 3> is a pier.");
  CHECK((*l)["tags"] == Json::array({"a", "b"}));
  CHECK((*l)["title"] == "Fox\nat Dawn");
  // The object closed early, after those strings or a first value that
  // reads by itself: the keys after it kept.
  for (const char* t :
       {"{\"subject_definitions\": \"a\",\n\"b\"\n},\n\"summary\": \"s\"},\n"
        "\"title\": \"T\"\n}",
        "{\"subject_definitions\": \"a\\nb\"}, \"summary\": \"s\", "
        "\"title\": \"T\"}"}) {
    auto e = extract_json_object(t);
    REQUIRE_OK(e);
    CHECK(e->size() == 3);
    CHECK((*e)["subject_definitions"] == "a\nb");
    CHECK((*e)["summary"] == "s" && (*e)["title"] == "T");
  }
  // Words after a whole object are no keys of it.
  auto w = extract_json_object("{\"a\": 1}, \"b\" is said");
  REQUIRE_OK(w);
  CHECK(w->size() == 1);
  // After a value that is no string: not guessed at.
  CHECK(!extract_json_object("{\"a\": 1, \"b\"}").ok());
  // Raw line breaks and tabs in a string.
  auto j = extract_json_object("{\"prompt\": \"one\nline\ttwo\"}");
  REQUIRE_OK(j);
  CHECK((*j)["prompt"] == "one\nline\ttwo");
  // A key folded where none breaks a line: not guessed at.
  CHECK(!extract_json_object("{\"a\": \"x b\": \"y\"}").ok());
  // A key's quotes escaped as if inside the value before it (one in
  // thirty): the value never closed.
  const std::string escaped =
      "{\"integrated_multimodal_description\": \"[Shot 1] A fox stops."
      "\\n\\noverall_soundscape: Snow crunches.\\n\\n"
      "non_diegetic_music: Low strings.\\n\\n\\\"title\\\": "
      "\\\"Fox at Dawn\\\"}";
  auto x = parse_enhance_reply(escaped);
  REQUIRE_OK(x);
  CHECK(x->title == "Fox at Dawn");
  CHECK(x->prompt ==
        "integrated_multimodal_description: [Shot 1] A fox stops.\n\n"
        "overall_soundscape: Snow crunches.\n\nnon_diegetic_music: Low "
        "strings.");
  // An answer written inside a thinking block never closed: there.
  const std::string ts(kThinkStart), te(kThinkEnd);
  CHECK(open_thinking(ts + "{\"a\": 1}") == "{\"a\": 1}");
  CHECK(open_thinking(ts + "x" + te + "{\"a\": 1}").empty());
  CHECK(open_thinking("{\"a\": 1}").empty());
  // Reasoning before the answer, its quotes and colons throwing the
  // mending off (Qwen4 writing a plan's actions, 2026-12-21): the
  // answer whole, never an object inside it with more keys.
  auto told = extract_json_object(
      "Moment 1: \"the girl, seen only in part\" -- name her \"<Person "
      "2>\"? Hmm: \"the second girl's arm\nis visible.\n\nJSON output.\n"
      "{\"shots\": [[\"<Person 1> kneels.\", \"<Person 2> laughs.\"]],\n"
      "\"environments\": [{\"name\": \"Room\", \"look\": \"A room.\", "
      "\"shots\": [1]}]}");
  REQUIRE_OK(told);
  CHECK(told->contains("shots"));
  CHECK(told->contains("environments"));
  // A plain object untouched.
  auto k = extract_json_object("text {\"a\": \"b: c\", \"n\": 1} more");
  REQUIRE_OK(k);
  CHECK((*k)["a"] == "b: c");
}

// VIDU S3's skills (assist/vidu.h): the helper told the clip's length,
// which picture is which label and how to reply -- one segment up to
// six seconds, a timeline past them -- and its reply read as the prompt
// itself: a timeline checked and written an entry a line, sections from
// their first heading, a fence or a preamble dropped; neither refused.
// What Start makes of either is the words as written.
TEST(assist, a_vidu_prompt_is_written_by_its_makers_skill)
{
  ViduBrief b;
  b.avatar = true;
  b.seconds = 3;
  b.first_shown = true;
  b.references = 2;
  b.request = "She waves, then puts on <the hat>.";
  const std::string one = vidu_request("SKILL TEXT\n", b);
  CHECK(one.find("SKILL TEXT\n\n=== This request ===") !=
        std::string::npos);
  CHECK(one.find("<Image1> (picture 2 shown), <Image2> (picture 3 "
                 "shown).") != std::string::npos);
  CHECK(one.find("ONE segment of 3 seconds") != std::string::npos);
  CHECK(one.find("no one to ask") != std::string::npos);
  CHECK(one.ends_with("She waves, then puts on <the hat>.\n"));
  CHECK(vidu_one_segment(5.5));
  CHECK(!vidu_one_segment(6));
  b.seconds = 11.5;
  b.references = 0;
  const std::string tl = vidu_request("S", b);
  CHECK(tl.find("JSON timeline ONLY") != std::string::npos);
  CHECK(tl.find("from 0 to 11.5") != std::string::npos);
  CHECK(tl.find("I2V, None") != std::string::npos);
  b.avatar = false;
  b.seconds = 4;
  b.references = 1;
  const std::string ed = vidu_request("S", b);
  CHECK(ed.find("Vidu S3 Editing") != std::string::npos);
  CHECK(ed.find("<Video1> is the source clip; the first picture shown")
        != std::string::npos);
  CHECK(ed.find("<Image1> (picture 2 shown).") != std::string::npos);
  CHECK(ed.find("six sections") != std::string::npos);

  const std::string sections =
      "# Multimodal Input Description\nNone\n\n# Visual Style\nWarm.";
  auto a = vidu_prompt("Here it is:\n\n" + sections + "\n", true);
  REQUIRE_OK(a);
  CHECK(*a == sections);
  auto f = vidu_prompt("```markdown\n" + sections + "\n```", false);
  REQUIRE_OK(f);
  CHECK(*f == sections);
  auto t = vidu_prompt(
      "```json\n[{\"time_range\": [0, 4], \"prompt\": \"# Multimodal "
      "Input Description\\nNone \"}, {\"time_range\": [4.0, 7.5], "
      "\"prompt\": \"# B\"}]\n```", true);
  REQUIRE_OK(t);
  CHECK(*t == "[\n{\"prompt\":\"# Multimodal Input Description\\nNone\","
              "\"time_range\":[0.0,4.0]},\n{\"prompt\":\"# B\","
              "\"time_range\":[4.0,7.5]}\n]");
  CHECK(prompt_words(*t) == *t);
  CHECK(prompt_words(sections) == sections);
  CHECK(!vidu_prompt(R"([{"time_range": [4, 2], "prompt": "x"}])", true)
             .ok());
  CHECK(!vidu_prompt("A fox in snow.", true).ok());
}

// The Multi-shot Planner's document (DESIGN §4aa): its tracks' rules,
// a segment snapped to its model, a prompt at the clip's times.
namespace {

std::optional<PlanModel>
h3_model(const std::string& id)
{
  PlanModel m;
  m.id = id.empty() ? "minimax-h3-ref2va" : id;
  m.grid_step = 17;
  m.grid_offset = 5;
  m.guide_frames = 22;
  m.default_frames = 124;
  m.fps = 24;
  m.references = m.id == "minimax-h3-ref2va";
  return m;
}

Json
edited(Json doc, Json op, std::string* made = nullptr)
{
  auto r = edit_plan(std::move(doc), op, h3_model);
  if (!r.ok()) {
    std::fprintf(stderr, "edit %s: %s\n", to_text(op).c_str(),
                 r.error().message.c_str());
    return Json();
  }
  if (made) {
    *made = r->made;
  }
  return r->doc;
}

}  // namespace

TEST(assist, a_plans_tracks_keep_their_rules)
{
  Json d = new_plan({24, 1}, 960, 544);
  std::string a1, a2, a3;
  d = edited(d, {{"op", "add_block"}, {"track", "actions"},
                 {"text", "walks in"}}, &a1);
  d = edited(d, {{"op", "add_block"}, {"after", a1}, {"shot", "append"},
                 {"text", "sits"}}, &a2);
  d = edited(d, {{"op", "add_block"}, {"after", a2}, {"shot", "new"},
                 {"text", "a close-up"}}, &a3);
  REQUIRE(d["actions"].size() == 3);
  CHECK(d["actions"][1]["start"] == 48);
  CHECK(d["actions"][2]["end"] == 144);
  // Shots read from them: walks in + sits, then the close-up.
  const Json shots = plan_shots(d);
  REQUIRE(shots.size() == 2);
  CHECK(shots[0]["end"] == 96);
  CHECK(shots[1]["actions"][0] == a3);
  // + time on the first: those after move on.
  d = edited(d, {{"op", "shift"}, {"block", a1}, {"frames", 12}});
  CHECK(d["actions"][0]["end"] == 60);
  CHECK(d["actions"][1]["start"] == 60);
  CHECK(d["actions"][2]["end"] == 156);
  // A shared edge dragged: the two share the time, nothing else moves.
  d = edited(d, {{"op", "set_block"}, {"block", a2}, {"end", 90}});
  CHECK(d["actions"][1]["end"] == 90);
  CHECK(d["actions"][2]["start"] == 90);
  CHECK(d["actions"][2]["end"] == 156);
  // A subject, cut by the scissors into two copies.
  std::string fox, cut;
  d = edited(d, {{"op", "add_track"}, {"group", "subjects"},
                 {"name", "Fox"}, {"text", "a red fox"}}, &fox);
  REQUIRE(d["subjects"].size() == 1);
  const std::string b =
      d["subjects"][0]["blocks"][0]["id"].get<std::string>();
  CHECK(d["subjects"][0]["blocks"][0]["end"] == 156);
  d = edited(d, {{"op", "split_block"}, {"block", b}, {"at", 60}}, &cut);
  REQUIRE(d["subjects"][0]["blocks"].size() == 2);
  CHECK(d["subjects"][0]["blocks"][1]["text"] == "a red fox");
  // Rippled: - time on an action moves the subject's later block too.
  d = edited(d, {{"op", "set"}, {"fields", {{"ripple", true}}}});
  d = edited(d, {{"op", "shift"}, {"block", a1}, {"frames", -12}});
  CHECK(d["actions"][1]["start"] == 48);
  CHECK(d["subjects"][0]["blocks"][1]["start"] == 48);
  // Deleted: the actions after it move back over its time.
  d = edited(d, {{"op", "remove_block"}, {"block", a2}});
  REQUIRE(d["actions"].size() == 2);
  CHECK(d["actions"][1]["start"] == 48);
  // Inserted before: the block and what follows move on.
  std::string a0;
  d = edited(d, {{"op", "insert_before"}, {"block", a1}, {"frames", 24},
                 {"text", "an empty meadow"}}, &a0);
  CHECK(d["actions"][0]["id"] == a0);
  CHECK(d["actions"][1]["start"] == 24);
}

TEST(assist, a_plans_segments_snap_and_continue)
{
  Json d = new_plan({24, 1}, 960, 544);
  std::string g1, g2;
  d = edited(d, {{"op", "add_segment"},
                 {"frames", 100}}, &g1);
  // Auto's (Ref2VA here): 17n + 5 frames, the nearest.
  CHECK(d["segments"][0]["end"] == 107);
  d = edited(d, {{"op", "add_segment"}, {"after", g1}}, &g2);
  CHECK(d["segments"][1]["start"] == 107);
  CHECK(d["segments"][1]["end"] == 107 + 124);
  // The SEAM between them dragged: the second's end kept, its length
  // taking the change, both on the grid (17n + 5) -- 107 + 34 = 141, the
  // second 90; without "seam", the second laid on at its length.
  {
    std::string g3;
    Json t = edited(d, {{"op", "add_segment"}, {"after", g2}}, &g3);
    const auto at = [&](const Json& x, int k, const char* f) {
      return x["segments"][k][f].get<std::int64_t>();
    };
    const std::int64_t far = at(t, 1, "end"), third = at(t, 2, "end");
    Json m = edited(t, {{"op", "set_segment"}, {"segment", g1},
                        {"end", 140}, {"seam", true}});
    CHECK(at(m, 0, "end") == 141);
    CHECK(at(m, 1, "start") == 141);
    CHECK(at(m, 1, "end") == far);
    CHECK((at(m, 1, "end") - at(m, 1, "start") - 5) % 17 == 0);
    CHECK(at(m, 2, "end") == third);
    // Back the other way.
    m = edited(m, {{"op", "set_segment"}, {"segment", g1},
                   {"end", 90}, {"seam", true}});
    CHECK(at(m, 0, "end") == 90);
    CHECK(at(m, 1, "start") == 90 && at(m, 1, "end") == far);
    // Past the next's end: the next at its least, the rest laid on.
    m = edited(t, {{"op", "set_segment"}, {"segment", g1},
                   {"end", 1000}, {"seam", true}});
    CHECK(at(m, 1, "start") == at(m, 0, "end"));
    CHECK(at(m, 1, "end") > at(m, 1, "start"));
    CHECK(at(m, 2, "start") == at(m, 1, "end"));
    // The last one's: no seam, its end alone.
    m = edited(t, {{"op", "set_segment"}, {"segment", g3},
                   {"end", third + 40}, {"seam", true}});
    CHECK(at(m, 1, "end") == far);
    CHECK(at(m, 2, "end") > third);
    // The next's end off the grid (a plan written from a clip lays its
    // segments at its shots): snapped too, its length on the grid.
    Json off = t;
    off["segments"][1]["end"] = far + 3;
    off["segments"][2]["start"] = far + 3;
    off["segments"][2]["end"] = third + 3;
    m = edited(off, {{"op", "set_segment"}, {"segment", g1},
                     {"end", 140}, {"seam", true}});
    CHECK(at(m, 1, "start") == 141);
    CHECK((at(m, 1, "end") - at(m, 1, "start") - 5) % 17 == 0);
    CHECK(at(m, 2, "start") == at(m, 1, "end"));
    // No seam asked: those after laid on at their lengths.
    m = edited(t, {{"op", "set_segment"}, {"segment", g1}, {"end", 140}});
    CHECK(at(m, 1, "start") == 141);
    CHECK(at(m, 1, "end") == far + 34);
  }
  // Through its end: 22 frames redone before it, its own a multiple of 17.
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"continue", {{"method", "through"}}}});
  const std::int64_t len =
      d["segments"][1]["end"].get<std::int64_t>() - 107;
  CHECK(len % 17 == 0);
  // Deleted: the one before reaches over it.
  Json one = edited(d, {{"op", "remove_segment"}, {"segment", g2}});
  REQUIRE(one["segments"].size() == 1);
  CHECK(one["segments"][0]["end"] == 107 + len);
  // States: nothing built, nothing made.
  Json st = plan_states(d, h3_model);
  CHECK(st[g2]["prompt"] == "none");
  CHECK(st[g2]["guide"] == 22);
  CHECK(st[g2]["clip_start"] == 107 - 22);
  // A take made, then the one before made again: the continuation stale.
  d = edited(d, {{"op", "add_take"}, {"segment", g1}, {"asset", "T1"}});
  d = edited(d, {{"op", "add_take"}, {"segment", g2}, {"asset", "T2"},
                 {"from", "T1"},
                 {"settings", segment_settings_digest(d, g2)},
                 {"prompt", text_digest("")}});
  st = plan_states(d, h3_model);
  CHECK(st[g2]["continuation"] == "current");
  CHECK(st[g2]["generation"] == "current");
  d = edited(d, {{"op", "add_take"}, {"segment", g1}, {"asset", "T1b"}});
  st = plan_states(d, h3_model);
  CHECK(st[g2]["continuation"] == "stale");
  // A setting changed: the generation stale.
  d = edited(d, {{"op", "set_segment"}, {"segment", g2}, {"seed", 7}});
  st = plan_states(d, h3_model);
  CHECK(st[g2]["generation"] == "stale");
  // Latents kept by default; the one the next continues through keeps
  // them whatever is asked, the last may let them go -- its take made
  // again without them.
  CHECK(d["segments"][1]["keep_latents"] == true);
  d = edited(d, {{"op", "set_segment"}, {"segment", g1},
                 {"keep_latents", false}});
  CHECK(d["segments"][0]["keep_latents"] == true);
  const std::string kept = segment_settings_digest(d, g2);
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"keep_latents", false}});
  CHECK(d["segments"][1]["keep_latents"] == false);
  CHECK(segment_settings_digest(d, g2) != kept);
  // A reference continuation needs none: the one before may let go.
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"continue", {{"method", "reference"}}}});
  d = edited(d, {{"op", "set_segment"}, {"segment", g1},
                 {"keep_latents", false}});
  CHECK(d["segments"][0]["keep_latents"] == false);
  // A name is the person's: kept, no take made out of date by it.
  const std::string before = segment_settings_digest(d, g2);
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"name", "Fox leaps"}});
  CHECK(d["segments"][1]["name"] == "Fox leaps");
  CHECK(segment_settings_digest(d, g2) == before);
  // Asked to continue from them again: kept again.
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"continue", {{"method", "latents"}}}});
  CHECK(d["segments"][0]["keep_latents"] == true);
  // A PREVIEW: 384 on the short side, the plan's shape on the grid;
  // Full by default, its own settings (Fast) beside the segment's.
  CHECK((preview_size(960, 544, 16) == std::pair{672, 384}));
  CHECK((preview_size(544, 960, 16) == std::pair{384, 672}));
  CHECK((preview_size(1920, 1080, 32) == std::pair{672, 384}));
  CHECK((preview_size(512, 512, 16) == std::pair{384, 384}));
  CHECK(d["segments"][1]["mode"] == "full");
  CHECK(d["segments"][1]["preview"]["preference"] == "speed");
  const std::string full = segment_settings_digest(d, g2);
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"config", "preview"}, {"seed", 3}, {"mode", "preview"}});
  CHECK(d["segments"][1]["mode"] == "preview");
  CHECK(d["segments"][1]["preview"]["seed"] == 3);
  CHECK(d["segments"][1]["seed"] == 7);  // its own left alone
  CHECK(segment_settings_digest(d, g2) == full);
  CHECK(segment_settings_digest(d, g2, true) != full);
  // A preview take chosen: never the segment made.
  d = edited(d, {{"op", "add_take"}, {"segment", g2}, {"asset", "P2"},
                 {"preview", true},
                 {"settings", segment_settings_digest(d, g2, true)}});
  st = plan_states(d, h3_model);
  CHECK(st[g2]["generation"] == "preview");
  CHECK(d["segments"][1]["takes"].back()["preview"] == true);
  // A segment added after it takes its mode and preview settings.
  std::string g3;
  d = edited(d, {{"op", "add_segment"}, {"after", g2}}, &g3);
  CHECK(d["segments"][2]["mode"] == "preview");
  CHECK(d["segments"][2]["preview"]["preference"] == "speed");
  CHECK(d["segments"][2]["preview"]["seed"] == -1);
}

// PICTURES PINNED on the plan: one a frame, each its segment's at frames
// from its start, read as a reference (in the row, said in the prompt)
// unless only pinned; a pin moved leaves that segment's take and prompt
// out of date, and no other's.
TEST(assist, a_plans_pinned_pictures_are_their_segments)
{
  Json d = new_plan({24, 1}, 960, 544);
  std::string g1, g2, n1, n2, n3;
  d = edited(d, {{"op", "add_block"}, {"track", "actions"},
                 {"text", "a fox trots"}, {"frames", 200}});
  d = edited(d, {{"op", "add_segment"}, {"frames", 124},
                 {"model", "minimax-h3-ref2va"}}, &g1);
  d = edited(d, {{"op", "add_segment"}, {"after", g1}}, &g2);
  const std::string p1 = segment_digest(d, g1, h3_model);
  const std::string s1 = segment_settings_digest(d, g1);
  const std::string s2 = segment_settings_digest(d, g2);
  d = edited(d, {{"op", "add_pin"}, {"asset", "P1"}, {"start", 148},
                 {"steps", 4}}, &n1);
  // Not the first segment's: it stays as it was.
  CHECK(segment_digest(d, g1, h3_model) == p1);
  CHECK(segment_settings_digest(d, g1) == s1);
  CHECK(segment_settings_digest(d, g2) != s2);
  // In the row, read; its frame from the segment's start.
  CHECK(d["refs"].size() == 1);
  Json pins = segment_pins(d, g2);
  REQUIRE(pins.size() == 1);
  CHECK(pins[0]["frame"] == 148 - 124 && pins[0]["steps"] == 4);
  CHECK(segment_pins(d, g1).empty());
  CHECK(segment_references(d, g2, h3_model) ==
        std::vector<std::string>{"P1"});
  SegmentNames n;
  n.references = true;
  n.refs = {{"P1", "<Picture 1>"}};
  auto p = build_segment_prompt(d, g2, n, h3_model);
  REQUIRE_OK(p);
  CHECK(p->text.find("At 00:01.000, the frame matches <Picture 1>.") !=
        std::string::npos);
  // Another at its frame goes on to the next; only pinned, it is neither
  // in the row nor read.
  d = edited(d, {{"op", "add_pin"}, {"asset", "P2"}, {"start", 148},
                 {"reference", false}}, &n2);
  CHECK(d["pins"].size() == 2 && d["pins"][1]["start"] == 149);
  CHECK(d["refs"].size() == 1);
  CHECK(segment_references(d, g2, h3_model).size() == 1);
  // Moved into the first segment; taken off.
  d = edited(d, {{"op", "set_pin"}, {"pin", n1}, {"start", 10}});
  CHECK(segment_pins(d, g1).size() == 1);
  CHECK(segment_digest(d, g1, h3_model) != p1);
  d = edited(d, {{"op", "remove_pin"}, {"pin", n1}});
  CHECK(segment_pins(d, g1).empty());
  CHECK(!edit_plan(d, {{"op", "set_pin"}, {"pin", n1}, {"start", 3}})
             .ok());
  CHECK(!edit_plan(d, {{"op", "add_pin"}, {"start", 3}}).ok());
}

// An enhancer told of a SEGMENT is told of that one alone: its place in
// the plan, the part of an action that runs past it -- and the redone
// head's action, the segment before's, not at all (told it, it was told
// again).
TEST(assist, a_segments_enhancer_is_told_its_segment_alone)
{
  Json d = new_plan({24, 1}, 960, 544);
  std::string fox, g1, g2, g3;
  d = edited(d, {{"op", "add_track"}, {"group", "subjects"},
                 {"name", "Fox"}, {"text", "a red fox"}}, &fox);
  const std::string f = "<valtz_subject_" + fox + ">";
  // The model's grid moves the segments' ends a few frames off the
  // actions': 73 and 141 against 70 and 140.
  for (const char* what : {" trots in", " leaps a log", " falls asleep"}) {
    d = edited(d, {{"op", "add_block"}, {"track", "actions"},
                   {"text", f + what}, {"frames", 70}});
  }
  d = edited(d, {{"op", "add_segment"}, {"frames", 73},
                 {"model", "minimax-h3-ref2va"}}, &g1);
  CHECK(segment_scope(d, g1, h3_model).empty());  // the whole plan
  d = edited(d, {{"op", "add_segment"}, {"after", g1}, {"frames", 68}},
             &g2);
  d = edited(d, {{"op", "add_segment"}, {"after", g2}, {"frames", 68}},
             &g3);
  for (const auto& g : {g2, g3}) {
    d = edited(d, {{"op", "set_segment"}, {"segment", g},
                   {"continue", {{"method", "through"}}}});
  }
  const std::string s = segment_scope(d, g2, h3_model);
  CHECK(s.find("SEGMENT 2 of 3") != std::string::npos);
  CHECK(s.find("Write this segment ONLY") != std::string::npos);
  CHECK(s.find("first 0.92 seconds repeat the END") != std::string::npos);
  CHECK(s.find("trots") == std::string::npos);
  CHECK(s.find("asleep") == std::string::npos);
  CHECK(segment_scope(d, g1, h3_model).find("repeat the END") ==
        std::string::npos);
  SegmentNames n;
  n.guided = true;
  auto plain = build_segment_prompt(d, g2, n, h3_model);
  REQUIRE_OK(plain);
  CHECK(plain->text.find("trots in") != std::string::npos);
  n.head_done = true;
  auto told = build_segment_prompt(d, g2, n, h3_model);
  REQUIRE_OK(told);
  CHECK(told->text.find("trots") == std::string::npos);
  CHECK(told->text.find("asleep") == std::string::npos);
  CHECK(told->text.find("Fox (a red fox), as the moment before left it") !=
        std::string::npos);
  CHECK(told->text.find("leaps a log") != std::string::npos);
  // The next action's first three frames are none of the first segment's.
  SegmentNames first;
  first.head_done = true;
  auto one = build_segment_prompt(d, g1, first, h3_model);
  REQUIRE_OK(one);
  CHECK(one->text.find("trots in") != std::string::npos);
  CHECK(one->text.find("leaps") == std::string::npos);
  // The plan's own prompt is as it was: the digest is of what it is.
  CHECK(told->digest == plain->digest);
  // An action across two segments: this one's part of it.
  Json w = new_plan({24, 1}, 960, 544);
  std::string a, b;
  w = edited(w, {{"op", "add_block"}, {"track", "actions"},
                 {"text", "a balloon rises"}, {"frames", 141}});
  w = edited(w, {{"op", "add_segment"}, {"frames", 73},
                 {"model", "minimax-h3-ref2va"}}, &a);
  w = edited(w, {{"op", "add_segment"}, {"after", a}, {"frames", 73}}, &b);
  CHECK(segment_scope(w, a, h3_model).find("the beginning of it") !=
        std::string::npos);
  CHECK(segment_scope(w, b, h3_model).find("the end of it") !=
        std::string::npos);
}

// What the full editor asks a prompt to be written in, or as, in each of
// the ways an enhancer is asked.
TEST(assist, an_enhanced_prompts_language_and_form_are_asked)
{
  EnhanceRequest r;
  r.prompt = "a tea shop poster";
  r.target = "image";
  CHECK(build_enhance_prompt(r).find("in Simplified Chinese") ==
        std::string::npos);
  r.language = "zh";
  CHECK(build_enhance_prompt(r).find("in Simplified Chinese") !=
        std::string::npos);
  r.prompt = "\xE8\x8C\xB6\xE9\xA6\x86\xE6\xB5\xB7\xE6\x8A\xA5";
  r.language = "en";
  CHECK(build_enhance_prompt(r).find("in English") != std::string::npos);
  // A model's own skill.
  EnhanceRequest k;
  k.prompt = "a tea shop poster";
  k.target = "image";
  k.system = "Write as the makers do.";
  const std::string as_was = build_enhance_prompt(k);
  CHECK(as_was.find("Simplified Chinese") == std::string::npos);
  k.language = "zh";
  CHECK(build_enhance_prompt(k).find(language_note("zh")) !=
        std::string::npos);
  k.language.clear();
  k.format = "json";
  const std::string json = build_enhance_prompt(k);
  k.format = "plain";
  const std::string plain = build_enhance_prompt(k);
  CHECK(json != plain);
  CHECK(json != as_was);
  CHECK(plain != as_was);
  // A clip's guide: the note after the request, each place of the reply
  // too -- a small helper forgot it under an English guide.
  EnhanceRequest c;
  c.prompt = "a fox in snow";
  c.target = "video";
  c.system = "The guide.";
  c.video_mode = "Ref2VA";
  c.language = "zh";
  const std::string clip = build_enhance_prompt(c);
  const auto note = clip.rfind(language_note("zh"));
  REQUIRE(note != std::string::npos);
  CHECK(note > clip.rfind("a fox in snow"));
  CHECK(clip.find("write every section in English") == std::string::npos);
  CHECK(clip.find("<Subject 1> is the ...") == std::string::npos);
  CHECK(language_note("fr").empty());
}

TEST(assist, a_segments_prompt_is_at_the_clips_times)
{
  Json d = new_plan({24, 1}, 960, 544);
  d = edited(d, {{"op", "set"},
                 {"fields",
                  {{"refs", Json::array({{{"asset", "P1"},
                                          {"kind", "image"}},
                                         {{"asset", "P2"},
                                          {"kind", "image"}}})}}}});
  d = edited(d, {{"op", "add_block"}, {"track", "ambience"},
                 {"text", "wind over grass"}, {"start", 0},
                 {"frames", 400}});
  std::string fox, meadow, a1, a2, a3, g1, g2;
  d = edited(d, {{"op", "add_track"}, {"group", "subjects"},
                 {"name", "Fox"},
                 {"text", "a red fox with a white tail, as in "
                          "<valtz_ref_img_1>"}}, &fox);
  d = edited(d, {{"op", "add_track"}, {"group", "subjects"},
                 {"name", "Meadow"}, {"kind", "environment"},
                 {"text", "a sunlit meadow"}}, &meadow);
  d = edited(d, {{"op", "add_block"}, {"track", "actions"},
                 {"text", "<valtz_subject_" + fox + "> trots in"},
                 {"frames", 72}}, &a1);
  d = edited(d, {{"op", "add_block"}, {"after", a1}, {"shot", "append"},
                 {"text", "<valtz_subject_" + fox + "> sits"},
                 {"frames", 72}}, &a2);
  d = edited(d, {{"op", "add_block"}, {"after", a2}, {"shot", "new"},
                 {"text", "a close-up of <valtz_subject_" + fox + ">"},
                 {"frames", 96}}, &a3);
  d = edited(d, {{"op", "add_block"}, {"track", "camera"},
                 {"start", 24}, {"frames", 48},
                 {"text", "a slow push in"}});
  d = edited(d, {{"op", "add_segment"}, {"frames", 124},
                 {"model", "minimax-h3-ref2va"}}, &g1);
  d = edited(d, {{"op", "add_segment"}, {"after", g1}}, &g2);
  d = edited(d, {{"op", "set_segment"}, {"segment", g2},
                 {"continue", {{"method", "through"}}}});
  // The fox and the meadow subjects, P2 the fox's picture.
  const auto refs = segment_references(d, g1, h3_model);
  REQUIRE(refs.size() == 1);
  CHECK(refs[0] == "P2");
  SegmentNames n;
  n.references = true;
  n.refs = {{"P2", "<Picture 1>"}};
  auto p = build_segment_prompt(d, g1, n, h3_model);
  REQUIRE_OK(p);
  CHECK(p->text.find("<Subject 1> is a red fox with a white tail, as in "
                     "<Picture 1>.") != std::string::npos);
  CHECK(p->text.find("<Subject 2> is the environment: a sunlit meadow.") !=
        std::string::npos);
  CHECK(p->text.find("[Shot 1] <Subject 1> trots in.") != std::string::npos);
  CHECK(p->text.find("At 00:01.000, Camera: a slow push in.") !=
        std::string::npos);
  CHECK(p->text.find("At 00:03.000, <Subject 1> sits.") !=
        std::string::npos);
  CHECK(p->text.find("wind over grass") != std::string::npos);
  // The second segment's clip starts 22 frames before it: the close-up at
  // 144 is (144 - (124 - 22)) / 24 = 1.75 s into its clip.
  SegmentNames guided;
  guided.guided = true;
  auto q = build_segment_prompt(d, g2, guided, h3_model);
  REQUIRE_OK(q);
  CHECK(q->clip_start == 124 - 22);
  // Words alone: each shot opens in its environment, which no action
  // names.
  CHECK(q->text.find("[Shot 2] A sunlit meadow. At 00:01.750, a close-up "
                     "of Fox") != std::string::npos);
  CHECK(q->text.find("[Shot 1] A sunlit meadow. ") != std::string::npos);
  // Words alone: the fox's own words the first time it is named.
  CHECK(q->text.find("Fox (a red fox with a white tail, as in)") !=
            std::string::npos ||
        q->text.find("Fox (a red fox with a white tail, as in.)") ==
            std::string::npos);
  // Built, then a block's words changed: the prompt stale.
  d = edited(d, {{"op", "set_prompt"}, {"segment", g1}, {"text", p->text},
                 {"built", p->digest}});
  CHECK(plan_states(d, h3_model)[g1]["prompt"] == "built");
  d = edited(d, {{"op", "set_block"}, {"block", a1},
                 {"text", "<valtz_subject_" + fox + "> bounds in"}});
  CHECK(plan_states(d, h3_model)[g1]["prompt"] == "stale");
  CHECK(guide_time(75.5) == "01:15.500");

  // LIGHTING: a track beside the camera's, told after it at its time; a
  // plan without lighting blocks keeps its prompts' digests.
  {
    Json lit = d;
    CHECK(lit["lighting"].is_array());
    Json old = lit;
    old.erase("lighting");
    CHECK(segment_digest(old, g1, h3_model) ==
          segment_digest(lit, g1, h3_model));
    auto now = build_segment_prompt(lit, g1, n, h3_model);
    REQUIRE_OK(now);
    lit = edited(lit, {{"op", "set_prompt"}, {"segment", g1},
                       {"text", now->text}, {"built", now->digest}});
    CHECK(plan_states(lit, h3_model)[g1]["prompt"] == "built");
    std::string l1;
    lit = edited(lit, {{"op", "add_block"}, {"track", "lighting"},
                       {"start", 24}, {"frames", 48},
                       {"text", "golden hour, side light, soft"}}, &l1);
    CHECK(l1.starts_with("l"));
    CHECK(plan_states(lit, h3_model)[g1]["prompt"] == "stale");
    auto lp = build_segment_prompt(lit, g1, n, h3_model);
    REQUIRE_OK(lp);
    const auto cam = lp->text.find("At 00:01.000, Camera: a slow push in.");
    const auto li =
        lp->text.find("Lighting: golden hour, side light, soft.");
    CHECK(cam != std::string::npos && li != std::string::npos && cam < li);
    // + time on it moves only the lighting after it.
    lit = edited(lit, {{"op", "shift"}, {"block", l1}, {"frames", 24}});
    CHECK(lit["lighting"][0]["end"] == 24 + 48 + 24);
  }

  // SOUND: four tracks. A plan from before them keeps its words, each a
  // block over the whole, and the prompt built from them stays current.
  {
    Json old = d;
    old["soundscape"] = "wind over grass";
    old["music"] = "a fiddle";
    old.erase("ambience");
    const auto built = [&](const Json& doc) {
      auto r = build_segment_prompt(doc, g1, n, h3_model);
      return r.ok() ? r->text : std::string();
    };
    Json now = normalize_plan(old);
    CHECK(!now.contains("soundscape"));
    REQUIRE(now["ambience"].size() == 1);
    CHECK(now["ambience"][0]["start"] == 0);
    CHECK(now["ambience"][0]["end"] == plan_length(now));
    CHECK(now["music"][0]["text"] == "a fiddle");
    CHECK(built(now).find("overall_soundscape:\nwind over grass\n") !=
          std::string::npos);
    CHECK(built(now).find("a fiddle") != std::string::npos);
    // The old fields are refused, told where they went.
    auto no = edit_plan(now, {{"op", "set"},
                              {"fields", {{"music", "drums"}}}});
    CHECK(!no.ok());
    CHECK(no.error().message.find("add_block") != std::string::npos);

    // Lines, however written; each speaker numbered as they first speak.
    const std::string f = "<valtz_subject_" + fox + ">";
    Json s = now;
    auto line = [&](int at, const std::string& t, int frames = 12) {
      std::string id;
      s = edited(s, {{"op", "add_block"}, {"track", "dialogue"},
                     {"start", at}, {"frames", frames}, {"text", t}}, &id);
      return id;
    };
    const std::string d1 = line(24, f + ": \"Wait!\"");
    CHECK(d1.starts_with("d"));
    line(40, "Old man, out of breath: Too late.");
    line(60, f + " whispers\xef\xbc\x9a\xe4\xbd\xa0\xe5\xa5\xbd");
    line(80, "<d>[French] Adieu.</d>");
    line(96, "Fox: Over the cut.", 20);
    line(118, "Fox: After it.", 24);
    std::string p1 = built(s);
    CHECK(p1.find("At 00:01.000, <Subject 1> (S1) says: <d>[English] "
                  "Wait!</d>") != std::string::npos);
    CHECK(p1.find("Old man (S2), out of breath, says: <d>[English] Too "
                  "late.</d>") != std::string::npos);
    CHECK(p1.find("<Subject 1> (S1) whispers: <d>[Chinese] "
                  "\xe4\xbd\xa0\xe5\xa5\xbd</d>") != std::string::npos);
    CHECK(p1.find("At 00:03.333, <d>[French] Adieu.</d>") !=
          std::string::npos);
    CHECK(p1.find("</d>.") == std::string::npos);
    CHECK(p1.find("Over the cut") != std::string::npos);
    // A line over the cut (124) is one segment's: begun 6 frames before
    // it, the next one's, from its start.
    CHECK(p1.find("After it") == std::string::npos);
    s = edited(s, {{"op", "set_segment"}, {"segment", g2},
                   {"continue", {{"method", ""}}}});
    auto p2 = build_segment_prompt(s, g2, n, h3_model);
    REQUIRE_OK(p2);
    CHECK(p2->text.find("Over the cut") == std::string::npos);
    CHECK(p2->text.find("says: <d>[English] After it.</d>") !=
          std::string::npos);
    {
      // Longer before it than half: the first's alone.
      Json t = s;
      for (const auto& b : s["dialogue"]) {
        if (b["text"] == "Fox: After it.") {
          t = edited(t, {{"op", "move_block"}, {"block", b["id"]},
                         {"start", 116}});
          t = edited(t, {{"op", "set_block"}, {"block", b["id"]},
                         {"end", 128}});
        }
      }
      CHECK(built(t).find("After it") != std::string::npos);
      auto q2 = build_segment_prompt(t, g2, n, h3_model);
      REQUIRE_OK(q2);
      CHECK(q2->text.find("After it") == std::string::npos);
    }

    // Foley at its moment and in the soundscape; ambience and music over
    // a part of the clip say when.
    const std::string before = segment_digest(s, g1, h3_model);
    s = edited(s, {{"op", "add_block"}, {"track", "foley"},
                   {"start", 48}, {"frames", 24}, {"text", "a twig snaps"}});
    CHECK(segment_digest(s, g1, h3_model) != before);
    s = edited(s, {{"op", "set_block"},
                   {"block", s["music"][0]["id"]}, {"start", 72}});
    p1 = built(s);
    CHECK(p1.find("At 00:02.000, Sound: a twig snaps.") !=
          std::string::npos);
    CHECK(p1.find("wind over grass. From 00:02.000 to 00:03.000, a twig "
                  "snaps.") != std::string::npos);
    CHECK(p1.find("From 00:03.000, a fiddle.") != std::string::npos);
    // The last line taken out, those before stay.
    s = edited(s, {{"op", "remove_block"}, {"block", d1}});
    CHECK(s["dialogue"].size() == 5);
  }

  // Raw and enhanced words both kept; the one used is what generates.
  auto prompt_of = [&](const Json& doc) {
    for (const auto& s : doc["segments"]) {
      if (s["id"] == g1) {
        return s["prompt"];
      }
    }
    return Json();
  };
  d = edited(d, {{"op", "set_prompt"}, {"segment", g1},
                 {"enhanced_text", "A fox, told richly."},
                 {"enhanced_from", text_digest(p->text)},
                 {"use", "enhanced"}});
  Json pr = prompt_of(d);
  CHECK(pr["raw"] == p->text);
  CHECK(pr["text"] == "A fox, told richly.");
  CHECK(pr["enhanced"] == true);
  CHECK(plan_states(d, h3_model)[g1]["enhanced_prompt"] == "current");
  d = edited(d, {{"op", "set_prompt"}, {"segment", g1}, {"use", "raw"}});
  CHECK(prompt_of(d)["text"] == p->text);
  // The raw words edited by hand: the enhanced ones made from others.
  d = edited(d, {{"op", "set_prompt"}, {"segment", g1},
                 {"raw", p->text + " Snow falls."}});
  CHECK(plan_states(d, h3_model)[g1]["enhanced_prompt"] == "stale");
  CHECK(prompt_of(d)["enhanced_text"] == "A fox, told richly.");
  // Asked to use words that are not there: the raw ones used.
  Json empty = edited(d, {{"op", "set_prompt"}, {"segment", g1},
                          {"enhanced_text", ""}, {"use", "enhanced"}});
  CHECK(prompt_of(empty)["use"] == "raw");
}

namespace {

std::vector<std::string>
split(const std::string& s, char by)
{
  std::vector<std::string> out(1);
  for (char ch : s) {
    if (ch == by) {
      out.emplace_back();
    } else {
      out.back() += ch;
    }
  }
  return out;
}

}  // namespace

TEST(assist, a_segments_attention_map_is_chunks_sharing_guides)
{
  // H3's latent clock, as vpipe counts it.
  CHECK(h3_latent_frames(362) == 107);
  CHECK(h3_latent_frames(124) == 37);
  CHECK(h3_latent_frames(22) == 7);
  CHECK(h3_latent_frames(1) == 1);
  CHECK(h3_latent_of(0) == 0);
  CHECK(h3_latent_of(1) == 1);
  CHECK(h3_latent_of(4) == 1);
  CHECK(h3_latent_of(5) == 2);
  CHECK(h3_latent_of(16) == 4);
  CHECK(h3_latent_of(17) == 5);
  CHECK(h3_latent_of(18) == 6);
  // Three chunks, guides both ways, the opening read by all: vpipe's own
  // example's map (docs/MINIMAX-H3.md, "Chunks in one pass").
  const Json a = attention_preset(362, 3, 24, 16);
  REQUIRE(a["groups"].size() == 6);
  const std::vector<std::string> kinds = {"reference", "chunk", "guide",
                                          "chunk", "guide", "chunk"};
  for (std::size_t i = 0; i < kinds.size(); ++i) {
    CHECK(a["groups"][i]["kind"] == kinds[i]);
  }
  CHECK(a["map"] == Json::parse("[[1,1,1,0,0,0],[1,1,1,0,0,0],"
                                "[1,1,1,1,1,0],[1,0,1,1,1,0],"
                                "[1,0,1,1,1,1],[1,0,0,0,1,1]]"));
  CHECK(a["groups"][2]["start"] == 120 - 24);
  // In latent frames: every one in some group.
  auto k = attention_keys(a, 0, 362);
  REQUIRE(k.ok());
  int sum = 0;
  std::vector<int> lens;
  for (const auto& p : split(k->chunk_frames, ',')) {
    lens.push_back(std::stoi(p));
    sum += lens.back();
  }
  CHECK(sum == 107);
  REQUIRE(lens.size() == 6);
  CHECK(lens[0] == 4);
  // 24 frames shared: 8 latent frames on H3's clock (1 + 4 + 4 + 4 + 4).
  CHECK(lens[2] == 8);
  CHECK(k->map == "[[1,1,1,0,0,0],[1,1,1,0,0,0],[1,1,1,1,1,0],"
                  "[1,0,1,1,1,0],[1,0,1,1,1,1],[1,0,0,0,1,1]]");
  CHECK(!k->pins_follow);
  // Continued through a clip's end: the redone tail joins the first.
  auto through = attention_keys(attention_preset(340, 2, 24, 0), 22, 362);
  REQUIRE(through.ok());
  const auto parts = split(through->chunk_frames, ',');
  REQUIRE(parts.size() == 3);
  CHECK(std::stoi(parts[0]) > 107 / 2 - 6);
  // Held to its rules: sorted, the diagonal set, those past the clip
  // gone with their rows and columns, pins "chunk" or "all".
  Json loose = {{"groups", Json::parse(R"([{"start":60},{"start":5},
                                          {"start":500}])")},
                {"map", Json::parse("[[0,0,1],[0,0,0],[1,1,1]]")},
                {"pins", "chunk"}};
  const Json n = normalize_attention(loose, 124);
  REQUIRE(n.is_object());
  CHECK(n["groups"].size() == 2);
  CHECK(n["groups"][0]["start"] == 0);
  CHECK(n["groups"][1]["start"] == 60);
  CHECK(n["map"] == Json::parse("[[1,0],[0,1]]"));
  CHECK(n["pins"] == "chunk");
  // One group left: no map.
  CHECK(normalize_attention({{"groups", Json::parse(R"([{"start":0}])")},
                             {"map", Json::parse("[[1]]")}},
                            124)
            .is_null());
  // A group shorter than a latent frame: said, not sent.
  const Json tight = {{"groups", Json::parse(R"([{"start":0},{"start":2},
                                                {"start":3}])")},
                      {"map", Json::parse("[[1,1,0],[1,1,1],[0,1,1]]")}};
  CHECK(!attention_keys(tight, 0, 124).ok());
}

TEST(assist, a_pseudo_multisegment_is_set_on_a_segment)
{
  Json d = new_plan({24, 1}, 960, 544);
  std::string a1, a2, a3, seg;
  d = edited(d, {{"op", "add_block"}, {"track", "actions"},
                 {"text", "walks in"}, {"end", 120}}, &a1);
  d = edited(d, {{"op", "add_block"}, {"after", a1}, {"shot", "new"},
                 {"text", "a close-up"}}, &a2);
  d = edited(d, {{"op", "add_block"}, {"after", a2}, {"shot", "new"},
                 {"text", "rides off"}}, &a3);
  d = edited(d, {{"op", "add_segment"}, {"frames", 362}}, &seg);
  const std::string before = segment_settings_digest(d, seg);
  // Cut where its shots begin: three chunks.
  d = edited(d, {{"op", "attention_preset"}, {"segment", seg},
                 {"by", "shots"}, {"guide", 24}, {"pins", "chunk"}});
  const Json at = d["segments"][0]["attention"];
  REQUIRE(at.is_object());
  CHECK(at["preset"]["chunks"] == 3);
  CHECK(at["pins"] == "chunk");
  CHECK(at["groups"][2]["start"] == 120);
  // A take made before it is made again.
  CHECK(segment_settings_digest(d, seg) != before);
  // Edited by hand: a cell turned off, kept.
  Json edit = at;
  edit["map"][2][0] = 0;
  edit.erase("preset");
  d = edited(d, {{"op", "set_segment"}, {"segment", seg},
                 {"attention", edit}});
  CHECK(d["segments"][0]["attention"]["map"][2][0] == 0);
  // Null, or a preset of one chunk: dense again.
  d = edited(d, {{"op", "set_segment"}, {"segment", seg},
                 {"attention", nullptr}});
  CHECK(!d["segments"][0].contains("attention"));
  d = edited(d, {{"op", "attention_preset"}, {"segment", seg},
                 {"chunks", 3}});
  CHECK(d["segments"][0]["attention"]["groups"].size() == 5);
  d = edited(d, {{"op", "attention_preset"}, {"segment", seg},
                 {"chunks", 1}});
  CHECK(!d["segments"][0].contains("attention"));
  CHECK(segment_settings_digest(d, seg) == before);
}
