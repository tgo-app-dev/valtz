#include "valtz/media/frame-read.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <Vision/Vision.h>

#include <algorithm>
#include <cmath>
#include <cctype>

namespace valtz::media {

namespace {

// The frame at `seconds`, upright, as the player shows it.
Result<CGImageRef>
frame_at(const std::filesystem::path& src, double seconds)
{
  NSURL* url = [NSURL fileURLWithPath:@(src.c_str())];
  AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
  AVAssetImageGenerator* gen =
      [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
  gen.appliesPreferredTrackTransform = YES;
  gen.requestedTimeToleranceBefore = kCMTimeZero;
  gen.requestedTimeToleranceAfter = CMTimeMakeWithSeconds(0.05, 600);
  __block CGImageRef img = nullptr;
  __block NSString* why = nil;
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  [gen generateCGImageAsynchronouslyForTime:CMTimeMakeWithSeconds(
                                                std::max(0.0, seconds), 600)
                          completionHandler:^(CGImageRef got, CMTime,
                                              NSError* e) {
                            if (got) {
                              img = CGImageRetain(got);
                            } else {
                              why = e.localizedDescription;
                            }
                            dispatch_semaphore_signal(done);
                          }];
  dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
  if (!img) {
    return make_error(Code::Io, std::string("could not read the frame: ") +
                                    (why ? why.UTF8String : "?"));
  }
  return img;
}

}

Status
write_movie_crop(const std::filesystem::path& src, double seconds,
                 std::array<double, 4> box, const std::filesystem::path& out,
                 int most, double margin, std::array<double, 4> within,
                 bool outline)
{
  VALTZ_ASSIGN(CGImageRef img, frame_at(src, seconds));
  const double W = static_cast<double>(CGImageGetWidth(img));
  const double H = static_cast<double>(CGImageGetHeight(img));
  box = {std::max(box[0], within[0]), std::max(box[1], within[1]),
         std::min(box[2], within[2]), std::min(box[3], within[3])};
  const double bw = (box[2] - box[0]) * W;
  const double bh = (box[3] - box[1]) * H;
  double x1 = box[0] * W - margin * bw;
  double y1 = box[1] * H - margin * bh;
  double x2 = box[2] * W + margin * bw;
  double y2 = box[3] * H + margin * bh;
  x1 = std::clamp(x1, within[0] * W, within[2] * W);
  y1 = std::clamp(y1, within[1] * H, within[3] * H);
  x2 = std::clamp(x2, within[0] * W, within[2] * W);
  y2 = std::clamp(y2, within[1] * H, within[3] * H);
  if (x2 - x1 < 8 || y2 - y1 < 8) {
    CGImageRelease(img);
    return make_error(Code::InvalidArgument, "the box is empty");
  }
  CGImageRef cut = CGImageCreateWithImageInRect(
      img, CGRectMake(std::floor(x1), std::floor(y1),
                      std::ceil(x2 - x1), std::ceil(y2 - y1)));
  CGImageRelease(img);
  if (!cut) {
    return make_error(Code::Io, "could not cut the frame");
  }
  // Made smaller where it is larger than asked.
  const double cw = static_cast<double>(CGImageGetWidth(cut));
  const double ch = static_cast<double>(CGImageGetHeight(cut));
  const double k = std::min(1.0, most / std::max(cw, ch));
  const auto ow = static_cast<size_t>(std::max(1.0, std::round(cw * k)));
  const auto oh = static_cast<size_t>(std::max(1.0, std::round(ch * k)));
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      nullptr, ow, oh, 8, 0, cs,
      static_cast<uint32_t>(kCGImageAlphaNoneSkipLast));
  CGColorSpaceRelease(cs);
  if (!ctx) {
    CGImageRelease(cut);
    return make_error(Code::Io, "could not draw the crop");
  }
  CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
  CGContextDrawImage(ctx, CGRectMake(0, 0, ow, oh), cut);
  CGImageRelease(cut);
  if (outline) {
    // The box in the crop's pixels (y up), a line a hundredth of its size.
    const double sx = static_cast<double>(ow) / (x2 - x1);
    const double sy = static_cast<double>(oh) / (y2 - y1);
    const double lw = std::max(2.0, 0.01 * std::max(ow, oh));
    const CGRect r = CGRectMake(
        (box[0] * W - x1) * sx + lw / 2,
        (y2 - box[3] * H) * sy + lw / 2,
        std::max(1.0, bw * sx - lw), std::max(1.0, bh * sy - lw));
    CGContextSetRGBStrokeColor(ctx, 1, 0.1, 0.1, 1);
    CGContextSetLineWidth(ctx, lw);
    CGContextStrokeRect(ctx, r);
  }
  CGImageRef small = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  NSURL* url = [NSURL fileURLWithPath:@(out.c_str())];
  CGImageDestinationRef dst = CGImageDestinationCreateWithURL(
      (__bridge CFURLRef)url, (__bridge CFStringRef)UTTypePNG.identifier, 1,
      nullptr);
  bool ok = false;
  if (dst) {
    CGImageDestinationAddImage(dst, small, nullptr);
    ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
  }
  CGImageRelease(small);
  if (!ok) {
    return make_error(Code::Io, "could not write the crop");
  }
  return ok_status();
}

namespace {

// A line Vision read, its box in shares of the image it was given (top
// left at 0, 0).
struct Read {
  double      x1, y1, x2, y2;
  std::string text;
};

// `img`'s part in `cut` (shares), as its own image -- Vision's boxes are
// then that part's.
CGImageRef
cut_of(CGImageRef img, std::array<double, 4> cut)
{
  const double w = static_cast<double>(CGImageGetWidth(img));
  const double h = static_cast<double>(CGImageGetHeight(img));
  const CGRect r = CGRectIntegral(CGRectMake(
      cut[0] * w, cut[1] * h, (cut[2] - cut[0]) * w, (cut[3] - cut[1]) * h));
  return CGImageCreateWithImageInRect(img, r);
}

// `correct`: Vision's language correction -- it mends a sign's word, and
// drops a subtitle's particle (的 read away from every frame of a line).
Result<std::vector<Read>>
read_lines(CGImageRef img, bool correct = true)
{
  VNRecognizeTextRequest* req = [[VNRecognizeTextRequest alloc] init];
  req.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
  req.usesLanguageCorrection = correct ? YES : NO;
  if (@available(macOS 13.0, *)) {
    req.automaticallyDetectsLanguage = YES;
  }
  VNImageRequestHandler* h =
      [[VNImageRequestHandler alloc] initWithCGImage:img options:@{}];
  NSError* err = nil;
  if (![h performRequests:@[ req ] error:&err]) {
    return make_error(Code::Engine,
                      std::string("could not read text: ") +
                          (err ? err.localizedDescription.UTF8String : "?"));
  }
  std::vector<Read> out;
  for (VNRecognizedTextObservation* o in req.results) {
    VNRecognizedText* best = [o topCandidates:1].firstObject;
    if (!best || best.confidence < 0.5F) {
      continue;
    }
    std::string t = best.string.UTF8String;
    if (t.size() < 2) {
      continue;
    }
    const CGRect b = o.boundingBox;  // bottom left at 0, 0
    out.push_back({b.origin.x, 1.0 - b.origin.y - b.size.height,
                   b.origin.x + b.size.width, 1.0 - b.origin.y,
                   std::move(t)});
  }
  return out;
}

// A line centred in the band, as a subtitle is: its middle near the
// band's, not the band's whole width.
bool
centred(const Read& r)
{
  return std::abs((r.x1 + r.x2) / 2 - 0.5) < 0.12 && r.x2 - r.x1 < 0.9;
}

// The subtitle shown in `img`: its centred lines in the band, top first,
// joined by a newline ("" none).
std::string
centred_text(const std::vector<Read>& lines)
{
  std::vector<Read> kept;
  for (const auto& r : lines) {
    if (centred(r)) {
      kept.push_back(r);
    }
  }
  std::ranges::sort(kept, {}, &Read::y1);
  std::string out;
  for (const auto& r : kept) {
    out += (out.empty() ? "" : "\n") + r.text;
  }
  return out;
}

// `img` with black of half its height above and below.
CGImageRef
padded(CGImageRef img)
{
  const auto w = CGImageGetWidth(img), h = CGImageGetHeight(img);
  const auto p = h / 2;
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      nullptr, w, h + 2 * p, 8, 0, cs,
      static_cast<uint32_t>(kCGImageAlphaNoneSkipLast));
  CGColorSpaceRelease(cs);
  if (!ctx) {
    return nullptr;
  }
  CGContextSetRGBFillColor(ctx, 0, 0, 0, 1);
  CGContextFillRect(ctx, CGRectMake(0, 0, w, h + 2 * p));
  CGContextDrawImage(ctx, CGRectMake(0, p, w, h), img);
  CGImageRef out = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return out;
}

bool same_subtitle_(const std::string& a, const std::string& b);

// The subtitle shown in `img`: its centred lines in the band, top first,
// joined by a newline ("" none). Read twice -- the band as cut, and with
// black about it: Vision now and then drops a character of one (的 from
// a line, read right in the other) -- the longer of two that agree.
Result<std::string>
subtitle_of(CGImageRef img, std::array<double, 4> band)
{
  CGImageRef part = cut_of(img, band);
  if (!part) {
    return std::string();
  }
  auto lines = read_lines(part, false);
  CGImageRef more = padded(part);
  CGImageRelease(part);
  if (!lines.ok()) {
    if (more) {
      CGImageRelease(more);
    }
    return lines.error();
  }
  std::string out = centred_text(*lines);
  if (more) {
    auto again = read_lines(more, false);
    CGImageRelease(more);
    if (again.ok()) {
      std::string other = centred_text(*again);
      if (other.size() > out.size() &&
          (out.empty() || same_subtitle_(other, out))) {
        out = std::move(other);
      }
    }
  }
  return out;
}

std::u32string
code_points(const std::string& s)
{
  std::u32string out;
  for (std::size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    char32_t v = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
    for (int k = 1; k < n && i + k < s.size(); ++k) {
      v = (v << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    }
    if (v != U' ' && v != U'\n') {
      out.push_back(v);
    }
    i += static_cast<std::size_t>(n);
  }
  return out;
}

// One generator for many frames of a clip.
class Frames {
public:
  explicit Frames(const std::filesystem::path& src)
  {
    NSURL* url = [NSURL fileURLWithPath:@(src.c_str())];
    AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
    _gen = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
    _gen.appliesPreferredTrackTransform = YES;
    _gen.requestedTimeToleranceBefore = kCMTimeZero;
    _gen.requestedTimeToleranceAfter = kCMTimeZero;
  }

  // Released by the caller.
  CGImageRef
  at(double seconds)
  {
    __block CGImageRef img = nullptr;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [_gen generateCGImageAsynchronouslyForTime:CMTimeMakeWithSeconds(
                                                   std::max(0.0, seconds),
                                                   600)
                             completionHandler:^(CGImageRef got, CMTime,
                                                 NSError*) {
                               if (got) {
                                 img = CGImageRetain(got);
                               }
                               dispatch_semaphore_signal(done);
                             }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return img;
  }

private:
  AVAssetImageGenerator* _gen;
};

}

Result<BestView>
best_view(const std::filesystem::path& src,
          const std::vector<std::pair<double, std::array<double, 4>>>& views,
          std::array<double, 4> within)
{
  if (views.empty()) {
    return make_error(Code::InvalidArgument, "no views to choose from");
  }
  Frames frames(src);
  BestView best;
  double top = -1, top_box = -1;
  std::size_t by_box = 0;
  for (std::size_t i = 0; i < views.size(); ++i) {
    const auto& [t, b0] = views[i];
    const std::array<double, 4> b{
        std::max(b0[0], within[0]), std::max(b0[1], within[1]),
        std::min(b0[2], within[2]), std::min(b0[3], within[3])};
    if (b[2] - b[0] <= 0.01 || b[3] - b[1] <= 0.01) {
      continue;
    }
    const double size = (b[2] - b[0]) * (b[3] - b[1]) /
                        ((within[2] - within[0]) * (within[3] - within[1]));
    const bool whole = b0[0] > within[0] + 0.01 && b0[2] < within[2] - 0.01;
    if (const double s = size * (whole ? 1.0 : 0.5); s > top_box) {
      top_box = s;
      by_box = i;
    }
    CGImageRef img = frames.at(t);
    if (!img) {
      continue;
    }
    CGImageRef part = cut_of(img, b);
    CGImageRelease(img);
    if (!part) {
      continue;
    }
    VNDetectFaceCaptureQualityRequest* req =
        [[VNDetectFaceCaptureQualityRequest alloc] init];
    VNImageRequestHandler* h =
        [[VNImageRequestHandler alloc] initWithCGImage:part options:@{}];
    NSError* err = nil;
    const BOOL ran = [h performRequests:@[ req ] error:&err];
    CGImageRelease(part);
    if (!ran) {
      continue;
    }
    // Its largest face (the box's own; another's may reach into it).
    double q = -1, area = 0;
    for (VNFaceObservation* f in req.results) {
      const double a = f.boundingBox.size.width * f.boundingBox.size.height;
      if (f.faceCaptureQuality && a > area) {
        area = a;
        q = f.faceCaptureQuality.doubleValue;
      }
    }
    if (q < 0) {
      continue;
    }
    // A sharp face first; then, of two alike, the larger view.
    const double score = q * (0.7 + 0.3 * std::min(1.0, size * 4));
    if (score > top) {
      top = score;
      best = {i, true, q};
    }
  }
  if (top < 0) {
    best = {by_box, false, 0};
  }
  return best;
}

std::vector<ViewLook>
view_looks(const std::filesystem::path& src,
           const std::vector<std::pair<double, std::array<double, 4>>>& views,
           std::array<double, 4> within, double* aspect)
{
  std::vector<ViewLook> out;
  Frames frames(src);
  for (std::size_t i = 0; i < views.size(); ++i) {
    const auto& [t, b0] = views[i];
    const std::array<double, 4> b{
        std::max(b0[0], within[0]), std::max(b0[1], within[1]),
        std::min(b0[2], within[2]), std::min(b0[3], within[3])};
    if (b[2] - b[0] <= 0.01 || b[3] - b[1] <= 0.01) {
      continue;
    }
    ViewLook look;
    look.index = i;
    look.box = b0;
    CGImageRef img = frames.at(t);
    if (!img) {
      out.push_back(look);
      continue;
    }
    if (aspect && *aspect <= 0) {
      *aspect = static_cast<double>(CGImageGetWidth(img)) /
                std::max<size_t>(1, CGImageGetHeight(img));
    }
    CGImageRef part = cut_of(img, b);
    CGImageRelease(img);
    if (!part) {
      out.push_back(look);
      continue;
    }
    VNDetectFaceRectanglesRequest* rect =
        [[VNDetectFaceRectanglesRequest alloc] init];
    rect.revision = VNDetectFaceRectanglesRequestRevision3;
    VNDetectFaceCaptureQualityRequest* qual =
        [[VNDetectFaceCaptureQualityRequest alloc] init];
    VNImageRequestHandler* h =
        [[VNImageRequestHandler alloc] initWithCGImage:part options:@{}];
    NSError* err = nil;
    const BOOL ran = [h performRequests:@[ rect, qual ] error:&err];
    CGImageRelease(part);
    if (ran) {
      // Its largest face (the box's own; another's may reach into it).
      VNFaceObservation* face = nil;
      double area = 0;
      for (VNFaceObservation* f in rect.results) {
        const double a = f.boundingBox.size.width * f.boundingBox.size.height;
        if (a > area) {
          area = a;
          face = f;
        }
      }
      if (face) {
        const CGRect fb = face.boundingBox;  // the cut's, y up
        const double bw = b[2] - b[0], bh = b[3] - b[1];
        look.face = true;
        look.face_box = {b[0] + fb.origin.x * bw,
                         b[1] + (1 - fb.origin.y - fb.size.height) * bh,
                         b[0] + (fb.origin.x + fb.size.width) * bw,
                         b[1] + (1 - fb.origin.y) * bh};
        look.yaw = face.yaw ? face.yaw.doubleValue : 0;
        // The quality request's face nearest it.
        double near = 1e9;
        for (VNFaceObservation* q in qual.results) {
          const double d =
              std::abs(CGRectGetMidX(q.boundingBox) - CGRectGetMidX(fb)) +
              std::abs(CGRectGetMidY(q.boundingBox) - CGRectGetMidY(fb));
          if (q.faceCaptureQuality && d < near) {
            near = d;
            look.quality = q.faceCaptureQuality.doubleValue;
          }
        }
      }
    }
    out.push_back(look);
  }
  return out;
}

SubjectViews
subject_views(const std::vector<ViewLook>& looks,
              std::array<double, 4> within, double aspect)
{
  SubjectViews out;
  const double ph = std::max(1e-6, within[3] - within[1]);
  double close_score = -1, profile_score = -1, body_score = -1;
  for (const auto& l : looks) {
    if (l.face) {
      const double fh = (l.face_box[3] - l.face_box[1]) / ph;
      const double yaw = std::abs(l.yaw);
      // A close-up: facing, the face a fifth of the picture and more.
      if (yaw <= 0.35 && fh >= 0.2) {
        const double s = l.quality * (0.6 + 0.4 * std::min(1.0, fh * 2));
        if (s > close_score) {
          close_score = s;
          out.close = l;
        }
      }
      // A profile: turned 50 degrees and more, an eighth and more.
      if (yaw >= 0.87 && fh >= 0.125) {
        const double s = fh * (0.5 + l.quality);
        if (s > profile_score) {
          profile_score = s;
          out.profile = l;
        }
      }
    }
    // The full body: whole in the picture, half its height, standing.
    const auto& b = l.box;
    const bool whole = b[0] > within[0] + 0.01 && b[2] < within[2] - 0.01 &&
                       b[1] > within[1] + 0.01 && b[3] < within[3] - 0.01;
    const double bh = (b[3] - b[1]) / ph;
    const double tall = (b[3] - b[1]) /
                        std::max(1e-6, (b[2] - b[0]) * std::max(0.1, aspect));
    if (whole && bh >= 0.5 && tall >= 1.5 && bh > body_score) {
      body_score = bh;
      out.body = l;
    }
  }
  return out;
}

bool
same_subtitle(const std::string& a, const std::string& b)
{
  const std::u32string x = code_points(a), y = code_points(b);
  if (x.empty() || y.empty()) {
    return x.empty() && y.empty();
  }
  // Their edit distance, a quarter of the longer at most.
  std::vector<std::size_t> row(y.size() + 1);
  for (std::size_t j = 0; j <= y.size(); ++j) {
    row[j] = j;
  }
  for (std::size_t i = 1; i <= x.size(); ++i) {
    std::size_t diag = row[0];
    row[0] = i;
    for (std::size_t j = 1; j <= y.size(); ++j) {
      const std::size_t up = row[j];
      row[j] = std::min({row[j] + 1, row[j - 1] + 1,
                         diag + (x[i - 1] == y[j - 1] ? 0 : 1)});
      diag = up;
    }
  }
  return 4 * row[y.size()] <= std::max(x.size(), y.size());
}

namespace {
bool
same_subtitle_(const std::string& a, const std::string& b)
{
  return same_subtitle(a, b);
}
}

std::array<double, 4>
subtitle_band(std::array<double, 4> area)
{
  if (1.0 - area[3] >= 0.05) {
    return {0.0, area[3], 1.0, 1.0};
  }
  return {0.0, 0.75, 1.0, 1.0};
}

Result<std::array<double, 4>>
picture_area(const std::filesystem::path& src, double seconds)
{
  Frames frames(src);
  constexpr int kSamples = 12, kW = 160;
  std::vector<bool> dark_rows, dark_cols;
  int lit = 0, gh = 0;
  for (int i = 0; i < kSamples; ++i) {
    CGImageRef img = frames.at(seconds * (i + 0.5) / kSamples);
    if (!img) {
      continue;
    }
    const double ar = static_cast<double>(CGImageGetHeight(img)) /
                      static_cast<double>(CGImageGetWidth(img));
    const int h = std::max(16, static_cast<int>(std::lround(kW * ar)));
    std::vector<std::uint8_t> g(static_cast<std::size_t>(kW * h));
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceGray();
    CGContextRef ctx = CGBitmapContextCreate(g.data(), kW, h, 8, kW, cs,
                                             kCGImageAlphaNone);
    CGContextDrawImage(ctx, CGRectMake(0, 0, kW, h), img);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    CGImageRelease(img);
    double mean = 0;
    for (const auto v : g) {
      mean += v;
    }
    if (mean / static_cast<double>(g.size()) < 20) {
      continue;  // a black frame says nothing of bars
    }
    if (gh != h) {
      gh = h;
      dark_rows.assign(static_cast<std::size_t>(h), true);
      dark_cols.assign(kW, true);
    }
    const auto median = [](std::vector<std::uint8_t> v) {
      std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
      return v[v.size() / 2];
    };
    for (int y = 0; y < h; ++y) {
      std::vector<std::uint8_t> r(g.begin() + y * kW, g.begin() + (y + 1) * kW);
      if (median(r) > 18) {
        dark_rows[static_cast<std::size_t>(y)] = false;
      }
    }
    for (int x = 0; x < kW; ++x) {
      std::vector<std::uint8_t> c;
      for (int y = 0; y < h; ++y) {
        c.push_back(g[static_cast<std::size_t>(y * kW + x)]);
      }
      if (median(c) > 18) {
        dark_cols[static_cast<std::size_t>(x)] = false;
      }
    }
    ++lit;
  }
  if (lit < 2) {
    return std::array<double, 4>{0, 0, 1, 1};
  }
  const auto run = [](const std::vector<bool>& d, bool from_end) {
    std::size_t n = 0;
    while (n < d.size() && d[from_end ? d.size() - 1 - n : n]) {
      ++n;
    }
    const double share = static_cast<double>(n) / static_cast<double>(d.size());
    return share < 0.02 || share > 0.4 ? 0.0 : share;
  };
  return std::array<double, 4>{run(dark_cols, false), run(dark_rows, false),
                               1.0 - run(dark_cols, true),
                               1.0 - run(dark_rows, true)};
}

Result<std::vector<Subtitle>>
subtitles_in_movie(const std::filesystem::path& src, double seconds,
                   std::array<double, 4> area, double fps, double step)
{
  const auto band = subtitle_band(area);
  Frames frames(src);
  // A band read once is not read again: its look (small, grey) matched
  // against those read -- in a black bar the band changes only with its
  // words, so most frames are found, not read (116 readings to 14 here).
  struct Seen {
    std::vector<std::uint8_t> look;
    std::string text;
  };
  std::vector<Seen> seen;
  const auto look_of = [&](CGImageRef img) {
    constexpr int kW = 96, kH = 12;
    std::vector<std::uint8_t> g(kW * kH);
    CGImageRef part = cut_of(img, band);
    if (!part) {
      return g;
    }
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceGray();
    CGContextRef ctx = CGBitmapContextCreate(g.data(), kW, kH, 8, kW, cs,
                                             kCGImageAlphaNone);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
    CGContextDrawImage(ctx, CGRectMake(0, 0, kW, kH), part);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    CGImageRelease(part);
    return g;
  };
  const auto read = [&](double t) -> Result<std::string> {
    CGImageRef img = frames.at(t);
    if (!img) {
      return std::string();
    }
    auto look = look_of(img);
    for (const auto& s : seen) {
      double d = 0;
      for (std::size_t k = 0; k < look.size(); ++k) {
        d += std::abs(static_cast<int>(look[k]) - s.look[k]);
      }
      if (d / static_cast<double>(look.size()) < 1.5) {
        CGImageRelease(img);
        return s.text;
      }
    }
    auto r = subtitle_of(img, band);
    CGImageRelease(img);
    if (r.ok()) {
      seen.push_back({std::move(look), *r});
    }
    return r;
  };
  const double last = std::max(0.0, seconds - 1.0 / fps);
  std::vector<double> at;
  std::vector<std::string> said;
  for (double t = 0; t <= last + 1e-9; t += step) {
    VALTZ_ASSIGN(std::string s, read(t));
    at.push_back(t);
    said.push_back(std::move(s));
  }
  if (at.empty()) {
    return std::vector<Subtitle>{};
  }
  // Runs of one subtitle, each change found to the frame between the two
  // readings either side of it.
  struct Run {
    double start;
    std::vector<std::string> readings;
  };
  std::vector<Run> runs{{0.0, {said[0]}}};
  for (std::size_t i = 1; i < at.size(); ++i) {
    if (same_subtitle(said[i], runs.back().readings.front())) {
      runs.back().readings.push_back(said[i]);
      continue;
    }
    auto lo = static_cast<std::int64_t>(std::lround(at[i - 1] * fps));
    auto hi = static_cast<std::int64_t>(std::lround(at[i] * fps));
    while (hi - lo > 1) {
      const std::int64_t mid = (lo + hi) / 2;
      VALTZ_ASSIGN(std::string s, read(static_cast<double>(mid) / fps));
      (same_subtitle(s, said[i - 1]) ? lo : hi) = mid;
    }
    runs.push_back({static_cast<double>(hi) / fps, {said[i]}});
  }
  std::vector<Subtitle> out;
  for (std::size_t k = 0; k < runs.size(); ++k) {
    const auto& r = runs[k];
    if (r.readings.front().empty()) {
      continue;
    }
    // Its words as read most often (the longest of those).
    std::string best;
    std::size_t most = 0;
    for (const auto& a : r.readings) {
      const auto n = static_cast<std::size_t>(std::ranges::count(
          r.readings, a));
      if (n > most || (n == most && a.size() > best.size())) {
        most = n;
        best = a;
      }
    }
    const double end = k + 1 < runs.size() ? runs[k + 1].start : seconds;
    out.push_back({r.start, end, std::move(best)});
  }
  return out;
}

Result<std::vector<std::string>>
text_in_movie(const std::filesystem::path& src, double seconds,
              std::array<double, 4> area, bool skip_subtitles)
{
  VALTZ_ASSIGN(CGImageRef whole, frame_at(src, seconds));
  CGImageRef img = cut_of(whole, area);
  CGImageRelease(whole);
  if (!img) {
    return std::vector<std::string>{};
  }
  // The subtitle band within the area (no bars: its lowest quarter).
  const auto band = subtitle_band(area);
  const double band_top =
      (band[1] - area[1]) / std::max(1e-6, area[3] - area[1]);
  VNRecognizeTextRequest* req = [[VNRecognizeTextRequest alloc] init];
  req.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
  req.usesLanguageCorrection = YES;
  if (@available(macOS 13.0, *)) {
    req.automaticallyDetectsLanguage = YES;
  }
  VNImageRequestHandler* h =
      [[VNImageRequestHandler alloc] initWithCGImage:img options:@{}];
  NSError* err = nil;
  const BOOL done = [h performRequests:@[ req ] error:&err];
  CGImageRelease(img);
  if (!done) {
    return make_error(Code::Engine,
                      std::string("could not read text: ") +
                          (err ? err.localizedDescription.UTF8String : "?"));
  }
  struct Line {
    double      top;
    std::string text;
  };
  std::vector<Line> lines;
  for (VNRecognizedTextObservation* o in req.results) {
    VNRecognizedText* best = [o topCandidates:1].firstObject;
    if (!best || best.confidence < 0.5F) {
      continue;
    }
    std::string t = best.string.UTF8String;
    if (t.size() < 2) {
      continue;
    }
    const CGRect bb = o.boundingBox;
    const double top = 1.0 - bb.origin.y - bb.size.height;
    if (skip_subtitles && top >= band_top &&
        centred({bb.origin.x, top, bb.origin.x + bb.size.width,
                 1.0 - bb.origin.y, std::string()})) {
      continue;  // a subtitle, apart
    }
    lines.push_back({top, std::move(t)});
  }
  // Once each: a line inside another kept (a sign's "OPEN" read apart
  // from its "OPEN DAILY") left out -- the longest first, then top first.
  const auto lower = [](std::string t) {
    std::ranges::transform(t, t.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return t;
  };
  std::ranges::stable_sort(lines, [](const Line& a, const Line& b) {
    return a.text.size() > b.text.size();
  });
  std::vector<Line> kept;
  for (auto& l : lines) {
    const std::string k = lower(l.text);
    const bool inside = std::ranges::any_of(kept, [&](const Line& o) {
      return lower(o.text).find(k) != std::string::npos;
    });
    if (!inside) {
      kept.push_back(std::move(l));
    }
  }
  std::ranges::sort(kept, {}, &Line::top);
  std::vector<std::string> out;
  for (auto& l : kept) {
    out.push_back(std::move(l.text));
  }
  return out;
}

}
