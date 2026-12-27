#pragma once
#include <cstdint>

#include "shared/wire.h"

namespace c5 {

class Picture {
public:
  void row(int row, const uint8_t *pixels, bool pal);
  void field(bool whole);
  void restart() { _held = 0; }
  uint32_t fields() const { return _fields; }
  uint32_t rows_left_out() const { return _left_out; }

private:
  void flush();

  uint8_t _payload[sizeof(wire::Rows) + wire::kRowsTogether * wire::kRowBytes];
  int _held = 0, _first = 0;
  uint8_t _number = 0;
  uint32_t _fields = 0, _left_out = 0;
};

}  // namespace c5
