#pragma once
#include <cstdint>

namespace c5 {

class ChipVideo {
public:
  static constexpr int kMostWidth = 320;
  using Row = void (*)(void *who, int row, const uint8_t *pixels, int width);
  using Field = void (*)(void *who, bool whole);

  ChipVideo(uint32_t rate_hz, int step, int width, int height, Row row, Field field, void *who);

  uint32_t run(const uint8_t *ring, uint32_t mask, uint32_t from, uint32_t to);
  void set_middle(int i_q4, int q_q4);
  void start_again();
  uint32_t skip(uint32_t to);

  bool locked() const { return _good >= kLocked; }
  bool pal() const { return _pal; }
  double line_us() const { return _period * 1e6 / 256 / _rate; }
  int tip() const { return _tip; }
  int blank() const { return _blank; }
  uint32_t sync_start(int lines_ago) const {
    return _edge - bytes(static_cast<int>(static_cast<int64_t>(_period) * lines_ago >> 8));
  }
  int sync_samples() const { return us10(24); }
  int sync_offset() const { return us10(12); }
  int sync_snr_q4() const;

private:
  static constexpr int kLocked = 24, kLost = -40, kBest = 64, kFieldLate = 6;

  int sum(uint32_t at, int n);
  int mean(uint32_t at, int n) { return sum(at, n) * 16 / n; }
  int us10(int tenths) const { return static_cast<int>(static_cast<int64_t>(_rate) * tenths / 10000000); }
  uint32_t bytes(int samples) const { return static_cast<uint32_t>(samples) * static_cast<uint32_t>(_step); }
  bool acquire(uint32_t &from, uint32_t to);
  void line(uint32_t edge);
  void draw(uint32_t edge, int row);
  void lose();
  void next_line();
  void next_field(int first_row);
  bool pal_by(int lines) const;

  int8_t _phase[256];
  const uint8_t *_ring = nullptr;
  uint32_t _mask = 0;
  const uint32_t _rate;
  const int _step, _w, _h;
  const Row _row;
  const Field _field;
  void *const _who;
  const int32_t _nominal;
  uint8_t _pixels[kMostWidth];
  int32_t _along[1200];

  bool _have = false, _pal = false, _draws = false, _broad = false, _odd = false;
  int8_t _sign = 1;
  int _good = 0;
  uint32_t _edge = 0;
  int32_t _frac = 0, _period;
  int32_t _tip = 0, _blank = 0, _noise_q4 = 0;
  int _line = 0, _next = 0;
};

}  // namespace c5
