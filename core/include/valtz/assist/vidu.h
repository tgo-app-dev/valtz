#ifndef VALTZ_ASSIST_VIDU_H
#define VALTZ_ASSIST_VIDU_H

// VIDU S3's prompts, as its makers' own agent skills write them
// (shengshu-ai/Vidu-S3's .agents/skills, downloaded -- the Vidu S3
// Community Model License keeps them out of Valtz itself): Avatar's seven
// sections a segment, a clip past five seconds a JSON timeline of
// segments; Editing's six, one static prompt. The skills are written for
// an agent that may ask the person and read files; here the helper is
// handed the skill whole and what Valtz knows that it leaves to its writer
// -- the clip's length, which picture is which label -- and told there is
// no one to ask. Its reply is the model's prompt itself, read leniently
// (DESIGN §4y).

#include "valtz/base/result.h"

#include <string>
#include <string_view>

namespace valtz::assist {

// What the skill leaves to its writer, for one clip.
struct ViduBrief {
  bool        avatar = true;
  // The clip's length, seconds (Avatar: in half seconds, its sound's at
  // most; Editing: the source's cut).
  double      seconds = 0;
  // Shown to the helper, in this order: Avatar's portrait (the first
  // frame), Editing's source's first frame -- then the reference pictures,
  // <Image1>, <Image2>, ... (Avatar's active throughout, from 0 s).
  bool        first_shown = false;
  int         references = 0;
  std::string request;  // the person's words
};

// The message the helper is sent: the skill whole, then this request.
std::string vidu_request(std::string_view skill, const ViduBrief& b);

// Avatar: one segment (its seven sections) up to five seconds -- and
// between five and six, where two segments would not fit -- else a
// timeline (the skill's 3-5 second segments).
bool vidu_one_segment(double seconds);

// The reply as the model's prompt: a timeline's JSON array (Avatar past
// one segment) checked -- each entry a time range and its prompt, in
// order -- and written out one entry a line; else its sections, from the
// first heading on (any preamble dropped), a code fence around either
// taken off. Refused where it holds neither.
Result<std::string> vidu_prompt(std::string_view reply, bool avatar);

}  // namespace valtz::assist

#endif
