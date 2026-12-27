#pragma once
#include <cstdint>

namespace c5 {

struct RowCode {
  static constexpr int kSteps[8] = {1, 5, 11, 20, 33, 51, 77, 115};

  constexpr RowCode() : code{} {
    for (int d = -255; d <= 255; ++d) {
      const int size = d < 0 ? -d : d;
      int best = 0;
      for (int k = 1; k < 8; ++k)
        if (distance(size, kSteps[k]) < distance(size, kSteps[best])) best = k;
      code[d + 255] = static_cast<uint8_t>(best | (d < 0 ? 8 : 0));
    }
  }
  static constexpr int distance(int a, int b) { return a < b ? b - a : a - b; }
  static constexpr int next(int before, int nibble) {
    const int step = kSteps[nibble & 7], v = nibble & 8 ? before - step : before + step;
    return v < 0 ? 0 : v > 255 ? 255 : v;
  }

  uint8_t code[511];
};
inline constexpr RowCode kRowCode{};

inline void encode_row(const uint8_t *px, int width, uint8_t *out) {
  int before = px[0];
  *out++ = px[0];
  for (int x = 1; x < width; x += 2) {
    const int a = kRowCode.code[px[x] - before + 255];
    before = RowCode::next(before, a);
    int b = 0;
    if (x + 1 < width) {
      b = kRowCode.code[px[x + 1] - before + 255];
      before = RowCode::next(before, b);
    }
    *out++ = static_cast<uint8_t>(a | b << 4);
  }
}

inline void decode_row(const uint8_t *in, int width, uint8_t *px) {
  int v = px[0] = *in++;
  for (int x = 1; x < width; x += 2, ++in) {
    px[x] = static_cast<uint8_t>(v = RowCode::next(v, *in & 15));
    if (x + 1 < width) px[x + 1] = static_cast<uint8_t>(v = RowCode::next(v, *in >> 4));
  }
}

}  // namespace c5
