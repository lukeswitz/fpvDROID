#include "c5_picture.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "row_code.h"

namespace kp::desk {

namespace wire = c5::wire;

namespace {
constexpr int kNtscLines = 484, kPalLines = 576, kMoved = 20;
}

C5Picture::C5Picture(FrameSink sink, PictureKeeper keep) : _sink(std::move(sink)), _keep(std::move(keep)) {}

void C5Picture::start_again() {
  _field = -1;
  _ready = _drawn = _posted = 0;
}

void C5Picture::take(int row, const uint8_t *coded) {
  Row now;
  c5::decode_row(coded, kW, now.data());
  Row &before = _seen[static_cast<size_t>(row)], &moved = _moved[static_cast<size_t>(row)];
  for (size_t x = 0; x < kW; ++x) moved[x] = std::abs(now[x] - before[x]) > kMoved;
  before = now;
  _shown[static_cast<size_t>(row)] = now;
}

void C5Picture::fill_between(int row) {
  const auto r = static_cast<size_t>(row);
  const Row &old = _seen[r];
  Row &out = _shown[r];
  const size_t above = row > 0 ? r - 1 : r + 1, below = row + 1 < kH ? r + 1 : r - 1;
  for (size_t x = 0; x < kW; ++x) {
    const size_t a = x > 0 ? x - 1 : 0, b = std::min<size_t>(x + 1, kW - 1);
    const bool moved = _moved[above][a] | _moved[above][x] | _moved[above][b] | _moved[below][a] | _moved[below][x] |
                       _moved[below][b];
    out[x] = moved ? static_cast<uint8_t>((_seen[above][x] + _seen[below][x] + 1) / 2) : old[x];
  }
}

void C5Picture::draw_to(int rows_ready, double now_s) {
  uint8_t *const px = _hand.now->data();
  int y = _drawn;
  for (; y < _height; ++y) {
    const int at = std::clamp((2 * y + 1) * kH * 128 / _height - 128, 0, (kH - 1) * 256);
    const int top = at >> 8, low = std::min(top + 1, kH - 1), part = at & 255;
    if (low >= rows_ready) break;
    const Row &a = _shown[static_cast<size_t>(top)], &b = _shown[static_cast<size_t>(low)];
    uint8_t *out = px + static_cast<size_t>(y) * kOutWidth * 4;
    int left = a[0] * (256 - part) + b[0] * part;
    for (size_t x = 0; x < kW; ++x) {
      const size_t next = std::min<size_t>(x + 1, kW - 1);
      const int here = a[x] * (256 - part) + b[x] * part, right = a[next] * (256 - part) + b[next] * part;
      for (const int v : {(left + 2 * here) / 3, here, (right + 2 * here) / 3}) {
        const auto grey = static_cast<uint8_t>((v + 128) >> 8);
        *out++ = grey, *out++ = grey, *out++ = grey, *out++ = 0xff;
      }
      left = here;
    }
  }
  _drawn = y;
  const bool whole = _drawn == _height;
  if (_drawn == _posted || !(_strips || whole)) return;
  const Frame f{.data = px, .width = kOutWidth, .height = _height, .y0 = _posted, .y1 = _drawn,
                .times = {_began_s, now_s}, .rest = _hand.rest()};
  _sink(f);
  _posted = _drawn;
  _began_s = now_s;
  if (!whole) return;
  _hand.finished();
  const Frame done{.data = px, .width = kOutWidth, .height = _height, .y0 = 0, .y1 = _height, .times = {now_s, now_s}};
  if (_keep) _hand.offer(_keep, done);
  ++_fields;
}

void C5Picture::finish(double now_s) {
  if (_field < 0 || _ready >= kH || !_hand.now) return;
  for (int r = _ready; r < kH; ++r) _shown[static_cast<size_t>(r)] = _seen[static_cast<size_t>(r)];
  _ready = kH;
  draw_to(kH, now_s);
}

void C5Picture::rows(const wire::Rows &head, const uint8_t *coded, double now_s) {
  const int last = head.first + (head.count - 1) * wire::kRowsApart;
  if (head.count == 0 || head.count > wire::kRowsTogether || last >= kH) return;
  if (head.field != _field) {
    finish(now_s);
    const int height = head.flags & wire::kPal ? kPalLines : kNtscLines;
    if (height != _height) {
      _height = height;
      _hand = {};
      _hand.now = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(height) * kOutWidth * 4);
      _seen = _moved = _shown = {};
    }
    _field = head.field;
    _ready = _drawn = _posted = 0;
    _began_s = now_s;
  }
  if (head.first < _ready) return;
  for (int k = 0; k < head.count; ++k) take(head.first + k * wire::kRowsApart, coded + k * wire::kRowBytes);
  for (int r = _ready; r < last; ++r) {
    const auto at = static_cast<size_t>(r);
    if (r + 1 < head.first) _shown[at] = _seen[at];
    else if ((r - head.first) % wire::kRowsApart != 0) fill_between(r);
  }
  _ready = last + 1;
  if (_ready == kH - 1) {
    fill_between(kH - 1);
    _ready = kH;
  }
  draw_to(_ready, now_s);
}

}  // namespace kp::desk
