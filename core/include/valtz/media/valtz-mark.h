// THE VALTZ MARK as media (DESIGN §10a Insert Valtz Mark): the V mark
// beside the word "valtz", and its SONIC LOGO -- what File › Insert Valtz
// Mark puts on a composition.
//
// The mark is drawn by the app's own Metal renderer (app/macos/Sources/
// Mark), which is Swift: tools/valtz-mark, a process of its own, draws it
// -- the light sweep once, a clip; or settled, a still -- so valtzctl can
// make it too, and it is drawn at each size asked, never scaled. The
// sound is a recording, compiled in (core/resources/valtz-sonic-logo.m4a).

#ifndef VALTZ_MEDIA_VALTZ_MARK_H
#define VALTZ_MEDIA_VALTZ_MARK_H

#include "valtz/base/rational.h"
#include "valtz/base/result.h"

#include <filesystem>

namespace valtz::media {

// How long the mark's clip and its sound run: the sweep's second, the
// mark held after it while the second chord rings out.
inline constexpr double kMarkSeconds = 4.0;

// The SONIC LOGO written as a 32-bit float WAV: 48 kHz stereo,
// kMarkSeconds long, decoded from the AAC Valtz carries (192 kb/s), peaking at -3 dBFS. A concert grand's A7(no3) -- A3 E4 G4 -- at 0,
// resolving at 2 s to D/A -- A3 D4 F#4, softer, the first chord's pedal
// lifted just before it -- in a small hall, faded out. Played on
// recordings of Alexander Holm's Salamander Grand Piano (CC BY 3.0:
// 3rd-party/salamander-grand-piano); tools/valtz-mark/sonic-logo.mm made
// it.
Status write_sonic_logo(const std::filesystem::path& wav);

// The mark drawn (tools/valtz-mark): `frames` 0 a still (.png, its
// transparency kept), else a clip of that many frames at `fps` (.mov,
// ProRes 4444 with alpha) -- `sound` joined to it when given. The mark
// and the word fill the picture as one lockup, centred. Blocking.
struct MarkRender {
  int                   width = 0;
  int                   height = 0;
  int                   frames = 0;
  Rational              fps{24, 1};
  std::filesystem::path out;
  std::filesystem::path sound;
};
Status render_valtz_mark(const MarkRender&);

// Where tools/valtz-mark is ($VALTZ_MARK_HELPER, beside the executable,
// its Contents/Helpers, the build's); empty when nowhere.
std::filesystem::path valtz_mark_helper();

}  // namespace valtz::media

#endif  // VALTZ_MEDIA_VALTZ_MARK_H
