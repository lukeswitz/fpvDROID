#import <Foundation/Foundation.h>

#include <libproc.h>

#include <string>
#include <string_view>

#include "platform/program_name.h"
#include "platform/program_name_mac.h"

namespace kp::desk {

namespace {
constexpr std::string_view kApp = ".app";

size_t app_ends(const std::string &path) {
  const size_t at = path.find(std::string(kApp) + "/");
  return at == path.npos ? at : at + kApp.size();
}
}  // namespace

std::string program_file(const std::string &path) {
  const std::string whole = path.substr(0, app_ends(path));
  return whole.substr(whole.rfind('/') + 1);
}

std::string program_path(unsigned long pid) {
  char path[PROC_PIDPATHINFO_MAXSIZE] = "";
  return proc_pidpath(static_cast<int>(pid), path, sizeof path) > 0 ? path : "";
}

std::string program_name(unsigned long pid) {
  const std::string path = program_path(pid);
  if (const size_t end = app_ends(path); end != path.npos) {
    @autoreleasepool {
      NSBundle *app = [NSBundle bundleWithPath:@(path.substr(0, end).c_str())];
      for (NSString *key in @[ @"CFBundleDisplayName", @"CFBundleName" ]) {
        NSString *name = [app objectForInfoDictionaryKey:key];
        if ([name isKindOfClass:[NSString class]] && name.UTF8String && can_be_read(name.UTF8String))
          return name.UTF8String;
      }
    }
  }
  std::string file = program_file(path);
  if (file.ends_with(kApp)) file.resize(file.size() - kApp.size());
  return can_be_read(file) ? file : "";
}

}  // namespace kp::desk
