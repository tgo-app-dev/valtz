// A MiniMax H3 clip's VIDEO TOKEN ATTENTION MAP (DESIGN §4aa, vpipe
// a5832cad, minimax-h3-video-attention/1): which of its generated frames
// attend which -- a clip of 15 s made in ONE pass that behaves like
// several shorter ones continued one from the other (a PSEUDO
// MULTI-SEGMENT), at about half the attention's cost. Pure: JSON in, the
// model config's keys out; tested without an engine.
//
// Kept as GROUPS of the clip's own frames and a square 0/1 MAP over them,
// row i the groups group i attends. A group starts at a frame of what the
// person planned -- the segment's own span, a frame from its start --
// never a latent: a segment's length moves with its model's grid, and a
// continuation through a clip's end makes frames before it (they join the
// first group). Its latent frames are worked out where the clip's length
// is known, at the job's build (`attention_keys`).
//
//   {"groups": [{"start": 0, "kind": "reference"},
//               {"start": 16, "kind": "chunk", "chunk": 1},
//               {"start": 96, "kind": "guide", "chunk": 1}, ...],
//    "map": [[1,1,1,0,...], ...],
//    "pins": "all" | "chunk",
//    "preset": {"chunks": 3, "by": "equal" | "shots",
//               "guide": 24, "opening": 16},
//    "edited": true}
//
// A GUIDE group is the last frames of a chunk, attended by the next chunk
// and attending it back: both ways, as vpipe found a guide must be (one
// way cut to a new shot a few frames into the next chunk). A REFERENCE
// group is the first chunk's opening, read by every later chunk.

#ifndef VALTZ_ASSIST_ATTENTION_MAP_H
#define VALTZ_ASSIST_ATTENTION_MAP_H

#include "valtz/base/json.h"
#include "valtz/base/result.h"

#include <cstdint>
#include <string>
#include <vector>

namespace valtz::assist {

// H3's video latent clock: a clip of `frames` has 5 ceil(frames / 17) - 3
// latent frames (17 pixel frames a chunk of five, three dropped).
int h3_latent_frames(int frames);
// The latent frame holding pixel frame `pixel` (1 + 4 + 4 + 4 + 4 pixel
// frames a chunk of five), as vpipe places a pin.
int h3_latent_of(int pixel);

// A PRESET's groups and map over a segment's own `frames`: `chunks` near-
// equal (or, `cuts` given -- the shots' starts, from the segment's start
// -- cut there), each pair sharing `guide` frames both ways (the last of
// the earlier chunk's), and `opening` frames of the first chunk -- 0 none
// -- read by every later one. Chunks too short for their guide take a
// shorter one.
Json attention_preset(int frames, int chunks, int guide, int opening,
                      const std::vector<int>& cuts = {});

// Held to its rules: groups sorted, starting at 0, inside `frames` (those
// past it dropped with their rows and columns), the map square at their
// count, 0 / 1, its diagonal set. Null where nothing is left to map (one
// group, or none).
Json normalize_attention(Json attention, int frames);

// What vpipe's minimax-h3-model-config takes for it.
struct AttentionKeys {
  std::string map;           // "[[1,1,0],[1,1,1],[0,1,1]]"
  std::string chunk_frames;  // "35,36,36" latent frames
  bool        pins_follow = false;
};
// For a clip of `made` frames whose first `head` are a tail it redoes
// (they join the first group) and the rest the segment's own. Refused
// (InvalidArgument) where a group comes to no latent frame: groups too
// short for the clip's clock.
Result<AttentionKeys> attention_keys(const Json& attention, int head,
                                     int made);

}  // namespace valtz::assist

#endif  // VALTZ_ASSIST_ATTENTION_MAP_H
