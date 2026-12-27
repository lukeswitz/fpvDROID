#pragma once
#include <cstdint>

namespace c5::radio {

inline constexpr int kLowestGain = 20, kHighestGain = 84;

bool start();
bool tune(int mhz);
void set_gain(int gain);

}  // namespace c5::radio
