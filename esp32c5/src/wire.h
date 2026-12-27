#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace c5::wire {

inline constexpr uint8_t kMark0 = 0xc5, kMark1 = 0x5c;
inline constexpr int kVersion = 1;
inline constexpr int kWidth = 240, kHeight = 180;
inline constexpr int kRowBytes = 1 + kWidth / 2;
inline constexpr int kRowsTogether = 4, kRowsApart = 2;
inline constexpr size_t kHead = 5, kTail = 2, kMostPayload = 1024;
inline constexpr int kLowestMhz = 5180, kHighestMhz = 5885;

enum class Type : uint8_t { Hello = 'H', Status = 'S', Rows = 'R', Channel = 'C', Text = 'T' };
enum class Mode : uint8_t { Idle = 0, Watch = 1 };

#pragma pack(push, 1)
struct Hello {
  uint8_t version;
  uint16_t width, height;
  char name[16];
};
struct Status {
  uint8_t mode;
  uint16_t mhz;
  uint8_t locked, pal;
  uint8_t gain, load;
  uint8_t level_q4;
  uint16_t sync_snr_q4;
  uint32_t blocks, late, fields, rows_left_out;
};
struct Rows {
  uint8_t field;
  uint8_t first, count;
  uint8_t flags;
};
struct Channel {
  uint16_t mhz;
  uint8_t locked, pal;
  uint8_t gain, level_q4;
  uint16_t sync_snr_q4;
};
#pragma pack(pop)
inline constexpr uint8_t kPal = 1;

inline uint16_t crc(const uint8_t *p, size_t n, uint16_t c = 0xffff) {
  static constexpr auto table = [] {
    struct {
      uint16_t v[256];
    } t{};
    for (int i = 0; i < 256; ++i) {
      uint16_t r = static_cast<uint16_t>(i << 8);
      for (int b = 0; b < 8; ++b) r = static_cast<uint16_t>(r & 0x8000 ? r << 1 ^ 0x1021 : r << 1);
      t.v[i] = r;
    }
    return t;
  }();
  while (n--) c = static_cast<uint16_t>(c << 8 ^ table.v[(c >> 8 ^ *p++) & 0xff]);
  return c;
}

inline size_t seal(uint8_t *packet, Type type, size_t payload) {
  packet[0] = kMark0, packet[1] = kMark1, packet[2] = static_cast<uint8_t>(type);
  packet[3] = static_cast<uint8_t>(payload), packet[4] = static_cast<uint8_t>(payload >> 8);
  const uint16_t c = crc(packet + 2, payload + 3);
  packet[kHead + payload] = static_cast<uint8_t>(c), packet[kHead + payload + 1] = static_cast<uint8_t>(c >> 8);
  return kHead + payload + kTail;
}

}  // namespace c5::wire
