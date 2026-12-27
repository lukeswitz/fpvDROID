// fpvDROID desktop: what platform/bus.cpp, which lists the adapters with libusb on every system, asks of each.
#pragma once
#include <string>
#include <vector>

#include "platform/platform.h"

namespace kp::desk {

// Fills in access and driver of the adapters just listed, without opening one.
void find_access(std::vector<Adapter> &adapters);

#ifdef __APPLE__
std::string serial_path(const Adapter &a);
#else
inline std::string serial_path(const Adapter &) { return {}; }
#endif

}  // namespace kp::desk
