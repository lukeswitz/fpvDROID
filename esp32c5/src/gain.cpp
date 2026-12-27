#include "gain.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "radio.h"

namespace c5 {

namespace {
constexpr int kFirst = 70, kWanted_q4 = 5 * 16;
constexpr float kSlackDb = 1.5f;
int i_of(uint8_t s) { return (static_cast<int8_t>(s) >> 4) * 2 + 1; }
int q_of(uint8_t s) { return (static_cast<int8_t>(s << 4) >> 4) * 2 + 1; }
}  // namespace

void Gain::start(int fixed) {
  _fixed = fixed >= 0;
  _gain = std::clamp(_fixed ? fixed : kFirst, radio::kLowestGain, radio::kHighestGain);
  _i_q4 = _q_q4 = _i_set = _q_set = 0;
  radio::set_gain(_gain);
}

void Gain::look(const uint8_t *ring, uint32_t mask, uint32_t to, ChipVideo &video) {
  constexpr int kLooks = 1024;
  int32_t i = 0, q = 0, power = 0;
  for (int k = 0; k < kLooks; ++k) {
    const uint8_t s = ring[(to - 8192 + k * 7) & mask];
    const int a = i_of(s), b = q_of(s);
    i += a, q += b, power += a * a + b * b;
  }
  int middle_i = i * 8 / kLooks, middle_q = q * 8 / kLooks;
  const float all = static_cast<float>(power) / kLooks / 4;
  if (video.locked()) {
    i = q = 0;
    int n = 0;
    for (int back = 2; back <= 5; ++back) {
      const uint32_t at = video.sync_start(back) + 2 * video.sync_offset();
      for (int k = 0; k < 2 * video.sync_samples(); ++k, ++n) i += i_of(ring[(at + k) & mask]), q += q_of(ring[(at + k) & mask]);
    }
    middle_i = i * 8 / n, middle_q = q * 8 / n;
  }
  _i_q4 += (middle_i - _i_q4) / (video.locked() ? 4 : 2);
  _q_q4 += (middle_q - _q_q4) / (video.locked() ? 4 : 2);
  if (std::abs(_i_q4 - _i_set) + std::abs(_q_q4 - _q_set) > 3) video.set_middle(_i_set = _i_q4, _q_set = _q_q4);

  const float middle = static_cast<float>(_i_q4 * _i_q4 + _q_q4 * _q_q4) / 256;
  const float level = std::sqrt(std::max(all - middle, 0.25f));
  _level_q4 = static_cast<int>(level * 16);
  if (_fixed) return;
  const float off = 20 * std::log10(kWanted_q4 / 16.f / level);
  if (std::fabs(off) < kSlackDb) return;
  const float most = video.locked() ? 1 : 8;
  const int step = static_cast<int>(std::lround(std::clamp(off * 0.7f, -most, most)));
  const int gain = std::clamp(_gain + step, radio::kLowestGain, radio::kHighestGain);
  if (gain != _gain) radio::set_gain(_gain = gain);
}

}  // namespace c5
