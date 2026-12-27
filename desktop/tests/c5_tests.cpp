#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "c5/c5_receiver.h"
#include "c5_board.h"
#include "row_code.h"

using kp::desk::C5Packets;
using kp::desk::C5Picture;
using kp::desk::C5Receiver;
using kp::desk::RadioStatus;
using kp::desk::Settings;

namespace {
bool wait_for(const std::function<bool()> &there, double seconds = 10) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (!there()) {
    if (std::chrono::steady_clock::now() > end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}
struct Watcher {
  std::vector<uint8_t> px;
  int width = 0, height = 0, pictures = 0, next = 0;
  bool in_order = true;
  void operator()(const Frame &f) {
    in_order &= f.y0 == next && f.y1 > f.y0 && f.y1 <= f.height;
    next = f.finished() ? 0 : f.y1;
    if (!f.finished()) return;
    width = f.width, height = f.height;
    px.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    f.copy_rows(px.data(), 0, height);
    ++pictures;
  }
  int at(int x, int y) const { return px[(static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4]; }
};

Watcher shown(const std::vector<uint8_t> &sent, bool strips = true) {
  Watcher w;
  C5Picture picture([&](const Frame &f) { w(f); }, {});
  picture.set_strips(strips);
  double t = 0;
  C5Packets packets([&](wire::Type type, const uint8_t *p, size_t n) {
    wire::Rows head;
    CHECK(type == wire::Type::Rows && n > sizeof head);
    std::memcpy(&head, p, sizeof head);
    picture.rows(head, p + sizeof head, t += 0.001);
  });
  packets.feed(sent.data(), sent.size());
  CHECK(packets.broken() == 0);
  return w;
}

bool bars_right(const Watcher &w, int within) {
  if (w.pictures == 0) return false;
  bool right = true;
  for (const int y : {w.height / 6, w.height * 5 / 6})
    for (int b = 0; b < 4; ++b) {
      const float want = kGreys[y > w.height / 2 ? 3 - b : b] * 255;
      const int got = w.at(720 * (2 * b + 1) / 8, y);
      if (std::abs(static_cast<float>(got) - want) > static_cast<float>(within)) {
        std::fprintf(stderr, "bar %d at line %d is %d, not %.0f\n", b, y, got, static_cast<double>(want));
        right = false;
      }
    }
  return right;
}

void packets_come_through_noise_and_in_pieces() {
  std::vector<std::string> got;
  C5Packets p([&](wire::Type, const uint8_t *b, size_t n) { got.emplace_back(reinterpret_cast<const char *>(b), n); });
  std::vector<uint8_t> all = {'b', 'o', 'o', 't', 0xc5, 0x5c, 'T', 0xff, 0xff, 0xc5};
  const auto add = [&](const std::string &s, bool spoil = false) {
    auto one = packet(wire::Type::Text, s.data(), s.size());
    if (spoil) one[6] ^= 1;
    all.insert(all.end(), one.begin(), one.end());
  };
  add("one"), add("spoiled", true), add(""), add("two \xc5\x5c in it"), add("three");
  for (const uint8_t b : all) p.feed(&b, 1);
  CHECK((got == std::vector<std::string>{"one", "", "two \xc5\x5c in it", "three"}));
  CHECK(p.broken() == 2);
}

void a_row_keeps_its_brightness() {
  uint8_t px[wire::kWidth], code[wire::kRowBytes], back[wire::kWidth];
  double worst_flat = 0, all = 0;
  for (int k = 0; k < 200; ++k) {
    for (int x = 0; x < wire::kWidth; ++x)
      px[x] = static_cast<uint8_t>(k < 100 ? x * k / 100 : (x / 40 % 2 ? 200 : 30) + (x * 7 + k) % 5);
    c5::encode_row(px, wire::kWidth, code);
    c5::decode_row(code, wire::kWidth, back);
    for (int x = 0; x < wire::kWidth; ++x) {
      const double off = std::abs(px[x] - back[x]);
      all += off;
      if (x % 40 > 8) worst_flat = std::max(worst_flat, off);
    }
  }
  CHECK(worst_flat <= 12);
  CHECK(all / 200 / wire::kWidth < 4);
}

void a_signal_becomes_a_picture(const Tv &tv, double noise) {
  Chip chip;
  const auto sent = chip.play(four_bit(grey_bars(0.4, tv), 5, 0, 0, noise));
  CHECK(chip.video.locked());
  CHECK(chip.video.pal() == (&tv == &kPalTv));
  CHECK(std::abs(chip.video.line_us() - tv.line_us) < 0.02);
  CHECK(chip.whole >= tv.fields(0.4) - 5);
  const Watcher w = shown(sent), whole = shown(sent, false);
  CHECK(w.width == 720 && w.height == (&tv == &kPalTv ? 576 : 484));
  CHECK(w.in_order && whole.in_order);
  CHECK(w.pictures >= chip.whole && whole.pictures == w.pictures);
  CHECK(w.px == whole.px);
  CHECK(bars_right(w, noise > 0 ? 25 : 12));
}

void a_hiccup_does_not_lose_the_picture(const Tv &tv) {
  Chip chip;
  const auto sent = chip.play(four_bit(grey_bars(0.4, tv)), 190);
  CHECK(chip.video.locked());
  CHECK(chip.video.pal() == (&tv == &kPalTv));
  CHECK(chip.whole >= 13);
  CHECK(bars_right(shown(sent), 12));
}

void what_moves_has_no_comb() {
  Chip chip;
  const Watcher w = shown(chip.play(four_bit(grey_bars(0.3, kNtscTv, 1.5))));
  CHECK(w.pictures > 10);
  int combed = 0;
  for (int y = 40; y < w.height - 40; ++y)
    for (int x = 0; x < w.width; ++x) {
      const int a = w.at(x, y - 3), b = w.at(x, y), c = w.at(x, y + 3);
      combed += (b - a > 60 && b - c > 60) || (a - b > 60 && c - b > 60);
    }
  CHECK(combed < w.width * w.height / 500);
}

void noise_is_no_picture() {
  Chip chip;
  Signal none;
  none.d.assign(static_cast<size_t>(0.3 * kFs), 0);
  chip.play(four_bit(none, 0, 0, 0, 2.5));
  CHECK(!chip.video.locked());
  CHECK(chip.whole == 0);
}

void the_gain_finds_its_level(double at_70, double i0, double q0) {
  Chip chip;
  const Signal s = grey_bars(0.05, kNtscTv);
  c5::Gain gain;
  gain.start(-1);
  for (int k = 0; k < 30; ++k) {
    const double amplitude = at_70 * std::pow(10, (g_gain - 70) / 20.0);
    const auto iq = four_bit(s, std::min(amplitude, 40.0), i0, q0);
    std::copy_n(iq.begin() + 4096, Chip::kRing, chip.ring.begin());
    gain.look(chip.ring.data(), Chip::kRing - 1, Chip::kRing, chip.video);
  }
  const double amplitude = at_70 * std::pow(10, (g_gain - 70) / 20.0);
  CHECK((amplitude > 3.8 && amplitude < 6.6) || g_gain == c5::radio::kHighestGain);
  gain.start(33);
  CHECK(g_gain == 33);
  gain.look(chip.ring.data(), Chip::kRing - 1, Chip::kRing, chip.video);
  CHECK(g_gain == 33);
}

struct Rig {
  BoardState board;
  std::mutex m;
  Watcher seen;
  std::unique_ptr<C5Receiver> c5;
  std::string begin() {
    c5 = std::make_unique<C5Receiver>(std::make_unique<Board>(board),
                                      [this](const Frame &f) {
                                        const std::lock_guard l(m);
                                        seen(f);
                                      },
                                      PictureKeeper{}, C5Receiver::Waits{300, 40});
    return c5->start();
  }
  bool scanned() {
    return wait_for([&] { return c5->status().mode != RadioStatus::Mode::Scan; });
  }
  int pictures() {
    const std::lock_guard l(m);
    return seen.pictures;
  }
};

void a_board_that_is_no_receiver_is_told_of() {
  Rig silent, other, broken, gone;
  silent.board.silent = true;
  CHECK(silent.begin().find("receiver firmware") != std::string::npos);
  other.board.version = wire::kVersion + 1;
  CHECK(other.begin().find("another fpvDROID version") != std::string::npos);
  broken.board.trouble = "the radio did not start";
  const std::string why = broken.begin();
  CHECK(why.empty() || why.find("the radio did not start") != std::string::npos);
  gone.board.lost = true;
  CHECK(!gone.begin().empty());
}

void a_watch_shows_the_picture() {
  Rig r;
  Chip chip;
  r.board.video = chip.play(four_bit(grey_bars(0.3, kNtscTv)));
  CHECK(r.begin().empty());
  CHECK(r.c5->status().open && r.c5->status().usb3);
  r.c5->watch(5800e6, false);
  CHECK(wait_for([&] { return r.c5->status().video.locked && r.pictures() > 5; }));
  const RadioStatus st = r.c5->status();
  CHECK(st.mode == RadioStatus::Mode::Watch && st.watch_hz == 5800e6 && !st.video.colour);
  CHECK(st.video.std == "NTSC" && st.video.video_std == kp::desk::VideoStd::Ntsc);
  CHECK(st.banks == 1000 && st.c5 && st.c5->gain == 61 && st.c5->load == 72 && st.c5->late == 3);
  CHECK(st.load == 0);
  {
    const std::lock_guard l(r.m);
    CHECK(r.seen.in_order);
    CHECK(bars_right(r.seen, 12));
  }
  r.c5->watch(5800e6, false);
  r.c5->watch(5740e6, false);
  CHECK(wait_for([&] { return r.board.count("W5740") == 1; }));
  CHECK(r.board.count("W5800") == 1);
  {
    const std::lock_guard l(r.board.m);
    r.board.lost = true;
  }
  CHECK(wait_for([&] { return r.c5->status().rx_state == "lost"; }));
}

void what_it_cannot_receive_is_said() {
  Rig r;
  CHECK(r.begin().empty());
  r.c5->watch(5917e6, false);
  CHECK(r.c5->status().c5->out_of_reach && !r.c5->status().c5->no_hdzero);
  r.c5->watch(5769e6, true);
  CHECK(r.c5->status().c5->no_hdzero && !r.c5->status().c5->out_of_reach);
  r.c5->watch(5769e6, false);
  CHECK(!r.c5->status().c5->no_hdzero);
  CHECK(wait_for([&] { return r.board.count("W5769") == 1; }));
  CHECK(r.board.count("W5917") == 0);
}

void a_board_that_went_idle_is_asked_again() {
  Rig r;
  CHECK(r.begin().empty());
  r.c5->watch(5800e6, false);
  CHECK(wait_for([&] { return r.board.count("W5800") == 1; }));
  CHECK(wait_for([&] {
    {
      const std::lock_guard l(r.board.m);
      r.board.say_status(wire::Mode::Idle, 0, false);
    }
    return r.board.count("W5800") == 2;
  }));
}

void a_scan_finds_the_strongest() {
  Rig r;
  r.board.there = {{5760, 1, 0, 60, 80, 20 * 16}, {5765, 1, 0, 60, 80, 26 * 16}, {5880, 1, 1, 60, 80, 35 * 16}};
  r.board.mute = {5733};
  CHECK(r.begin().empty());
  r.c5->scan(0, false);
  CHECK(r.c5->status().scan_steps > 30);
  CHECK(r.scanned());
  RadioStatus st = r.c5->status();
  CHECK(st.pilots.size() == 2);
  CHECK(st.pilots.size() == 2 && st.pilots[0].found.mhz == 5765 && st.pilots[1].found.std == "PAL");
  CHECK(st.mode == RadioStatus::Mode::Watch && st.watch_hz == 5880e6);
  CHECK(r.board.count("C5733") == 2);
  r.c5->scan(5760e6, false);
  CHECK(r.scanned());
  CHECK(r.c5->status().watch_hz == 5765e6);
}

void a_scan_that_finds_nothing_ends() {
  Rig r;
  CHECK(r.begin().empty());
  r.c5->scan(0, false);
  CHECK(r.scanned());
  CHECK(r.c5->status().mode == RadioStatus::Mode::Idle && r.c5->status().pilots.empty());
  r.c5->scan(5800e6, false);
  CHECK(r.scanned());
  CHECK(r.c5->status().mode == RadioStatus::Mode::Watch && r.c5->status().watch_hz == 5800e6);
}

void the_gain_goes_to_the_board() {
  Rig r;
  CHECK(r.begin().empty());
  r.c5->set_gain(0.f);
  r.c5->set_gain(Settings::kGainMax);
  CHECK(!r.c5->status().gain_auto);
  r.c5->set_gain(std::nullopt);
  r.c5->set_gain(std::nullopt);
  CHECK(r.c5->status().gain_auto);
  CHECK(wait_for([&] { return r.board.count("G-1") > 0; }));
  r.c5->watch(5800e6, false);
  CHECK(wait_for([&] { return r.board.count("W5800") == 1; }));
  CHECK(r.board.count("G-1") == 1);
  CHECK(r.board.count("G20") == 1 && r.board.count("G84") == 1);
}
}  // namespace

int main() {
  packets_come_through_noise_and_in_pieces();
  a_row_keeps_its_brightness();
  for (const Tv *tv : kBothTv) {
    a_signal_becomes_a_picture(*tv, 0);
    a_signal_becomes_a_picture(*tv, 0.8);
  }
  for (const Tv *tv : kBothTv) a_hiccup_does_not_lose_the_picture(*tv);
  what_moves_has_no_comb();
  noise_is_no_picture();
  the_gain_finds_its_level(0.5, 0, 0);
  the_gain_finds_its_level(4, 0.5, -0.5);
  the_gain_finds_its_level(30, 0, 0);
  a_board_that_is_no_receiver_is_told_of();
  a_watch_shows_the_picture();
  what_it_cannot_receive_is_said();
  a_board_that_went_idle_is_asked_again();
  a_scan_finds_the_strongest();
  a_scan_that_finds_nothing_ends();
  the_gain_goes_to_the_board();
  std::printf("c5_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
