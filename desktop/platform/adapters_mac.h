#pragma once
#include <cstdint>
#include <string>

namespace kp::desk {

uint32_t location_of(int bus, const std::string &port);
unsigned long owner_pid(const std::string &owner);

}  // namespace kp::desk
