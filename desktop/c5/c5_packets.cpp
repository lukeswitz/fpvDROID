#include "c5_packets.h"

#include <algorithm>
#include <iterator>

namespace kp::desk {

namespace wire = c5::wire;

void C5Packets::feed(const uint8_t *bytes, size_t n) {
  _held.insert(_held.end(), bytes, bytes + n);
  static constexpr uint8_t kMarks[] = {wire::kMark0, wire::kMark1};
  size_t at = 0;
  for (;;) {
    at = static_cast<size_t>(std::search(_held.begin() + static_cast<ptrdiff_t>(at), _held.end(), std::begin(kMarks),
                                         std::end(kMarks)) - _held.begin());
    const size_t left = _held.size() - at;
    if (left < wire::kHead) break;
    const uint8_t *p = _held.data() + at;
    const size_t size = p[3] | static_cast<size_t>(p[4]) << 8;
    if (size > wire::kMostPayload) {
      ++_broken;
      at += 2;
      continue;
    }
    if (left < wire::kHead + size + wire::kTail) break;
    const uint8_t *tail = p + wire::kHead + size;
    if (wire::crc(p + 2, size + 3) != (tail[0] | tail[1] << 8)) {
      ++_broken;
      at += 2;
      continue;
    }
    _sink(static_cast<wire::Type>(p[2]), p + wire::kHead, size);
    at += wire::kHead + size + wire::kTail;
  }
  if (at == _held.size() && !_held.empty() && _held.back() == wire::kMark0) --at;
  _held.erase(_held.begin(), _held.begin() + static_cast<ptrdiff_t>(at));
}

}  // namespace kp::desk
