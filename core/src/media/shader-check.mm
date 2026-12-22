// A translated program compiled by Metal (shader-msl.h's check_msl).

#include "valtz/media/shader-msl.h"

#import <Metal/Metal.h>

#include <format>

namespace valtz::media {

namespace {

// The compiler's first error line ("program_source:12:5: error: ...").
std::string
first_line(NSError* e)
{
  std::string s = e ? e.localizedDescription.UTF8String : "";
  auto at = s.find("error:");
  if (at != std::string::npos) {
    auto start = s.rfind('\n', at);
    start = start == std::string::npos ? 0 : start + 1;
    auto end = s.find('\n', at);
    s = s.substr(start, end == std::string::npos ? std::string::npos
                                                 : end - start);
  }
  return s;
}

}  // namespace

Status
check_msl(const MslProgram& p)
{
  @autoreleasepool {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    if (!d) {
      return make_error(Code::Unsupported, "no Metal device to compile on");
    }
    MTLCompileOptions* o = [MTLCompileOptions new];
    o.languageVersion = MTLLanguageVersion3_0;
    for (const auto* st : {&p.vertex, &p.fragment}) {
      const bool v = st == &p.vertex;
      NSError* err = nil;
      NSString* src = [NSString stringWithUTF8String:st->source.c_str()];
      id<MTLLibrary> lib = src ? [d newLibraryWithSource:src options:o
                                                   error:&err] : nil;
      if (!lib) {
        return make_error(Code::InvalidArgument, std::format(
            "a shader: its {} stage did not compile in Metal: {}",
            v ? "vertex" : "fragment", first_line(err)));
      }
      NSString* entry = [NSString stringWithUTF8String:st->entry.c_str()];
      if (![lib newFunctionWithName:entry]) {
        return make_error(Code::InvalidArgument, std::format(
            "a shader: no {} function", st->entry));
      }
    }
  }
  return ok_status();
}

}  // namespace valtz::media
