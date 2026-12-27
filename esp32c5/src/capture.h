#pragma once
#include <cstdint>

namespace c5::capture {

inline constexpr uint32_t kRing = 32768, kRateHz = 40000000;

bool start();
const uint8_t *ring();
uint32_t position();
uint32_t blocks();

}  // namespace c5::capture
