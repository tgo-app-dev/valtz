// 3-D GAUSSIANS (DESIGN §6c): a cloud of them -- 3D Gaussian Splatting's
// -- read from a 3DGS PLY or an antimatter15 .splat, written as a PLY, and
// decoded for the viewport.
//
// Files keep the 3DGS convention: OpenCV's axes (+Y down, +Z away from the
// camera). Read, a cloud is put in Valtz's (Z up): a point (x, y, z) at
// (x, z, -y), each Gaussian's rotation turned with it -- the turn is a
// proper rotation, so a Gaussian's scales stay its own. Its spherical
// harmonics past the DC term are kept as read for writing back; they are
// turned only by an export whose turn is none (a cloud moved but not
// turned keeps them; one turned loses them, said: rotating SH is not done).
//
// The decoded copy, a ".vsplat" in the managed cache, is what the GPU
// draws: "VSPL", version 1, u32 count, u32 flags (1: moving), f32 bounds
// (6), f32 duration (s; 0 still), f32 0, then 16 floats a Gaussian at a
// 16-byte boundary -- position (3), opacity (sigmoid applied), scale (3,
// exp applied), 0, rotation (x y z w, normalized), colour (r g b from the
// DC term, 0..1, and 1) -- and, moving, 16 more a Gaussian after them:
// velocity forward (3), its time; velocity backward (3), its time
// variance; angular velocity forward (3), its opacity's DC offset (C0
// applied); angular velocity backward (3), 0.
//
// A MOVING cloud (NoPo4D's 4-D Gaussians from a clip) is what Valtz keeps
// and draws: each Gaussian has its own time t_i in 0..1 (the clip's
// first frame to its last, `duration` seconds), a temporal variance and
// velocities forward and backward in time, linear and angular. At time t
// its centre is p + v |t - t_i| (v forward for t >= t_i), its rotation
// q * aa(w |t - t_i|) (w in its own frame), its opacity o exp(-(t -
// t_i)^2 / 2 var) + C0 op_dc, clamped to 0..1 -- vpipe's bake, the
// reference renderer's arithmetic. Valtz's own file of it is a 3DGS PLY
// with the motion as more properties (t, t_var, vf_*, vb_*, wf_*, wb_*,
// op_dc) and "comment valtz moving duration <s>"; no other program reads
// that motion, so an export BAKES it (bake_splats) to fixed frames.
#ifndef VALTZ_MEDIA_SPLATS_H
#define VALTZ_MEDIA_SPLATS_H

#include "valtz/base/result.h"
#include "valtz/media/scene.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace valtz::media {

// The camera a cloud was made from (a photo's, Depth Anything 3's first
// view), in Valtz's frame: where it was, where it looked, its up, its
// vertical field of view, and how far ahead what it saw lies (the
// cloud's median depth) -- the viewport opens there, the picture as it
// was taken. Kept in Valtz's own PLY as a comment.
struct SplatCamera {
  bool   present = false;
  Vec3   eye;
  Vec3   forward{0, 1, 0};
  Vec3   up{0, 0, 1};
  double yfov = 0;     // degrees
  double focus = 1;    // scene units ahead
};

struct Splats {
  std::size_t        count = 0;
  std::vector<float> position;   // x y z a Gaussian (Valtz's frame)
  std::vector<float> scale;      // log scale, 3 a Gaussian
  std::vector<float> rotation;   // w x y z a Gaussian (the PLY's order)
  std::vector<float> opacity;    // logit
  std::vector<float> dc;         // f_dc_0..2 a Gaussian
  std::vector<float> rest;       // f_rest_*, `rest_per` a Gaussian
  int                rest_per = 0;
  // Moving: each Gaussian's time, temporal variance, velocities (Valtz's
  // frame, scene units per unit of time; 3 each) and angular velocities
  // (its own frame, radians per unit of time), its opacity SH's DC term.
  bool               moving = false;
  double             duration = 0;    // seconds the time 0..1 spans
  std::vector<float> time;
  std::vector<float> time_var;
  std::vector<float> vel_fwd, vel_bwd;
  std::vector<float> omega_fwd, omega_bwd;
  std::vector<float> opacity_dc;
  SplatCamera        camera;

  Bounds bounds() const;
};

bool is_splat_file(const std::filesystem::path&);   // .ply of 3DGS, .splat
Result<Splats> read_splats(const std::filesystem::path&);

// Written as a 3DGS PLY (binary, OpenCV's axes), each Gaussian placed by
// `m` -- a turn and a scale with no shear; SH past DC kept only where `m`
// turns nothing (`kept_rest` false otherwise). Still clouds: a moving one
// is refused (bake it first). The first cloud's camera goes with it,
// placed by its `m`.
Status write_splats_ply(const std::vector<std::pair<const Splats*, Mat4>>&,
                        const std::filesystem::path&,
                        bool* kept_rest = nullptr);

Status write_vsplat(const Splats&, const std::filesystem::path&);
// A moving cloud's own file (Valtz's storage, never an export): the PLY
// with its motion. A still cloud is written as write_splats_ply writes it.
Status write_moving_splats(const Splats&, const std::filesystem::path&);
// A moving cloud baked at time t (0..1, clamped): each Gaussian moved,
// turned and faded, those under `min_opacity` dropped (vpipe's
// save-gaussians': 0.004, about one 8-bit level) -- still, the
// view-dependent part of the opacity lost. A still cloud as it is.
Splats bake_splats(const Splats&, double t, float min_opacity = 0.004f);

}  // namespace valtz::media

#endif
