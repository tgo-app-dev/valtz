// How Valtz's SONIC LOGO was made (core/resources/valtz-sonic-logo.m4a,
// DESIGN §10a Insert Valtz Mark). Not part of the build: run by hand to
// make another.
//
// A7(no3) for two seconds, D/A for two, on a concert grand: six
// recordings of Alexander Holm's Salamander Grand Piano V3 (CC BY 3.0,
// 3rd-party/salamander-grand-piano), each note the one recorded nearest
// its velocity and pitch. A directory holds them as 48 kHz stereo 32-bit
// float, as ffmpeg writes them:
//
//   ffmpeg -i 'A3v11.flac' -t 6 -ar 48000 -ac 2 -f f32le A3v11.raw
//   (D#4v9 -> Ds4v9.raw, F#4v10 -> Fs4v10.raw, ...)
//   clang++ -std=c++20 -O2 -Icore/include -I3rd-party \
//     tools/valtz-mark/sonic-logo.mm <build>/core/libvaltz_core.a \
//     -framework Foundation -framework Metal -framework Accelerate \
//     -Wl,-dead_strip -o sonic-logo
//   ./sonic-logo <dir> logo.f32
//   ffmpeg -f f32le -ar 48000 -ac 2 -i logo.f32 -c:a pcm_s24le logo.wav
//   afconvert -f m4af -d aac@48000 -b 192000 -s 0 -q 127 logo.wav logo.m4a

#include "valtz/media/reverb.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

constexpr int kRate = 48000;
constexpr std::size_t kFrames = kRate * 4;
constexpr double kSecond = 2.0;    // the second chord
constexpr double kPedalUp = 1.94;  // the first one's pedal, just before it
constexpr double kFade = 2.6;      // from here to the end

std::vector<float>
read(const std::string& path)
{
  std::vector<float> v;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) {
    std::fprintf(stderr, "cannot read %s\n", path.c_str());
    std::exit(1);
  }
  std::fseek(f, 0, SEEK_END);
  v.resize(static_cast<std::size_t>(std::ftell(f)) / sizeof(float));
  std::rewind(f);
  if (std::fread(v.data(), sizeof(float), v.size(), f) != v.size()) {
    std::exit(1);
  }
  std::fclose(f);
  return v;
}

// One note: a recording played `semis` away, struck at `at`, at its
// velocity's level (the instrument's own 73% velocity tracking), damped
// from `damp` on (0: the pedal holds it).
void
strike(std::vector<float>& out, const std::string& file, double semis,
       double at, int velocity, double damp)
{
  const std::vector<float> s = read(file);
  const std::size_t n = s.size() / 2;
  float peak = 0;
  for (float x : s) {
    peak = std::max(peak, std::fabs(x));
  }
  std::size_t on = 0;
  while (on < n && std::max(std::fabs(s[2 * on]), std::fabs(s[2 * on + 1])) <
                       peak * 0.02f) {
    ++on;
  }
  on -= std::min<std::size_t>(on, 48);  // a millisecond before the strike
  const double gain = std::pow(velocity / 127.0, 2 * 0.73);
  const double step = std::pow(2.0, semis / 12);
  const auto start = static_cast<std::size_t>(std::lround(at * kRate));
  for (std::size_t i = start; i < kFrames; ++i) {
    const double p = on + (i - start) * step;
    const auto k = static_cast<std::size_t>(p);
    if (k + 2 >= n) {
      break;
    }
    const double w = p - k, t = double(i) / kRate;
    double e = gain * std::min(1.0, (i - start) / 24.0);
    if (damp > 0 && t > damp) {
      e *= std::exp(-(t - damp) / 0.085);
    }
    for (int c = 0; c < 2; ++c) {
      out[2 * i + c] += e * ((1 - w) * s[2 * k + c] + w * s[2 * k + 2 + c]);
    }
  }
}

// A peaking filter from `lo` to `hi` Hz.
void
peak_eq(std::vector<float>& o, double lo, double hi, double db)
{
  const double f = std::sqrt(lo * hi), q = f / (hi - lo);
  const double a = std::pow(10, db / 40), w = 2 * M_PI * f / kRate;
  const double al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al / a;
  const double b0 = (1 + al * a) / a0, b1 = -2 * c / a0;
  const double b2 = (1 - al * a) / a0, a2 = (1 - al / a) / a0;
  for (int ch = 0; ch < 2; ++ch) {
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (std::size_t i = 0; i < kFrames; ++i) {
      const double x = o[2 * i + ch];
      const double y = b0 * x + b1 * x1 + b2 * x2 - b1 * y1 - a2 * y2;
      x2 = x1;
      x1 = x;
      y2 = y1;
      y1 = y;
      o[2 * i + ch] = static_cast<float>(y);
    }
  }
}

}  // namespace

int
main(int argc, char** argv)
{
  using namespace valtz::media;
  if (argc != 3) {
    std::fprintf(stderr, "usage: sonic-logo <recordings> <out.f32>\n");
    return 1;
  }
  const std::string d = std::string(argv[1]) + "/";
  std::vector<float> o(kFrames * 2);
  // A3 68, E4 55, G4 62 and A3 60, D4 67, F#4 75, each chord's average
  // then 75 and 55; rolled 12 ms a note.
  strike(o, d + "A3v11.raw", 0, 0, 83, kPedalUp);
  strike(o, d + "Ds4v9.raw", 1, 0.012, 67, kPedalUp);
  strike(o, d + "Fs4v10.raw", 1, 0.024, 75, kPedalUp);
  strike(o, d + "A3v6.raw", 0, kSecond, 49, 0);
  strike(o, d + "Ds4v7.raw", -1, kSecond + 0.012, 55, 0);
  strike(o, d + "Fs4v8.raw", 0, kSecond + 0.024, 61, 0);
  peak_eq(o, 120, 250, 2);
  peak_eq(o, 2000, 4000, -1);
  // A small hall: 1.2 s, 20 ms before it answers, 15% of what is heard.
  const ReverbVoice hall{1.2, 0.5, 0.02};
  std::vector<float> send(kFrames);
  for (std::size_t i = 0; i < kFrames; ++i) {
    send[i] = (o[2 * i] + o[2 * i + 1]) / 2;
  }
  const auto wet = convolve_reverb(
      send.data(), kFrames,
      {{reverb_impulse(hall, 0.35, 0, kRate),
        reverb_impulse(hall, 0.35, 1, kRate)}},
      {{}}, kFrames);
  if (!wet.ok()) {
    return 1;
  }
  float peak = 0;
  for (std::size_t i = 0; i < kFrames; ++i) {
    const double t = double(i) / kRate, end = double(kFrames) / kRate;
    const double x = std::max(0.0, (t - kFade) / (end - kFade));
    const double g = std::pow(std::cos(x * M_PI / 2), 2);
    for (int c = 0; c < 2; ++c) {
      float& v = o[2 * i + c];
      v = static_cast<float>((0.85f * v + 0.15f * (*wet)[c][i]) * g);
      peak = std::max(peak, std::fabs(v));
    }
  }
  for (float& v : o) {
    v *= 0.708f / peak;  // -3 dBFS
  }
  std::FILE* f = std::fopen(argv[2], "wb");
  if (!f) {
    return 1;
  }
  std::fwrite(o.data(), sizeof(float), o.size(), f);
  return std::fclose(f) == 0 ? 0 : 1;
}
