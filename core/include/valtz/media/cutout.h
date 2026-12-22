// A picture's SUBJECT CUT OUT (DESIGN §6c, To 3D): what an image-to-3D
// model takes -- TRELLIS.2 and TripoSplat refuse a picture with no
// transparency, and the background removers their releases use are
// non-commercial and not ported. macOS's own subject lifting (Vision's
// foreground instance mask, the Photos "lift subject" model, on device,
// nothing downloaded) makes the alpha; the pixels are the picture's own.
//
// A picture already transparent -- 1% of its pixels or more below full
// alpha -- is taken AS IT IS: its maker cut it out. `keep` asks for that
// alone: no mask is made, and a picture with no transparency is refused.

#ifndef VALTZ_MEDIA_CUTOUT_H
#define VALTZ_MEDIA_CUTOUT_H

#include "valtz/base/result.h"

#include <filesystem>
#include <string>

namespace valtz::media {

struct CutOut {
  std::filesystem::path path;  // the RGBA PNG written
  int  width = 0;
  int  height = 0;
  bool masked = false;         // Vision's mask made it (else its own)
  int  subjects = 0;           // instances Vision found (all kept)
  double coverage = 0;         // the share of pixels kept, 0..1
};

// `in` (any picture ImageIO reads; EXIF orientation applied) written as
// an 8-bit RGBA PNG at `out`, its subject alone opaque. `name` names it
// in a refusal (no subject found).
Result<CutOut> cut_out_subject(const std::filesystem::path& in,
                               const std::filesystem::path& out,
                               bool keep, const std::string& name);

}

#endif
