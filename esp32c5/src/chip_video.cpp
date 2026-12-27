#include "chip_video.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

#include "fast.h"

namespace c5 {

namespace {
constexpr int kEighth = 512, kRatios = 128;

struct Eighth {
  int16_t turn_q12[kRatios + 1];
  Eighth() {
    for (int k = 0; k <= kRatios; ++k)
      turn_q12[k] = static_cast<int16_t>(std::lround(std::atan(k / static_cast<float>(kRatios)) * 4096 / 6.2831853f));
  }
};
const Eighth kArc;

int turn_q12(int y, int x) {
  const int ax = std::abs(x), ay = std::abs(y);
  if (ax == 0 && ay == 0) return 0;
  const int up = ay <= ax ? kArc.turn_q12[(ay * kRatios + ax / 2) / ax]
                          : 2 * kEighth - kArc.turn_q12[(ax * kRatios + ay / 2) / ay];
  const int half = x < 0 ? 4 * kEighth - up : up;
  return y < 0 ? -half : half;
}
}  // namespace

ChipVideo::ChipVideo(uint32_t rate_hz, int step, int width, int height, Row row, Field field, void *who)
    : _rate(rate_hz / static_cast<uint32_t>(step)), _step(step), _w(width), _h(height), _row(row), _field(field),
      _who(who), _nominal(static_cast<int32_t>(static_cast<int64_t>(_rate) * 256 * 63778 / 1000000000)),
      _period(_nominal) {
  set_middle(0, 0);
}

C5_FAST void ChipVideo::set_middle(int i_q4, int q_q4) {
  for (int b = 0; b < 256; ++b) {
    const int x = (static_cast<int8_t>(b) >> 4) * 16 + 8 - i_q4, y = (static_cast<int8_t>(b << 4) >> 4) * 16 + 8 - q_q4;
    _phase[b] = static_cast<int8_t>((turn_q12(y, x) + 8) >> 4);
  }
}

void ChipVideo::lose() {
  _have = false;
  _good = 0;
  if (_draws) _field(_who, false);
  _draws = false;
}

void ChipVideo::start_again() {
  lose();
  _sign = 1;
}

int ChipVideo::sync_snr_q4() const {
  const int depth = _blank - _tip;
  if (!locked() || depth <= 0) return 0;
  return static_cast<int>(320 * std::log10(depth * 16.f / std::max<int32_t>(_noise_q4, 1)));
}

C5_FAST int ChipVideo::sum(uint32_t at, int n) {
  const uint32_t step = bytes(1), all = bytes(n), first = at & _mask;
  int32_t s = 0;
  if (first + all <= _mask) {
    const uint8_t *p = _ring + first, *const end = p + all;
    int32_t before = _phase[*p];
    while (p != end) {
      p += step;
      const int32_t now = _phase[*p];
      s += static_cast<int8_t>(now - before);
      before = now;
    }
  } else {
    int32_t before = _phase[_ring[first]];
    for (int k = 0; k < n; ++k) {
      at += step;
      const int32_t now = _phase[_ring[at & _mask]];
      s += static_cast<int8_t>(now - before);
      before = now;
    }
  }
  return _sign > 0 ? s : -s;
}

bool ChipVideo::acquire(uint32_t &from, uint32_t to) {
  constexpr int kBox = 8;
  const int line = _nominal >> 8, hop = us10(5);
  if (static_cast<int32_t>(to - from) < static_cast<int32_t>(bytes(line * 2 + hop * kBox))) return false;
  int32_t part[kBox] = {}, box = 0, least = INT32_MAX;
  uint32_t where = from;
  for (int k = 0; k < line * 5 / 4 / hop; ++k) {
    const uint32_t at = from + bytes(k * hop);
    const int32_t s = sum(at, hop);
    box += s - part[k % kBox];
    part[k % kBox] = s;
    if (k >= kBox - 1 && box < least) {
      least = box;
      where = at + bytes(hop) - bytes(kBox * hop);
    }
  }
  _tip = mean(where + bytes(us10(10)), us10(20));
  _blank = mean(where + bytes(us10(56)), us10(30));
  if (_blank - _tip < 40) {
    _sign = static_cast<int8_t>(-_sign);
    from += bytes(line * 3);
    return true;
  }
  _noise_q4 = 0;
  _period = _nominal;
  _edge = from = where;
  _frac = _line = _good = 0;
  _draws = _broad = false;
  _have = true;
  return true;
}

C5_FAST void ChipVideo::draw(uint32_t edge, int row) {
  const int32_t depth = _blank - _tip;
  if (depth <= 0) return;
  const int start = us10(96), span = us10(520);
  const int window = _pal ? us10(3) - 1 : us10(3);
  const int n = std::min<int>(span + window, std::size(_along) - 1);
  const uint32_t step = bytes(1), mask = _mask;
  uint32_t at = (edge + bytes(start - window / 2)) & mask;
  int32_t s = 0, before = _phase[_ring[at]];
  int32_t *out = _along, *const end = _along + n;
  *out = 0;
  while (out != end) {
    const int run = std::min<int>(static_cast<int>(end - out), static_cast<int>((mask - at) / step));
    const uint8_t *p = _ring + at;
    int32_t *const stop = out + run;
    while (out != stop) {
      p += step;
      const int32_t now = _phase[*p];
      s += static_cast<int8_t>(now - before);
      before = now;
      *++out = s;
    }
    at += static_cast<uint32_t>(run) * step;
    if (out == end) break;
    at = (at + step) & mask;
    const int32_t now = _phase[_ring[at]];
    s += static_cast<int8_t>(now - before);
    before = now;
    *++out = s;
  }
  const int32_t white_depths_q8 = _pal ? 256 * 7 / 3 : 256 * 5 / 2;
  const int32_t gain = _sign * (255 * 16 * 256) / (depth * window) * 1024 / white_depths_q8, black = _sign * _blank * window / 16;
  const int32_t each = (span << 8) / _w;
  int32_t x8 = 0;
  for (int x = 0; x < _w; ++x, x8 += each) {
    const int a = x8 >> 8;
    const int32_t v = ((_along[a + window] - _along[a] - black) * gain) >> 10;
    _pixels[x] = static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
  }
  _row(_who, row, _pixels, _w);
}

C5_FAST void ChipVideo::line(uint32_t edge) {
  const int middle = (_tip + _blank) / 2;
  const bool may_be_broad = _broad || !locked() || _line < 12 || _line > 240;
  const bool first = may_be_broad && mean(edge + bytes(us10(140)), us10(20)) < middle;
  const bool second = may_be_broad && mean(edge + bytes(us10(420)), us10(20)) < middle;
  if (first || second) {
    if (!_broad && _line > 200) {
      _pal = pal_by(_line);
      next_field(first ? 0 : 1);
    }
    _broad = true;
    ++_line;
    return;
  }
  if (_line > 8) _broad = false;
  ++_line;
  const int field_lines = _pal ? 312 : 262;
  if (_draws && _line > field_lines + kFieldLate) {
    const int line = _line - field_lines;
    _pal = _period > _nominal;
    next_field(_odd ? 0 : 1);
    _line = line;
  }

  const int32_t tip = mean(edge + bytes(us10(16)), us10(16)), blank = mean(edge + bytes(us10(60)), us10(17));
  const int32_t depth = _blank - _tip;
  if (depth > 0 && blank - tip > depth / 2 && blank - tip < depth * 2) {
    if (_good < kBest) ++_good;
    _noise_q4 += (std::abs(tip - _tip) * 16 - _noise_q4) / 32;
    _tip += (tip - _tip) / 8;
    _blank += (blank - _blank) / 8;
    const int half = us10(12);
    const int32_t most = us10(4) << 8;
    const int32_t late = std::clamp<int32_t>(
        (mean(edge - bytes(half), 2 * half) - (_tip + _blank) / 2) * 2 * half * 256 / depth, -most, most);
    _frac += late / (locked() ? 6 : 2);
    _period = std::clamp(_period + late / (locked() ? 256 : 32), _nominal - _nominal / 100, _nominal + _nominal / 100);
  } else if ((_good -= 4) < kLost) {
    return lose();
  }
  if (_draws && _next < _h) {
    const int top = _pal ? 20 : 17, lines = _pal ? 288 : 240;
    while (_next + 2 < _h && _line - 1 >= top + (_next + 2) * lines / _h) _next += 2;
    if (_line - 1 >= top + _next * lines / _h) {
      draw(edge, _next);
      _next += 2;
    }
  }
}

bool ChipVideo::pal_by(int lines) const {
  if (std::abs(lines - 262) < kFieldLate) return false;
  if (std::abs(lines - 312) < kFieldLate) return true;
  return _period > _nominal;
}

C5_FAST void ChipVideo::next_field(int first_row) {
  if (_draws) _field(_who, _next >= _h && locked());
  _draws = locked();
  _odd = first_row == 1;
  _next = first_row;
  _line = 0;
}

C5_FAST void ChipVideo::next_line() {
  _frac += _period;
  _edge += bytes(_frac >> 8);
  _frac &= 255;
}

uint32_t ChipVideo::skip(uint32_t to) {
  if (!_have) return to;
  while (static_cast<int32_t>(to - _edge) > static_cast<int32_t>(bytes((_period >> 8) + 1))) {
    next_line();
    ++_line;
  }
  return _edge;
}

C5_FAST uint32_t ChipVideo::run(const uint8_t *ring, uint32_t mask, uint32_t from, uint32_t to) {
  _ring = ring;
  _mask = mask;
  const uint32_t whole = bytes((_nominal >> 8) + us10(40)), kept = bytes(us10(20));
  for (;;) {
    if (!_have) {
      if (!acquire(from, to)) return from;
      continue;
    }
    if (static_cast<int32_t>(to - _edge) < static_cast<int32_t>(whole)) return _edge - kept;
    line(_edge);
    next_line();
    from = _edge;
  }
}

}  // namespace c5
