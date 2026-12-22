#include "clay-mask.h"

#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <Vision/Vision.h>

#include <algorithm>

namespace valtz::plugin {

struct PersonMask::Impl {
  VNGeneratePersonSegmentationRequest* request = nil;
  VNSequenceRequestHandler* sequence = nil;
};

PersonMask::PersonMask(bool video) : _impl(std::make_unique<Impl>())
{
  @autoreleasepool {
    _impl->request = [[VNGeneratePersonSegmentationRequest alloc] init];
    _impl->request.qualityLevel =
        video ? VNGeneratePersonSegmentationRequestQualityLevelBalanced
              : VNGeneratePersonSegmentationRequestQualityLevelAccurate;
    _impl->request.outputPixelFormat = kCVPixelFormatType_OneComponent8;
    if (video) {
      _impl->sequence = [[VNSequenceRequestHandler alloc] init];
    }
  }
}

PersonMask::~PersonMask() = default;

std::vector<float>
PersonMask::of(const std::uint8_t* rgb, int w, int h)
{
  @autoreleasepool {
    CVPixelBufferRef pb = nullptr;
    if (CVPixelBufferCreate(kCFAllocatorDefault, static_cast<size_t>(w),
                            static_cast<size_t>(h), kCVPixelFormatType_32BGRA,
                            nullptr, &pb) != kCVReturnSuccess) {
      return {};
    }
    CVPixelBufferLockBaseAddress(pb, 0);
    auto* base = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddress(pb));
    const size_t row = CVPixelBufferGetBytesPerRow(pb);
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (int y = 0; y < h; ++y) {
      std::uint8_t* d = base + static_cast<size_t>(y) * row;
      for (int x = 0; x < w; ++x) {
        const size_t i = static_cast<size_t>(y) * w + x;
        d[4 * x + 0] = rgb[2 * n + i];
        d[4 * x + 1] = rgb[n + i];
        d[4 * x + 2] = rgb[i];
        d[4 * x + 3] = 255;
      }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
    NSError* err = nil;
    BOOL ok = NO;
    if (_impl->sequence) {
      ok = [_impl->sequence performRequests:@[ _impl->request ]
                            onCVPixelBuffer:pb
                                      error:&err];
    } else {
      VNImageRequestHandler* handler =
          [[VNImageRequestHandler alloc] initWithCVPixelBuffer:pb
                                                       options:@{}];
      ok = [handler performRequests:@[ _impl->request ] error:&err];
    }
    CVPixelBufferRelease(pb);
    VNPixelBufferObservation* obs = _impl->request.results.firstObject;
    if (!ok || !obs) {
      return {};
    }
    CVPixelBufferRef m = obs.pixelBuffer;
    CVPixelBufferLockBaseAddress(m, kCVPixelBufferLock_ReadOnly);
    const auto* mb =
        static_cast<const std::uint8_t*>(CVPixelBufferGetBaseAddress(m));
    const int mw = static_cast<int>(CVPixelBufferGetWidth(m));
    const int mh = static_cast<int>(CVPixelBufferGetHeight(m));
    const size_t mrow = CVPixelBufferGetBytesPerRow(m);
    std::vector<float> out(n, 0.0F);
    // Bilinearly to the picture's size.
    for (int y = 0; y < h; ++y) {
      const float fy = std::clamp((y + 0.5F) * mh / h - 0.5F, 0.0F,
                                  static_cast<float>(mh - 1));
      const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, mh - 1);
      const float ty = fy - y0;
      for (int x = 0; x < w; ++x) {
        const float fx = std::clamp((x + 0.5F) * mw / w - 0.5F, 0.0F,
                                    static_cast<float>(mw - 1));
        const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, mw - 1);
        const float tx = fx - x0;
        const auto at = [&](int xx, int yy) {
          return mb[static_cast<size_t>(yy) * mrow + xx] / 255.0F;
        };
        const float a = at(x0, y0) * (1 - tx) + at(x1, y0) * tx;
        const float b = at(x0, y1) * (1 - tx) + at(x1, y1) * tx;
        out[static_cast<size_t>(y) * w + x] = a * (1 - ty) + b * ty;
      }
    }
    CVPixelBufferUnlockBaseAddress(m, kCVPixelBufferLock_ReadOnly);
    return out;
  }
}

}  // namespace valtz::plugin
