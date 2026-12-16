#include "valtz/assist/assistant.h"
#include "valtz/assist/drama3.h"

#include <string>

// Compiled in (core/CMakeLists.txt, valtz_embed): MiniMax H3's
// prompt-writing skill from 3rd-party/minimax-h3, unmodified, under the
// MiniMax H3 Community License (its LICENSE and NOTICE), and Valtz's own
// skills, from core/resources/skills -- Qwen-Image's among them, which a
// download of QwenLM's own rewriters replaces (Controller::skill_text),
// and FLUX.3 Image Klein's, in Valtz's words after BFL's prompting guide
// and the system prompts of its prompt upsampler (Apache-2.0), which
// wrote the captions the model was trained on -- MiniMax-H3-Image's, in
// Valtz's words after the task prompts of MiniMax's prompt expander for
// it (MiniMax-H3-Image-PE) -- ACE Music's, in Valtz's words after
// acemusic.ai's help on a song's style and lyrics -- and Fish Audio's
// guide to directing Drama 3 (3rd-party/fish-audio-drama3, CC BY 4.0).
namespace valtz::resources {
extern const char kQwenImageT2iSkill[];
extern const char kQwenImageEditSkill[];
extern const char kFlux3KleinT2iSkill[];
extern const char kFlux3KleinEditSkill[];
extern const char kIdeogram46T2iSkill[];
extern const char kIdeogram46EditSkill[];
extern const char kMinimaxH3ImageT2iSkill[];
extern const char kMinimaxH3ImageEditSkill[];
extern const char kYue2SongSkill[];
extern const char kMinimaxMusic3Skill[];
extern const char kAceMusicSkill[];
extern const char kMossSoundEffectSkill[];
extern const char kMossTtsSkill[];
extern const char kDrama3Skill[];
extern const char kDrama3Guide[];
extern const char kValtzAgentSkill[];
extern const char kValtzChatSkill[];
extern const char kValtzPlanSkill[];
extern const char kValtzProceduralSkill[];
extern const char kMinimaxH3Skill[];
extern const char kMinimaxH3BaseGuide[];
extern const char kMinimaxH3RefGuide[];
extern const char kMossImageSkill[];
extern const char kMossImageLayoutGuide[];
}

namespace valtz::assist {

namespace {

// The skill as an agent reads it: SKILL.md, then each reference file it
// points to under the path it names them by.
std::string
h3_skill(bool full_reference)
{
  std::string s = resources::kMinimaxH3Skill;
  s += "\n\n# File: references/base-en.txt\n\n";
  s += resources::kMinimaxH3BaseGuide;
  if (full_reference) {
    s += "\n\n# File: references/ref-en.txt\n\n";
    s += resources::kMinimaxH3RefGuide;
  }
  return s;
}

}

std::string_view
rewrite_prompt(std::string_view name)
{
  if (name == "qwen-image-2.1-t2i") {
    return resources::kQwenImageT2iSkill;
  }
  if (name == "qwen-image-2.1-edit") {
    return resources::kQwenImageEditSkill;
  }
  if (name == "flux3-klein-t2i") {
    return resources::kFlux3KleinT2iSkill;
  }
  if (name == "flux3-klein-edit") {
    return resources::kFlux3KleinEditSkill;
  }
  if (name == "ideogram46-t2i") {
    return resources::kIdeogram46T2iSkill;
  }
  if (name == "ideogram46-edit") {
    return resources::kIdeogram46EditSkill;
  }
  if (name == "minimax-h3-image-t2i") {
    return resources::kMinimaxH3ImageT2iSkill;
  }
  if (name == "minimax-h3-image-edit") {
    return resources::kMinimaxH3ImageEditSkill;
  }
  if (name == "yue2-song") {
    return resources::kYue2SongSkill;
  }
  if (name == "minimax-music3") {
    return resources::kMinimaxMusic3Skill;
  }
  if (name == "ace-music") {
    return resources::kAceMusicSkill;
  }
  if (name == "moss-soundeffect") {
    return resources::kMossSoundEffectSkill;
  }
  if (name == "moss-tts") {
    return resources::kMossTtsSkill;
  }
  if (name == "drama3") {
    // Valtz's instructions, then the guide they point to.
    static const std::string s =
        std::string(resources::kDrama3Skill) +
        "\n\n# Fish Audio's guide: Drama 3\n\n" +
        drama3_guide(resources::kDrama3Guide);
    return s;
  }
  if (name == "valtz-agent") {
    return resources::kValtzAgentSkill;
  }
  if (name == "valtz-chat") {
    return resources::kValtzChatSkill;
  }
  if (name == "valtz-plan") {
    return resources::kValtzPlanSkill;
  }
  if (name == "valtz-procedural") {
    return resources::kValtzProceduralSkill;
  }
  if (name == "minimax-h3-base") {
    static const std::string s = h3_skill(false);
    return s;
  }
  if (name == "minimax-h3-ref") {
    static const std::string s = h3_skill(true);
    return s;
  }
  if (name == "moss-image") {
    // SKILL.md, then the layout reference it says to read first.
    static const std::string s =
        std::string(resources::kMossImageSkill) +
        "\n\n# File: references/layout.md\n\n" +
        resources::kMossImageLayoutGuide;
    return s;
  }
  return {};
}

}
