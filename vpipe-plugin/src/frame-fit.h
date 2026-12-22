// A SCENE'S FRAMES FITTED to what its vision tower reads of one video.
//
// Qwen3-VL's video processor sizes a whole clip at once: its frames'
// pixels, summed (the count rounded up to its two-frame temporal patch),
// at most `video_max_pixels` (its repos' 25,165,824 -- about 12,288
// vision tokens); past it every frame is shrunk alike, by the square root
// of how far over it is, each side a multiple of 32. The model was taught
// on video read so. Fed twice that -- a 16-second shot read at eight a
// second, 864 x 480: 26,642 tokens -- it lost the shot's order (a pan
// that found a woman told as a pull back from her); the same frames
// within the budget, or half of them, kept it.
//
// So the summary stage keeps EVERY frame of a shot at the rate asked and
// fits their size, as the processor does -- never thinning them in time
// for it.

#ifndef VALTZ_VPIPE_PLUGIN_FRAME_FIT_H
#define VALTZ_VPIPE_PLUGIN_FRAME_FIT_H

#include <cstdint>

namespace valtz::plugin {

struct FrameSize {
  int h = 0;
  int w = 0;
};

// The size `frames` frames of h x w are read at within `budget` pixels
// (0: no budget): theirs where they fit (never enlarged), else the
// processor's smart_resize -- each side floor(side / beta / align) x
// align, beta = sqrt(frames x h x w / budget), `align` at least.
FrameSize fit_scene(int frames, int h, int w, std::int64_t budget,
                    int align = 32);

// A planar 8-bit frame [c, h, w] made [c, nh, nw] -- smaller, each pixel
// the mean of the source area it covers (partial pixels weighed).
void shrink_planar(const std::uint8_t* src, int c, int h, int w,
                   std::uint8_t* dst, int nh, int nw);

}

#endif
