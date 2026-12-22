// What a clip's frames hold, read for a plan written from it
// (media/frame-read.h, DESIGN §4ab): a letterbox's picture found, its
// subtitles read where they show, a person cut out within the picture.
#include "testing.h"

#include "valtz/media/frame-read.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace valtz;
namespace fs = std::filesystem;

namespace {

constexpr int kW = 640, kH = 360, kBar = 45, kFrames = 96;

// A letterboxed clip at 24 a second: bars of 45 rows, a textured picture
// between, and SUBTITLES centred in the lower bar -- "Where are we going"
// over frames 12-35, "Home at last" over 48-71.
bool
write_letterboxed(const fs::path& p)
{
  NSURL* url = [NSURL fileURLWithPath:@(p.c_str())];
  [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
  NSError* err = nil;
  AVAssetWriter* w = [AVAssetWriter assetWriterWithURL:url
                                              fileType:AVFileTypeQuickTimeMovie
                                                 error:&err];
  if (!w) {
    return false;
  }
  AVAssetWriterInput* in = [AVAssetWriterInput
      assetWriterInputWithMediaType:AVMediaTypeVideo
                     outputSettings:@{
                       AVVideoCodecKey : AVVideoCodecTypeH264,
                       AVVideoWidthKey : @(kW),
                       AVVideoHeightKey : @(kH),
                       AVVideoCompressionPropertiesKey :
                           @{AVVideoAverageBitRateKey : @(8000000)},
                     }];
  in.expectsMediaDataInRealTime = NO;
  auto* a = [AVAssetWriterInputPixelBufferAdaptor
      assetWriterInputPixelBufferAdaptorWithAssetWriterInput:in
                                 sourcePixelBufferAttributes:nil];
  [w addInput:in];
  if (![w startWriting]) {
    return false;
  }
  [w startSessionAtSourceTime:kCMTimeZero];
  CTFontRef font = CTFontCreateWithName(CFSTR("Helvetica-Bold"), 26, nullptr);
  for (int i = 0; i < kFrames; ++i) {
    CVPixelBufferRef pb = nullptr;
    CVPixelBufferCreate(nullptr, kW, kH, kCVPixelFormatType_32BGRA, nullptr,
                        &pb);
    CVPixelBufferLockBaseAddress(pb, 0);
    auto* px = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddress(pb));
    const auto row = CVPixelBufferGetBytesPerRow(pb);
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        std::uint8_t* q = px + y * row + x * 4;
        const bool bar = y < kBar || y >= kH - kBar;
        const int v = bar ? 0
                          : 110 + static_cast<int>(
                                60 * std::sin(0.07 * (x + 2 * i)) *
                                std::cos(0.05 * y));
        q[0] = q[1] = q[2] = static_cast<std::uint8_t>(v);
        q[3] = 255;
      }
    }
    const char* words = i >= 12 && i < 36   ? "Where are we going"
                        : i >= 48 && i < 72 ? "Home at last"
                                            : nullptr;
    if (words) {
      CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
      CGContextRef ctx = CGBitmapContextCreate(
          px, kW, kH, 8, row, cs,
          static_cast<std::uint32_t>(kCGImageAlphaPremultipliedFirst) |
              static_cast<std::uint32_t>(kCGBitmapByteOrder32Little));
      CGColorSpaceRelease(cs);
      CFStringRef s = CFStringCreateWithCString(nullptr, words,
                                                kCFStringEncodingUTF8);
      CGColorRef white = CGColorCreateGenericRGB(1, 1, 1, 1);
      const void* keys[] = {kCTFontAttributeName,
                            kCTForegroundColorAttributeName};
      const void* vals[] = {font, white};
      CFDictionaryRef attrs = CFDictionaryCreate(
          nullptr, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks,
          &kCFTypeDictionaryValueCallBacks);
      CFAttributedStringRef as =
          CFAttributedStringCreate(nullptr, s, attrs);
      CTLineRef line = CTLineCreateWithAttributedString(as);
      const double lw = CTLineGetTypographicBounds(line, nullptr, nullptr,
                                                   nullptr);
      CGContextSetTextPosition(ctx, (kW - lw) / 2, 14);  // y up: the bar
      CTLineDraw(line, ctx);
      CFRelease(line);
      CFRelease(as);
      CFRelease(attrs);
      CGColorRelease(white);
      CFRelease(s);
      CGContextRelease(ctx);
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
    while (!in.readyForMoreMediaData) {
      [NSThread sleepForTimeInterval:0.005];
    }
    [a appendPixelBuffer:pb withPresentationTime:CMTimeMake(i, 24)];
    CVPixelBufferRelease(pb);
  }
  CFRelease(font);
  [in markAsFinished];
  dispatch_semaphore_t sem = dispatch_semaphore_create(0);
  [w finishWritingWithCompletionHandler:^{
    dispatch_semaphore_signal(sem);
  }];
  dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
  return w.status == AVAssetWriterStatusCompleted;
}

std::pair<std::size_t, std::size_t>
png_size(const fs::path& p)
{
  CGImageSourceRef s = CGImageSourceCreateWithURL(
      (__bridge CFURLRef)[NSURL fileURLWithPath:@(p.c_str())], nullptr);
  if (!s) {
    return {0, 0};
  }
  CGImageRef img = CGImageSourceCreateImageAtIndex(s, 0, nullptr);
  CFRelease(s);
  if (!img) {
    return {0, 0};
  }
  std::pair<std::size_t, std::size_t> out{CGImageGetWidth(img),
                                          CGImageGetHeight(img)};
  CGImageRelease(img);
  return out;
}

}

// The picture between a letterbox's bars; its subtitles where they show,
// to the frame; a person's crop kept within the picture.
TEST(frame_read, a_letterbox_and_its_subtitles_are_read)
{
  const fs::path dir = fs::temp_directory_path() / "valtz-frame-read";
  fs::create_directories(dir);
  const fs::path clip = dir / "letterboxed.mov";
  REQUIRE(write_letterboxed(clip));
  const double seconds = kFrames / 24.0;
  auto area = media::picture_area(clip, seconds);
  REQUIRE_OK(area);
  CHECK((*area)[0] == 0.0 && (*area)[2] == 1.0);
  CHECK(std::abs((*area)[1] - kBar / double(kH)) < 0.015);
  CHECK(std::abs((*area)[3] - (kH - kBar) / double(kH)) < 0.015);
  // Its subtitles: the lower bar.
  const auto band = media::subtitle_band(*area);
  CHECK(band[1] == (*area)[3] && band[3] == 1.0);
  auto subs = media::subtitles_in_movie(clip, seconds, *area, 24, 0.5);
  REQUIRE_OK(subs);
  REQUIRE(subs->size() == 2);
  CHECK(media::same_subtitle((*subs)[0].text, "Where are we going"));
  CHECK(std::abs((*subs)[0].start - 12 / 24.0) < 1.5 / 24);
  CHECK(std::abs((*subs)[0].end - 36 / 24.0) < 1.5 / 24);
  CHECK(media::same_subtitle((*subs)[1].text, "Home at last"));
  CHECK(std::abs((*subs)[1].start - 48 / 24.0) < 1.5 / 24);
  CHECK(std::abs((*subs)[1].end - 72 / 24.0) < 1.5 / 24);
  // The words on screen are the picture's: the subtitles apart.
  auto words = media::text_in_movie(clip, 1.0, *area, true);
  REQUIRE_OK(words);
  CHECK(words->empty());
  // Read as a frame of no bars: the subtitle at its foot, centred, left
  // out of the words on screen -- unless asked for.
  words = media::text_in_movie(clip, 1.0, {0, 0, 1, 1}, true);
  REQUIRE_OK(words);
  CHECK(words->empty());
  words = media::text_in_movie(clip, 1.0, {0, 0, 1, 1}, false);
  REQUIRE_OK(words);
  REQUIRE(words->size() == 1);
  CHECK(media::same_subtitle(words->front(), "Where are we going"));
  // A box reaching into the bars: cut at the picture.
  const fs::path crop = dir / "crop.png";
  REQUIRE_OK(media::write_movie_crop(clip, 1.0, {0.25, 0.0, 0.75, 1.0},
                                     crop, 1000, 0.0, *area));
  const auto [cw, ch] = png_size(crop);
  CHECK(cw == 320);
  CHECK(std::abs(static_cast<double>(ch) - (kH - 2 * kBar)) <= 2);
  // No bars: the frame's lowest quarter.
  const auto whole = media::subtitle_band({0, 0, 1, 1});
  CHECK(whole[1] == 0.75);
  fs::remove_all(dir);
}

// Two readings of one line are one subtitle where most characters agree.
TEST(frame_read, readings_of_one_subtitle_agree)
{
  CHECK(media::same_subtitle("非常感谢大家今天的搭乘", "非常感谢大家今天搭乘"));
  CHECK(media::same_subtitle("Home at last", "Home at last."));
  CHECK(!media::same_subtitle("终于回家了", "3年了耶"));
  CHECK(!media::same_subtitle("Home at last", ""));
  CHECK(media::same_subtitle("", ""));
}
