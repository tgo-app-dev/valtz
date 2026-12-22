#include "valtz/media/cutout.h"

#include "valtz/base/message.h"

#import <CoreImage/CoreImage.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <Vision/Vision.h>

#include <vector>

namespace valtz::media {

namespace fs = std::filesystem;

namespace {

// The picture as 8-bit RGBA, sRGB, unpremultiplied, upright.
struct Pixels {
  int w = 0, h = 0;
  std::vector<unsigned char> rgba;
};

Pixels
draw_rgba(CGImageRef img)
{
  Pixels p;
  p.w = static_cast<int>(CGImageGetWidth(img));
  p.h = static_cast<int>(CGImageGetHeight(img));
  p.rgba.assign(static_cast<size_t>(p.w) * p.h * 4, 0);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  // Premultiplied is what Core Graphics draws into; undone below.
  CGContextRef ctx = CGBitmapContextCreate(
      p.rgba.data(), p.w, p.h, 8, p.w * 4, cs,
      static_cast<uint32_t>(kCGImageAlphaPremultipliedLast) |
          static_cast<uint32_t>(kCGBitmapByteOrder32Big));
  CGColorSpaceRelease(cs);
  if (!ctx) {
    p.w = p.h = 0;
    return p;
  }
  CGContextDrawImage(ctx, CGRectMake(0, 0, p.w, p.h), img);
  CGContextRelease(ctx);
  for (size_t i = 0; i < p.rgba.size(); i += 4) {
    const unsigned a = p.rgba[i + 3];
    if (a > 0 && a < 255) {
      for (int c = 0; c < 3; ++c) {
        p.rgba[i + c] = static_cast<unsigned char>(
            std::min(255u, (p.rgba[i + c] * 255u + a / 2) / a));
      }
    }
  }
  return p;
}

Status
write_png(const Pixels& p, const fs::path& out)
{
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CFDataRef data = CFDataCreate(nullptr, p.rgba.data(),
                                static_cast<CFIndex>(p.rgba.size()));
  CGDataProviderRef prov = CGDataProviderCreateWithCFData(data);
  CGImageRef img = CGImageCreate(
      p.w, p.h, 8, 32, p.w * 4, cs,
      static_cast<CGBitmapInfo>(
          static_cast<uint32_t>(kCGImageAlphaLast) |
          static_cast<uint32_t>(kCGBitmapByteOrder32Big)),
      prov, nullptr, false,
      kCGRenderingIntentDefault);
  CGDataProviderRelease(prov);
  CFRelease(data);
  CGColorSpaceRelease(cs);
  if (!img) {
    return make_error(Code::Internal, "the cut-out could not be made");
  }
  NSURL* url = [NSURL fileURLWithPath:@(out.c_str())];
  CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
      (__bridge CFURLRef)url, (__bridge CFStringRef)UTTypePNG.identifier,
      1, nullptr);
  bool done = false;
  if (dst) {
    CGImageDestinationAddImage(dst, img, nullptr);
    done = CGImageDestinationFinalize(dst);
    CFRelease(dst);
  }
  CGImageRelease(img);
  if (!done) {
    return make_error(Code::Io, "the cut-out could not be written: " +
                                    out.string());
  }
  return ok_status();
}

}

Result<CutOut>
cut_out_subject(const fs::path& in, const fs::path& out, bool keep,
                const std::string& name)
{
  @autoreleasepool {
    NSURL* url = [NSURL fileURLWithPath:@(in.c_str())];
    CGImageSourceRef src =
        CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    if (!src) {
      return make_error(Code::Io, "cannot read the picture: " + in.string());
    }
    // Upright, at its own size: the thumbnail path applies EXIF's turn.
    NSDictionary* opts = @{
      (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
      (id)kCGImageSourceCreateThumbnailWithTransform : @YES,
      (id)kCGImageSourceThumbnailMaxPixelSize : @(1 << 15),
    };
    CGImageRef img = CGImageSourceCreateThumbnailAtIndex(
        src, 0, (__bridge CFDictionaryRef)opts);
    CFRelease(src);
    if (!img) {
      return make_error(Code::Io, "cannot read the picture: " + in.string());
    }
    Pixels p = draw_rgba(img);
    if (p.w <= 0) {
      CGImageRelease(img);
      return make_error(Code::Internal, "cannot draw the picture");
    }
    size_t clear = 0;
    for (size_t i = 3; i < p.rgba.size(); i += 4) {
      clear += p.rgba[i] < 250 ? 1 : 0;
    }
    const size_t n = static_cast<size_t>(p.w) * p.h;
    CutOut c;
    c.path = out;
    c.width = p.w;
    c.height = p.h;
    // Its own transparency: cut out by its maker.
    if (clear * 100 >= n || keep) {
      CGImageRelease(img);
      if (clear == 0) {
        return make_error(Code::InvalidArgument, msg::kNoSubject,
                          {{"name", name}});
      }
      c.coverage = 1.0 - static_cast<double>(clear) / n;
      VALTZ_TRY(write_png(p, out));
      return c;
    }
    VNImageRequestHandler* handler =
        [[VNImageRequestHandler alloc] initWithCGImage:img options:@{}];
    VNGenerateForegroundInstanceMaskRequest* req =
        [[VNGenerateForegroundInstanceMaskRequest alloc] init];
    NSError* err = nil;
    const bool ran = [handler performRequests:@[ req ] error:&err];
    CGImageRelease(img);
    VNInstanceMaskObservation* obs =
        ran && req.results.count > 0 ? req.results.firstObject : nil;
    if (!obs || obs.allInstances.count == 0) {
      return make_error(Code::InvalidArgument, msg::kNoSubject,
                        {{"name", name}});
    }
    c.subjects = static_cast<int>(obs.allInstances.count);
    // The mask, soft at its edge, at the picture's size.
    CVPixelBufferRef mask =
        [obs generateScaledMaskForImageForInstances:obs.allInstances
                                 fromRequestHandler:handler
                                              error:&err];
    if (!mask) {
      return make_error(Code::Internal,
                        std::string("Vision made no mask: ") +
                            (err ? err.localizedDescription.UTF8String
                                 : "unknown"));
    }
    CVPixelBufferLockBaseAddress(mask, kCVPixelBufferLock_ReadOnly);
    const int mw = static_cast<int>(CVPixelBufferGetWidth(mask));
    const int mh = static_cast<int>(CVPixelBufferGetHeight(mask));
    const size_t row = CVPixelBufferGetBytesPerRow(mask);
    const OSType fmt = CVPixelBufferGetPixelFormatType(mask);
    const auto* base =
        static_cast<const unsigned char*>(CVPixelBufferGetBaseAddress(mask));
    size_t kept = 0;
    for (int y = 0; y < p.h; ++y) {
      const int my = std::min(mh - 1, y * mh / p.h);
      for (int x = 0; x < p.w; ++x) {
        const int mx = std::min(mw - 1, x * mw / p.w);
        float v = 0;
        if (fmt == kCVPixelFormatType_OneComponent32Float) {
          v = reinterpret_cast<const float*>(base + my * row)[mx];
        } else {
          v = base[my * row + mx] / 255.f;
        }
        const auto a = static_cast<unsigned char>(
            std::clamp(v, 0.f, 1.f) * 255.f + 0.5f);
        p.rgba[(static_cast<size_t>(y) * p.w + x) * 4 + 3] = a;
        kept += a >= 128 ? 1 : 0;
      }
    }
    CVPixelBufferUnlockBaseAddress(mask, kCVPixelBufferLock_ReadOnly);
    CVPixelBufferRelease(mask);
    c.masked = true;
    c.coverage = static_cast<double>(kept) / n;
    if (kept == 0) {
      return make_error(Code::InvalidArgument, msg::kNoSubject,
                        {{"name", name}});
    }
    VALTZ_TRY(write_png(p, out));
    return c;
  }
}

}
