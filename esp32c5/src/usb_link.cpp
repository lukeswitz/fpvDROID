#include "usb_link.h"

#include <esp_attr.h>
#include <hal/usb_serial_jtag_ll.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace c5::usb {

namespace {
constexpr uint32_t kQueue = 16384, kUsbPacket = 64;
uint8_t queue[kQueue], packet[wire::kHead + wire::kMostPayload + wire::kTail];
uint32_t put, taken;
bool unfinished;
char words[64];
size_t length;
bool too_long;
}  // namespace

IRAM_ATTR bool send(wire::Type type, const void *payload, size_t size) {
  const uint32_t all = wire::kHead + size + wire::kTail;
  if (size > wire::kMostPayload || kQueue - (put - taken) < all) return false;
  memcpy(packet + wire::kHead, payload, size);
  wire::seal(packet, type, size);
  const uint32_t at = put % kQueue, first = std::min(all, kQueue - at);
  memcpy(queue + at, packet, first);
  memcpy(queue, packet + first, all - first);
  put += all;
  return true;
}

void say(const char *format, ...) {
  char text[200];
  va_list a;
  va_start(a, format);
  const int n = vsnprintf(text, sizeof text, format, a);
  va_end(a);
  if (n > 0) send(wire::Type::Text, text, std::min<size_t>(static_cast<size_t>(n), sizeof text - 1));
}

IRAM_ATTR void push() {
  while (usb_serial_jtag_ll_txfifo_writable()) {
    const uint32_t at = taken % kQueue, n = std::min({put - taken, kQueue - at, kUsbPacket});
    if (n == 0) {
      if (unfinished) usb_serial_jtag_ll_txfifo_flush();
      unfinished = false;
      return;
    }
    const uint32_t done = static_cast<uint32_t>(usb_serial_jtag_ll_write_txfifo(queue + at, n));
    taken += done;
    unfinished = true;
    if (done < n) return;
  }
}

bool idle() { return put == taken; }

const char *command() {
  uint8_t c;
  while (usb_serial_jtag_ll_read_rxfifo(&c, 1) == 1) {
    if (c == '\n') {
      const bool good = !too_long;
      words[length] = 0;
      length = 0;
      too_long = false;
      if (good) return words;
    } else if (length + 1 < sizeof words) {
      words[length++] = static_cast<char>(c);
    } else {
      too_long = true;
    }
  }
  return nullptr;
}

}  // namespace c5::usb
