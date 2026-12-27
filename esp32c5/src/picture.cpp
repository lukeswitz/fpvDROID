#include "picture.h"

#include <esp_attr.h>

#include "row_code.h"
#include "usb_link.h"

namespace c5 {

IRAM_ATTR void Picture::row(int row, const uint8_t *pixels, bool pal) {
  if (_held > 0 && row != _first + _held * wire::kRowsApart) flush();
  if (_held == 0) {
    _first = row;
    const wire::Rows head{_number, static_cast<uint8_t>(row), 0, pal ? wire::kPal : uint8_t{0}};
    memcpy(_payload, &head, sizeof head);
  }
  encode_row(pixels, wire::kWidth, _payload + sizeof(wire::Rows) + _held * wire::kRowBytes);
  if (++_held == wire::kRowsTogether) flush();
}

IRAM_ATTR void Picture::flush() {
  if (_held == 0) return;
  reinterpret_cast<wire::Rows *>(_payload)->count = static_cast<uint8_t>(_held);
  if (!usb::send(wire::Type::Rows, _payload, sizeof(wire::Rows) + _held * wire::kRowBytes)) _left_out += _held;
  _held = 0;
}

IRAM_ATTR void Picture::field(bool whole) {
  flush();
  ++_number;
  if (whole) ++_fields;
}

}  // namespace c5
