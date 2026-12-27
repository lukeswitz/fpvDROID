#ifndef C5_BENCH
#include <Arduino.h>
#include <esp_cpu.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "capture.h"
#include "chip_video.h"
#include "gain.h"
#include "picture.h"
#include "radio.h"
#include "usb_link.h"

using namespace c5;

namespace {
constexpr uint32_t kMask = capture::kRing - 1, kSpare = 4096;
constexpr uint32_t kHostGoneMs = 4000, kStatusMs = 250, kGainMs = 10, kGainLockedMs = 40;
constexpr int kSamplesApart = 2, kChannelMs = 60, kGainSteps = 6, kGainStepMs = 2;

Picture picture;
Gain gain;

void row_ready(void *, int row, const uint8_t *pixels, int width);
void field_ends(void *, bool whole);
ChipVideo video(capture::kRateHz, kSamplesApart, wire::kWidth, wire::kHeight, row_ready, field_ends, nullptr);

const char *trouble = nullptr;
wire::Mode mode = wire::Mode::Idle;
bool shows = false;
int mhz = 0, fixed_gain = -1;
uint32_t from = 0, late = 0, heard_at = 0, status_at = 0, gain_at = 0;
uint32_t busy = 0, since = 0;

void IRAM_ATTR row_ready(void *, int row, const uint8_t *pixels, int) {
  if (shows) picture.row(row, pixels, video.pal());
}
void IRAM_ATTR field_ends(void *, bool whole) {
  if (shows) picture.field(whole);
}

void decode() {
  const uint32_t to = capture::position();
  if (static_cast<int32_t>(to - from) > static_cast<int32_t>(capture::kRing - kSpare)) {
    ++late;
    from = video.skip(to - capture::kRing / 4);
  }
  const uint32_t began = esp_cpu_get_cycle_count();
  from = video.run(capture::ring(), kMask, from, to);
  busy += esp_cpu_get_cycle_count() - began;
}

bool begin(int at) {
  if (!radio::tune(at)) return false;
  gain.start(fixed_gain);
  video.start_again();
  for (int k = 0; k < kGainSteps; ++k) {
    delay(kGainStepMs);
    gain.look(capture::ring(), kMask, capture::position(), video);
  }
  from = capture::position();
  return true;
}

void look_at_channel(int at) {
  shows = false;
  mode = wire::Mode::Idle;
  const bool tuned = begin(at);
  const uint32_t began = millis();
  while (tuned && millis() - began < kChannelMs) {
    decode();
    usb::push();
  }
  wire::Channel c{};
  c.mhz = static_cast<uint16_t>(at);
  c.locked = tuned && video.locked(), c.pal = video.pal();
  c.gain = static_cast<uint8_t>(gain.now()), c.level_q4 = static_cast<uint8_t>(std::min(gain.level_q4(), 255));
  c.sync_snr_q4 = static_cast<uint16_t>(video.sync_snr_q4());
  usb::send(wire::Type::Channel, &c, sizeof c);
}

void say_hello() {
  wire::Hello h{wire::kVersion, wire::kWidth, wire::kHeight, "fpvDROID C5"};
  usb::send(wire::Type::Hello, &h, sizeof h);
  if (trouble) usb::say("%s", trouble);
}

void say_status() {
  wire::Status s{};
  s.mode = static_cast<uint8_t>(mode);
  s.mhz = static_cast<uint16_t>(mhz);
  s.locked = mode == wire::Mode::Watch && video.locked(), s.pal = video.pal();
  s.gain = static_cast<uint8_t>(gain.now()), s.level_q4 = static_cast<uint8_t>(std::min(gain.level_q4(), 255));
  const uint32_t now = esp_cpu_get_cycle_count();
  s.load = static_cast<uint8_t>(std::min<uint64_t>(uint64_t{busy} * 100 / std::max<uint32_t>(now - since, 1), 100));
  busy = 0, since = now;
  s.sync_snr_q4 = static_cast<uint16_t>(video.sync_snr_q4());
  s.blocks = capture::blocks(), s.late = late;
  s.fields = picture.fields(), s.rows_left_out = picture.rows_left_out();
  usb::send(wire::Type::Status, &s, sizeof s);
}

void obey(const char *words) {
  heard_at = millis();
  const int number = std::atoi(words + 1);
  switch (words[0]) {
    case 'H': return say_hello();
    case 'I': mode = wire::Mode::Idle, shows = false; return;
    case 'G':
      fixed_gain = number;
      gain.start(fixed_gain);
      return;
    case 'C': return trouble ? void() : look_at_channel(number);
    case 'W':
      if (trouble) return;
      shows = false;
      mhz = number;
      picture.restart();
      mode = begin(number) ? wire::Mode::Watch : wire::Mode::Idle;
      shows = mode == wire::Mode::Watch;
      return;
  }
}
}  // namespace

void setup() {
  esp_log_level_set("*", ESP_LOG_NONE);
  esp_task_wdt_deinit();
  if (!radio::start()) trouble = "the radio did not start";
  else if (!radio::tune(5800)) trouble = "the radio did not tune";
  else if (!capture::start()) trouble = "the capture did not start";
  gain.start(fixed_gain);
}

void loop() {
  if (const char *words = usb::command()) obey(words);
  const uint32_t now = millis();
  if (mode == wire::Mode::Watch) {
    decode();
    if (now - gain_at >= (video.locked() ? kGainLockedMs : kGainMs)) {
      gain_at = now;
      gain.look(capture::ring(), kMask, capture::position(), video);
    }
  }
  if (now - heard_at > kHostGoneMs) {
    if (mode != wire::Mode::Idle) mode = wire::Mode::Idle, shows = false;
  } else if (now - status_at >= kStatusMs) {
    status_at = now;
    say_status();
  }
  usb::push();
}
#endif
