#include "platform/adapters_mac.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <unistd.h>

#include <charconv>
#include <string_view>

#include "platform/bus.h"
#include "platform/program_name.h"

namespace kp::desk {

namespace {

std::string owner_of(io_registry_entry_t entry) {
  const CFTypeRef owner = IORegistryEntryCreateCFProperty(entry, CFSTR("UsbExclusiveOwner"), kCFAllocatorDefault, 0);
  if (!owner) return {};
  char s[256] = "";
  if (CFGetTypeID(owner) != CFStringGetTypeID() ||
      !CFStringGetCString(static_cast<CFStringRef>(owner), s, sizeof s, kCFStringEncodingUTF8))
    s[0] = 0;
  CFRelease(owner);
  return s;
}

io_service_t device_at(uint32_t location) {
  const CFMutableDictionaryRef device = IOServiceMatching("IOUSBHostDevice");
  const auto at = static_cast<int32_t>(location);
  const CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &at);
  const void *key = CFSTR("locationID"), *value = number;
  const CFDictionaryRef has = CFDictionaryCreate(kCFAllocatorDefault, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks,
                                                 &kCFTypeDictionaryValueCallBacks);
  CFDictionarySetValue(device, CFSTR(kIOPropertyMatchKey), has);
  CFRelease(has), CFRelease(number);
  return IOServiceGetMatchingService(kIOMainPortDefault, device);
}

}  // namespace

uint32_t location_of(int bus, const std::string &port) {
  uint32_t location = static_cast<uint32_t>(bus) << 24;
  const char *at = port.data(), *const end = at + port.size();
  for (int shift = 20; at < end && shift >= 0; shift -= 4) {
    unsigned number = 0;
    const auto [next, wrong] = std::from_chars(at, end, number);
    if (wrong != std::errc() || number > 15) return 0;
    location |= number << shift;
    at = next + (next < end);
  }
  return location;
}

unsigned long owner_pid(const std::string &owner) {
  constexpr std::string_view kBegins = "pid ";
  if (!owner.starts_with(kBegins)) return 0;
  unsigned long pid = 0;
  const auto [next, wrong] = std::from_chars(owner.data() + kBegins.size(), owner.data() + owner.size(), pid);
  return wrong == std::errc() && *next == ',' ? pid : 0;
}

void find_access(std::vector<Adapter> &) {}

std::string serial_path(const Adapter &a) {
  const uint32_t location = location_of(a.bus, a.port);
  const io_service_t device = location ? device_at(location) : IO_OBJECT_NULL;
  if (!device) return {};
  const CFTypeRef path = IORegistryEntrySearchCFProperty(device, kIOServicePlane, CFSTR(kIOCalloutDeviceKey),
                                                         kCFAllocatorDefault, kIORegistryIterateRecursively);
  IOObjectRelease(device);
  if (!path) return {};
  char s[256] = "";
  if (CFGetTypeID(path) != CFStringGetTypeID() ||
      !CFStringGetCString(static_cast<CFStringRef>(path), s, sizeof s, kCFStringEncodingUTF8))
    s[0] = 0;
  CFRelease(path);
  return s;
}

std::string who_has(const Adapter &a) {
  const uint32_t location = location_of(a.bus, a.port);
  const io_service_t device = location ? device_at(location) : IO_OBJECT_NULL;
  if (!device) return {};
  const auto other = [](io_registry_entry_t entry) {
    const unsigned long pid = owner_pid(owner_of(entry));
    return pid == static_cast<unsigned long>(getpid()) ? 0 : pid;
  };
  unsigned long pid = other(device);
  io_iterator_t interfaces = IO_OBJECT_NULL;
  if (!pid && IORegistryEntryGetChildIterator(device, kIOServicePlane, &interfaces) == KERN_SUCCESS) {
    while (const io_registry_entry_t i = IOIteratorNext(interfaces)) {
      if (!pid) pid = other(i);
      IOObjectRelease(i);
    }
    IOObjectRelease(interfaces);
  }
  IOObjectRelease(device);
  return pid ? program_name(pid) : "";
}

}  // namespace kp::desk
