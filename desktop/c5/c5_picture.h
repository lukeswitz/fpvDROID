#pragma once
#include <array>
#include <atomic>
#include <cstdint>

#include "dsp/video.h"
#include "wire.h"

namespace kp::desk {

class C5Picture {
public:
  C5Picture(FrameSink sink, PictureKeeper keep);

  void set_strips(bool on) { _strips = on; }
  void rows(const c5::wire::Rows &head, const uint8_t *coded, double now_s);
  void start_again();
  uint64_t fields() const { return _fields; }

private:
  static constexpr int kW = c5::wire::kWidth, kH = c5::wire::kHeight, kOutWidth = 720;
  using Row = std::array<uint8_t, kW>;

  void take(int row, const uint8_t *coded);
  void fill_between(int row);
  void draw_to(int rows_ready, double now_s);
  void finish(double now_s);

  const FrameSink _sink;
  const PictureKeeper _keep;
  std::atomic<bool> _strips{true};
  std::array<Row, kH> _seen{}, _moved{}, _shown{};
  PictureInHand _hand;
  int _height = 0, _field = -1, _ready = 0, _drawn = 0, _posted = 0;
  double _began_s = 0;
  std::atomic<uint64_t> _fields{0};
};

}  // namespace kp::desk
