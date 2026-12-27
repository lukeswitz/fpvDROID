#pragma once
#include <cstdint>

#include "chip_video.h"

namespace c5 {

class Gain {
public:
  void start(int fixed);
  void look(const uint8_t *ring, uint32_t mask, uint32_t to, ChipVideo &video);
  int now() const { return _gain; }
  int level_q4() const { return _level_q4; }

private:
  int _gain = 0, _level_q4 = 0;
  bool _fixed = false;
  int _i_q4 = 0, _q_q4 = 0, _i_set = 0, _q_set = 0;
};

}  // namespace c5
