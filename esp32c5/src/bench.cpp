#ifdef C5_BENCH
#include <Arduino.h>
#include <esp_cpu.h>
#include <esp_flash.h>
#include <esp_task_wdt.h>

#include "capture.h"
#include "chip_video.h"
#include "picture.h"
#include "radio.h"
#include "usb_link.h"

using namespace c5;

namespace {
constexpr uint32_t kSignalAt = 0x400000, kPiece = 4096, kRing = 32768;
Picture picture;
uint8_t ring[kRing];
uint32_t whole = 0;
void row_ready(void *, int row, const uint8_t *pixels, int);
void field_ends(void *, bool good) {
  picture.field(good);
  whole += good;
}
ChipVideo video(capture::kRateHz, 2, wire::kWidth, wire::kHeight, row_ready, field_ends, nullptr);
void IRAM_ATTR row_ready(void *, int row, const uint8_t *pixels, int) { picture.row(row, pixels, video.pal()); }
}  // namespace

void setup() {
  esp_task_wdt_deinit();
  if (!radio::start() || !radio::tune(5800) || !capture::start()) usb::say("bench: no capture");
}

void loop() {
  uint32_t size = 0;
  esp_flash_read(esp_flash_default_chip, &size, kSignalAt, 4);
  if (size == 0 || size > 0x3ff000) {
    usb::say("bench: no signal at 0x%x", unsigned(kSignalAt));
    usb::push();
    delay(1000);
    return;
  }
  video.start_again();
  video.set_middle(8, 8);
  uint32_t from = 0, locked_pieces = 0;
  uint64_t busy = 0, locked_busy = 0;
  constexpr double kPieceCycles = kPiece / 40e6 * 240e6;
  double behind = 0, most_behind = 0;
  whole = 0;
  for (uint32_t at = 0; at + kPiece <= size; at += kPiece) {
    esp_flash_read(esp_flash_default_chip, ring + at % kRing, kSignalAt + kPiece + at, kPiece);
    const bool locked = video.locked();
    const uint32_t began = esp_cpu_get_cycle_count();
    from = video.run(ring, kRing - 1, from, at + kPiece);
    const uint32_t took = esp_cpu_get_cycle_count() - began;
    busy += took;
    behind = std::max(0.0, behind + took - kPieceCycles);
    if (locked) locked_busy += took, ++locked_pieces, most_behind = std::max(most_behind, behind);
    for (int k = 0; k < 400 && !usb::idle(); ++k) {
      usb::push();
      delayMicroseconds(5);
    }
  }
  usb::say("bench: %u ms of signal, %u whole fields, locked %d, line %.3f us, sync %.1f dB, load %.1f%% (locked %.1f%%, at most %.0f us behind of %.0f), "
           "%u rows left out",
           unsigned(size / 40000), unsigned(whole), video.locked(), video.line_us(), video.sync_snr_q4() / 16.0,
           busy * 100 / (size / 40e6 * 240e6), locked_busy * 100 / (std::max<uint32_t>(locked_pieces, 1) * kPieceCycles),
           most_behind / 240, (kRing - 2 * kPiece) / 40.0, unsigned(picture.rows_left_out()));
  while (!usb::idle()) usb::push();
  delay(500);
}
#endif
