#include "capture.h"

#include <driver/gpio.h>
#include <driver/parlio_rx.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_rom_gpio.h>
#include <soc/gpio_sig_map.h>

namespace c5::capture {

namespace {
constexpr uint8_t kDiagLine[8] = {6, 7, 8, 9, 16, 17, 18, 19};
constexpr gpio_num_t kPad[8] = {GPIO_NUM_1,  GPIO_NUM_0, GPIO_NUM_23, GPIO_NUM_7,
                                GPIO_NUM_10, GPIO_NUM_5, GPIO_NUM_3,  GPIO_NUM_4};

uint8_t *memory;
volatile uint32_t taken, count;

bool IRAM_ATTR part_done(parlio_rx_unit_handle_t, const parlio_rx_event_data_t *e, void *) {
  taken = taken + e->recv_bytes;
  count = count + 1;
  return false;
}

bool route() {
  gpio_config_t c = {};
  for (const gpio_num_t p : kPad) c.pin_bit_mask |= 1ull << p;
  c.mode = GPIO_MODE_INPUT_OUTPUT;
  if (gpio_config(&c) != ESP_OK) return false;
  for (int i = 0; i < 8; ++i) esp_rom_gpio_connect_out_signal(kPad[i], MODEM_DIAG0_IDX + kDiagLine[i], false, false);
  return true;
}
}  // namespace

bool start() {
  memory = static_cast<uint8_t *>(heap_caps_aligned_calloc(64, 1, kRing, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (!memory || !route()) return false;
  parlio_rx_unit_config_t c = {};
  c.trans_queue_depth = 1;
  c.max_recv_size = kRing;
  c.dma_burst_size = 32;
  c.data_width = 8;
  c.clk_src = PARLIO_CLK_SRC_DEFAULT;
  c.exp_clk_freq_hz = kRateHz;
  c.clk_in_gpio_num = c.clk_out_gpio_num = c.valid_gpio_num = GPIO_NUM_NC;
  for (int i = 0; i < 8; ++i) c.data_gpio_nums[i] = kPad[i];
  c.flags.free_clk = 1;
  parlio_rx_unit_handle_t unit;
  if (parlio_new_rx_unit(&c, &unit) != ESP_OK) return false;
  parlio_rx_soft_delimiter_config_t d = {};
  d.sample_edge = PARLIO_SAMPLE_EDGE_POS;
  d.bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB;
  d.eof_data_len = kRing;
  parlio_rx_delimiter_handle_t delimiter;
  if (parlio_new_rx_soft_delimiter(&d, &delimiter) != ESP_OK) return false;
  parlio_rx_event_callbacks_t on = {};
  on.on_partial_receive = part_done;
  if (parlio_rx_unit_register_event_callbacks(unit, &on, nullptr) != ESP_OK) return false;
  if (parlio_rx_unit_enable(unit, true) != ESP_OK) return false;
  parlio_receive_config_t r = {};
  r.delimiter = delimiter;
  r.flags.partial_rx_en = 1;
  return parlio_rx_unit_receive(unit, memory, kRing, &r) == ESP_OK &&
         parlio_rx_soft_delimiter_start_stop(unit, delimiter, true) == ESP_OK;
}

const uint8_t *ring() { return memory; }
uint32_t IRAM_ATTR position() { return taken; }
uint32_t blocks() { return count; }

}  // namespace c5::capture
