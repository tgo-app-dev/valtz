// The Valtz mark as media (media/valtz-mark.h): its sonic logo
// a recording compiled in, its pictures drawn by tools/valtz-mark.

#include "valtz/media/valtz-mark.h"

#include "valtz/base/version.h"
#include "valtz/media/movie.h"
#include "valtz/media/sound.h"

#include <AudioToolbox/AudioToolbox.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

extern char** environ;

// THE SONIC LOGO, an AAC file compiled in whole (core/resources).
__asm__(
    ".section __TEXT,__const\n"
    ".globl _valtz_sonic_logo\n"
    ".globl _valtz_sonic_logo_end\n"
    ".p2align 3\n"
    "_valtz_sonic_logo:\n"
    ".incbin \"" VALTZ_SONIC_LOGO "\"\n"
    "_valtz_sonic_logo_end:\n"
    ".byte 0\n"
    ".text\n");
extern "C" const char valtz_sonic_logo[];
extern "C" const char valtz_sonic_logo_end[];

namespace valtz::media {

namespace fs = std::filesystem;

namespace {

fs::path
executable_dir()
{
  char buf[PATH_MAX];
  std::uint32_t n = sizeof(buf);
  if (_NSGetExecutablePath(buf, &n) != 0) {
    return {};
  }
  std::error_code ec;
  fs::path p = fs::canonical(buf, ec);
  return ec ? fs::path(buf).parent_path() : p.parent_path();
}

}  // namespace

Status
write_sonic_logo(const fs::path& wav)
{
  // The AAC read where it lies in the executable.
  const auto read = [](void*, SInt64 at, UInt32 want, void* to,
                       UInt32* got) -> OSStatus {
    const SInt64 size = valtz_sonic_logo_end - valtz_sonic_logo;
    *got = at < 0 || at >= size
               ? 0
               : static_cast<UInt32>(std::min<SInt64>(want, size - at));
    std::memcpy(to, valtz_sonic_logo + (at < 0 ? 0 : at), *got);
    return noErr;
  };
  const auto size = [](void*) -> SInt64 {
    return valtz_sonic_logo_end - valtz_sonic_logo;
  };
  constexpr int kRate = 48000;
  constexpr auto kFrames = static_cast<std::size_t>(kMarkSeconds * kRate);
  AudioFileID file = nullptr;
  ExtAudioFileRef ext = nullptr;
  char unused = 0;  // (the callbacks' own: they need none)
  OSStatus e = AudioFileOpenWithCallbacks(&unused, read, nullptr, size,
                                          nullptr, kAudioFileM4AType, &file);
  if (e == noErr) {
    e = ExtAudioFileWrapAudioFileID(file, false, &ext);
  }
  AudioStreamBasicDescription d{};
  d.mSampleRate = kRate;
  d.mFormatID = kAudioFormatLinearPCM;
  d.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  d.mChannelsPerFrame = 2;
  d.mBitsPerChannel = 32;
  d.mFramesPerPacket = 1;
  d.mBytesPerFrame = d.mBytesPerPacket = 2 * sizeof(float);
  if (e == noErr) {
    e = ExtAudioFileSetProperty(ext, kExtAudioFileProperty_ClientDataFormat,
                                sizeof(d), &d);
  }
  std::vector<float> s(kFrames * 2);
  std::size_t done = 0;
  while (e == noErr && done < kFrames) {
    UInt32 n = static_cast<UInt32>(kFrames - done);
    AudioBufferList b{};
    b.mNumberBuffers = 1;
    b.mBuffers[0].mNumberChannels = 2;
    b.mBuffers[0].mDataByteSize = n * d.mBytesPerFrame;
    b.mBuffers[0].mData = s.data() + 2 * done;
    e = ExtAudioFileRead(ext, &n, &b);
    if (n == 0) {
      break;
    }
    done += n;
  }
  if (ext) {
    ExtAudioFileDispose(ext);
  }
  if (file) {
    AudioFileClose(file);
  }
  if (e != noErr || done != kFrames) {
    return make_error(Code::Internal, std::format(
        "the sonic logo could not be decoded (error {}, {} frames)",
        static_cast<int>(e), done));
  }
  FloatWav w;
  VALTZ_TRY(w.open(wav, 2, kRate));
  VALTZ_TRY(w.append_interleaved(s.data(), kFrames));
  return w.close();
}

fs::path
valtz_mark_helper()
{
  if (const char* env = std::getenv("VALTZ_MARK_HELPER"); env && *env) {
    return env;
  }
  std::vector<fs::path> c;
  if (fs::path dir = executable_dir(); !dir.empty()) {
    c.push_back(dir / "valtz-mark");
    c.push_back(dir / ".." / "Helpers" / "valtz-mark");
  }
#ifdef VALTZ_MARK_HELPER_BUILD_PATH
  c.push_back(VALTZ_MARK_HELPER_BUILD_PATH);
#endif
  for (const auto& p : c) {
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) {
      fs::path q = fs::canonical(p, ec);
      return ec ? p : q;
    }
  }
  return {};
}

Status
render_valtz_mark(const MarkRender& r)
{
  const fs::path helper = valtz_mark_helper();
  if (helper.empty()) {
    return make_error(Code::Unsupported,
                      "the mark's renderer (valtz-mark) is not installed "
                      "with this Valtz");
  }
  if (r.width < 16 || r.height < 16 || r.width > 8192 || r.height > 8192) {
    return make_error(Code::InvalidArgument, std::format(
        "the mark is drawn at 16 to 8192 pixels a side, not {} x {}",
        r.width, r.height));
  }
  std::error_code ec;
  fs::create_directories(r.out.parent_path(), ec);
  // A clip is drawn silent beside its file, then joined to its sound.
  const bool join = r.frames > 0 && !r.sound.empty();
  const fs::path drawn =
      join ? fs::path(r.out.string() + ".video.mov") : r.out;
  std::vector<std::string> args = {
      helper.string(),
      "--width",   std::to_string(r.width),
      "--height",  std::to_string(r.height),
      "--frames",  std::to_string(r.frames),
      "--fps-num", std::to_string(r.fps.num),
      "--fps-den", std::to_string(r.fps.den),
      "--out",     drawn.string(),
  };
  std::vector<char*> argv;
  for (auto& a : args) {
    argv.push_back(a.data());
  }
  argv.push_back(nullptr);
  pid_t pid = 0;
  if (const int e = posix_spawn(&pid, args[0].c_str(), nullptr, nullptr,
                                argv.data(), environ);
      e != 0) {
    return make_error(Code::Io, std::format(
        "cannot start the mark's renderer ({}): error {}", args[0], e));
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
      !fs::is_regular_file(drawn, ec)) {
    fs::remove(drawn, ec);
    return make_error(Code::Internal, std::format(
        "the mark's renderer failed (status {})", status));
  }
  if (!join) {
    return ok_status();
  }
  const Status st = add_soundtrack(drawn, r.sound, r.out, 0, 0,
                                   SoundCodec::Pcm, software_stamp(""));
  fs::remove(drawn, ec);
  return st;
}

}  // namespace valtz::media
