// A picture drawn as a 2-D CLAY MODEL (the plugin's valtz-clay): every
// surface grey matte clay under one light, its shape alone -- no colour,
// texture or print -- from its surface normals.
//
// WHERE THE NORMALS COME FROM. People's from Sapiens 2's normal model
// (vpipe's normal-estimate): made for skin, hair and cloth, and outside a
// person it guesses -- so they are taken where Vision's person mask says
// a person is (clay-mask.mm). Everything else's from a DEPTH model's
// depth: a surface's normal is its slope's (`normals_from_depth`), by the
// camera's focal length -- the depth's SCALE cancels, so a relative depth
// serves as well as a metric one.
//
// THE LIGHT. A key light from above at one side, a weaker fill from the
// other, and a little light from above and around (ambient): every form
// reads, none in black. Clay's albedo a mid grey, sRGB-encoded.
#ifndef VALTZ_PLUGIN_CLAY_H
#define VALTZ_PLUGIN_CLAY_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace valtz::plugin {

// Normals: planar f32 [3, H, W] in the camera's frame -- x right, y up,
// z toward the camera (vpipe's normal-estimate's), unit length.

// Each pixel's normal from its depth (metres, or any scale; not finite
// where nothing is: sky), `focal` in pixels (<= 0: a 58-degree lens
// across the longer side). Where no depth is, (0, 0, 0). The depth is
// smoothed first, edge-aware (its neighbours within 4% of its depth, a
// reach that grows with the picture) and each slope taken on the side
// whose step is smaller -- across an occlusion's edge the near side's
// surface, not the jump; an edge's ramp drawn by the surface behind it.
// `people` (0...1 a pixel, or empty): where people are, and a band of 4 r round
// them, drawn by what is behind them too -- their own clay goes over it,
// and a depth model's hair and fingers are its noisiest.
std::vector<float> normals_from_depth(std::span<const float> depth, int w,
                                      int h, double focal,
                                      std::span<const float> people = {});

// Where the key light comes from: "left" (above it, the default), "right",
// "top", "front".
struct ClayLight {
  float key[3];
  float fill[3];
};
ClayLight clay_light(std::string_view where);

// `normals` shaded as clay into planar u8 [3, H, W] (grey: the three
// planes alike); a normal of no length -- nothing there -- black.
std::vector<std::uint8_t> shade_clay(std::span<const float> normals, int w,
                                     int h, const ClayLight& light);

// The two put together by `mask` (0...1 a pixel: 1 the first): a person's
// clay over the scene's.
void blend_clay(std::span<std::uint8_t> under,
                std::span<const std::uint8_t> over,
                std::span<const float> mask);

// `src` (planar, `c` planes of sw x sh) resampled bilinearly to w x h.
std::vector<float> resample_planes(std::span<const float> src, int c,
                                   int sw, int sh, int w, int h);

}  // namespace valtz::plugin

#endif
