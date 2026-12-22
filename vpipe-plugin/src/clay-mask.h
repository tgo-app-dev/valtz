// Where PEOPLE are in a picture, 0...1 a pixel: Vision's person
// segmentation (VNGeneratePersonSegmentationRequest) -- the clay's
// person mask (clay.h): Sapiens 2's normals are taken there alone.
#ifndef VALTZ_PLUGIN_CLAY_MASK_H
#define VALTZ_PLUGIN_CLAY_MASK_H

#include <cstdint>
#include <memory>
#include <vector>

namespace valtz::plugin {

class PersonMask {
public:
  // `video`: one request kept across a clip's frames (Vision steadies its
  // mask from frame to frame), at its balanced quality; a picture's at
  // its accurate one.
  explicit PersonMask(bool video);
  ~PersonMask();
  PersonMask(const PersonMask&) = delete;
  PersonMask& operator=(const PersonMask&) = delete;

  // Planar u8 RGB [3, h, w] in; the mask at w x h out -- empty where
  // Vision could not read it (none found: all 0).
  std::vector<float> of(const std::uint8_t* rgb, int w, int h);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

}  // namespace valtz::plugin

#endif
