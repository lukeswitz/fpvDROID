#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "../../esp32c5/src/chip_video.h"
#include "../../esp32c5/src/gain.h"
#include "../../esp32c5/src/picture.h"
#include "../../esp32c5/src/radio.h"
#include "../../esp32c5/src/usb_link.h"
#include "c5/byte_link.h"
#include "decoder_tests.h"

namespace wire = c5::wire;

inline std::vector<uint8_t> g_sent;
inline int g_gain = 0;

inline std::vector<uint8_t> packet(wire::Type type, const void *payload, size_t size) {
  std::vector<uint8_t> p(wire::kHead + size + wire::kTail);
  std::memcpy(p.data() + wire::kHead, payload, size);
  wire::seal(p.data(), type, size);
  return p;
}
template <class T>
std::vector<uint8_t> packet(wire::Type type, const T &payload) {
  return packet(type, &payload, sizeof payload);
}

namespace c5::usb {
bool send(wire::Type type, const void *payload, size_t size) {
  const auto p = packet(type, payload, size);
  g_sent.insert(g_sent.end(), p.begin(), p.end());
  return true;
}
}  // namespace c5::usb
namespace c5::radio {
void set_gain(int gain) { g_gain = gain; }
}  // namespace c5::radio

inline constexpr float kGreys[4] = {0.f, 1 / 3.f, 2 / 3.f, 1.f};

inline Signal grey_bars(double seconds, const Tv &tv, double bar_moves_us = 0) {
  return video(seconds, on_the_grid,
                          [&](Signal &s, int64_t line, double start) {
                            const float white = tv.white * (kBlank - kTip);
                            const bool low_half = line % (tv.per_field / 2) > tv.per_field / 4;
                            const double each = (tv.pic1 - tv.pic0) / 4;
                            const auto field = static_cast<double>(2 * line / tv.per_field);
                            for (int b = 0; b < 4; ++b) {
                              const float level = kGreys[bar_moves_us > 0 ? 0 : low_half ? 3 - b : b];
                              s.put(start + (tv.pic0 + b * each) * kUs, start + (tv.pic0 + (b + 1) * each) * kUs,
                                    kBlank + level * white);
                            }
                            if (bar_moves_us > 0) {
                              const double at = tv.pic0 + 5 + std::fmod(field * bar_moves_us, 30);
                              s.put(start + at * kUs, start + (at + 10) * kUs, kBlank + white);
                            }
                          },
                          tv);
}

inline std::vector<uint8_t> four_bit(const Signal &s, double amplitude = 5, double i0 = 0, double q0 = 0, double noise = 0) {
  std::vector<uint8_t> out;
  out.reserve(s.d.size() * 2);
  Noise n{88172645463325252ull};
  double phase = 0;
  const auto four = [](double v) { return static_cast<int>(std::clamp(std::floor(v), -8.0, 7.0)) & 15; };
  for (const float mhz : s.d)
    for (int k = 0; k < 2; ++k) {
      phase += 2 * M_PI * static_cast<double>(mhz) / 40;
      const auto [a, b] = noise > 0 ? n.normal2(noise) : std::pair(0.0, 0.0);
      out.push_back(static_cast<uint8_t>(four(amplitude * std::cos(phase) + i0 + a) << 4 |
                                         four(amplitude * std::sin(phase) + q0 + b)));
    }
  return out;
}

struct Chip {
  static constexpr uint32_t kRing = 32768, kPiece = 4096;
  c5::Picture picture;
  int fields = 0, whole = 0;
  std::vector<uint8_t> ring = std::vector<uint8_t>(kRing);
  c5::ChipVideo video{40000000, 2, wire::kWidth, wire::kHeight,
                      [](void *who, int row, const uint8_t *px, int) {
                        Chip &c = *static_cast<Chip *>(who);
                        c.picture.row(row, px, c.video.pal());
                      },
                      [](void *who, bool good) {
                        Chip &c = *static_cast<Chip *>(who);
                        ++c.fields;
                        c.whole += good;
                        c.picture.field(good);
                      },
                      this};

  std::vector<uint8_t> play(const std::vector<uint8_t> &iq, size_t hiccup_every = 0) {
    g_sent.clear();
    uint32_t from = 0;
    for (size_t at = 0; at + kPiece <= iq.size(); at += kPiece) {
      std::copy_n(iq.begin() + static_cast<ptrdiff_t>(at), kPiece, ring.begin() + static_cast<ptrdiff_t>(at % kRing));
      const auto to = static_cast<uint32_t>(at + kPiece);
      const size_t n = at / kPiece;
      if (hiccup_every && n > 100 && n % hiccup_every < 10) {
        if (n % hiccup_every == 9) from = video.skip(to - kRing / 4);
        continue;
      }
      from = video.run(ring.data(), kRing - 1, from, to);
    }
    return std::move(g_sent);
  }
};

struct BoardState {
  std::mutex m;
  std::deque<uint8_t> out;
  std::vector<std::string> asked;
  std::string line;
  bool silent = false, lost = false, answers_watch = true, streams = false;
  uint8_t version = wire::kVersion;
  std::string trouble;
  std::vector<wire::Channel> there;
  std::vector<int> mute;
  std::vector<uint8_t> video;

  void put(const std::vector<uint8_t> &p) { out.insert(out.end(), p.begin(), p.end()); }
  void say_status(wire::Mode mode, int mhz, bool locked) {
    wire::Status s{};
    s.mode = static_cast<uint8_t>(mode), s.mhz = static_cast<uint16_t>(mhz), s.locked = locked;
    s.gain = 61, s.load = 72, s.level_q4 = 80, s.sync_snr_q4 = 30 * 16, s.blocks = 1000, s.late = 3;
    put(packet(wire::Type::Status, s));
  }
  void hear(std::string_view bytes) {
    for (const char c : bytes) {
      if (c != '\n') line += c;
      else obey(std::exchange(line, ""));
    }
  }
  int count(const std::string &words) {
    const std::lock_guard l(m);
    return static_cast<int>(std::count(asked.begin(), asked.end(), words));
  }
  void obey(const std::string &w) {
    asked.push_back(w);
    if (silent) return;
    const int n = w.size() > 1 ? std::atoi(w.c_str() + 1) : 0;
    if (w == "H") {
      put(packet(wire::Type::Hello, wire::Hello{version, wire::kWidth, wire::kHeight, "test"}));
      if (!trouble.empty()) put(packet(wire::Type::Text, trouble.data(), trouble.size()));
    } else if (w[0] == 'C') {
      if (std::find(mute.begin(), mute.end(), n) != mute.end()) return;
      wire::Channel c{static_cast<uint16_t>(n), 0, 0, 84, 10, 0};
      for (const wire::Channel &t : there)
        if (t.mhz == n) c = t;
      put(packet(wire::Type::Channel, c));
    } else if (w == "I") {
      streams = false;
    } else if (w[0] == 'W' && answers_watch) {
      streams = true;
      put(video);
      say_status(wire::Mode::Watch, n, !video.empty());
      put(video);
    }
  }
};
class Board : public kp::desk::ByteLink {
public:
  explicit Board(BoardState &s) : _s(s) {}
  int read(uint8_t *into, size_t most, int) override {
    {
      const std::lock_guard l(_s.m);
      if (_s.lost) return -1;
      const size_t n = std::min(most, _s.out.size());
      std::copy_n(_s.out.begin(), n, into);
      _s.out.erase(_s.out.begin(), _s.out.begin() + static_cast<ptrdiff_t>(n));
      if (n > 0) return static_cast<int>(n);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return 0;
  }
  bool write(std::string_view bytes) override {
    const std::lock_guard l(_s.m);
    if (_s.lost) return false;
    _s.hear(bytes);
    return true;
  }

private:
  BoardState &_s;
};
