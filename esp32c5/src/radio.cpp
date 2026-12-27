#include "radio.h"

#include <WiFi.h>
#include <esp_wifi.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>

#include "shared/wire.h"

extern "C" {
void phy_disable_agc(void);
void phy_rfagc_disable(void);
void phy_wifi_fbw_sel(uint32_t);
void phy_force_rx_gain(bool, uint8_t);
void phy_set_freq(uint16_t, int);
int lmac_stop_hw_txq(void);
}

namespace c5::radio {

namespace {
struct Change {
  uint32_t at, keep, set;
};
constexpr Change kModemOut[] = {
    {0x60095004u, 0xfffef0ffu, 0x00010000u}, {0x600a08ccu, 0xff87ffffu, 0x00000000u},
    {0x600a70b8u, 0xfffffff8u, 0x00000001u}, {0x600a9c04u, 0x00000000u, 0xffffffffu},
    {0x600a0800u, 0xffffffffu, 0x00000004u}, {0x600a20b4u, 0xfffffffeu, 0x00000000u},
    {0x600a9018u, 0xff03ffffu, 0x006c0000u}, {0x600a9018u, 0xfffc0fffu, 0x0001a000u},
    {0x600a9018u, 0xfffff03fu, 0x00000640u}, {0x600a9018u, 0xffffffc0u, 0x01000018u},
    {0x600a9008u, 0xfe01ffffu, 0x00060000u},
};
constexpr uint32_t kDump = 0x600a9004u, kDumpOn = 0x80000000u, kDumpClear = 0x800dffffu, kDumpSet = 0x00024000u;
constexpr uint32_t kSendQueue = 0x600a4d6cu, kSendQueueOn = 0x80000000u;
constexpr int kSendQueues = 5;

constexpr struct {
  uint8_t channel;
  uint16_t mhz;
} kWifi[] = {{36, 5180},  {40, 5200},  {44, 5220},  {48, 5240},  {52, 5260},  {56, 5280},  {60, 5300},
             {64, 5320},  {100, 5500}, {104, 5520}, {108, 5540}, {112, 5560}, {116, 5580}, {120, 5600},
             {124, 5620}, {128, 5640}, {132, 5660}, {136, 5680}, {140, 5700}, {144, 5720}, {149, 5745},
             {153, 5765}, {157, 5785}, {161, 5805}, {165, 5825}, {169, 5845}, {173, 5865}, {177, 5885}};

volatile uint32_t &reg(uint32_t at) { return *reinterpret_cast<volatile uint32_t *>(at); }
void settle() { __asm__ __volatile__("fence iorw, iorw" ::: "memory"); }

bool never_send() {
  lmac_stop_hw_txq();
  for (int q = 0; q < kSendQueues; ++q) reg(kSendQueue - q * 16) = reg(kSendQueue - q * 16) & ~kSendQueueOn;
  settle();
  for (int q = 0; q < kSendQueues; ++q)
    if (reg(kSendQueue - q * 16) & kSendQueueOn) return false;
  return true;
}
}  // namespace

bool start() {
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA)) return false;
  wifi_country_t country = {};
  esp_wifi_get_country(&country);
  country.policy = WIFI_COUNTRY_POLICY_MANUAL;
  country.wifi_5g_channel_mask = 0;
  for (const auto &w : kWifi) country.wifi_5g_channel_mask |= CHANNEL_TO_BIT(w.channel);
  if (esp_wifi_set_country(&country) != ESP_OK || esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY) != ESP_OK) return false;
  esp_wifi_set_ps(WIFI_PS_NONE);
  wifi_protocols_t protocols = {};
  protocols.ghz_2g = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
  protocols.ghz_5g = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N;
  wifi_bandwidths_t wide = {};
  wide.ghz_2g = WIFI_BW20;
  wide.ghz_5g = WIFI_BW40;
  if (esp_wifi_set_protocols(WIFI_IF_STA, &protocols) != ESP_OK) return false;
  if (esp_wifi_set_bandwidths(WIFI_IF_STA, &wide) != ESP_OK) return false;
  const wifi_promiscuous_filter_t nothing = {};
  esp_wifi_set_promiscuous_filter(&nothing);
  return esp_wifi_set_promiscuous(true) == ESP_OK && never_send();
}

bool tune(int mhz) {
  if (mhz < wire::kLowestMhz || mhz > wire::kHighestMhz) return false;
  const auto *near = std::min_element(std::begin(kWifi), std::end(kWifi), [&](const auto &a, const auto &b) {
    return std::abs(a.mhz - mhz) < std::abs(b.mhz - mhz);
  });
  if (esp_wifi_set_channel(near->channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
  if (near->mhz != mhz) phy_set_freq(static_cast<uint16_t>(mhz), 0);
  for (const Change &c : kModemOut) reg(c.at) = (reg(c.at) & c.keep) | c.set;
  const uint32_t dump = (reg(kDump) & ~kDumpClear) | kDumpSet;
  reg(kDump) = dump;
  settle();
  reg(kDump) = dump | kDumpOn;
  settle();
  phy_disable_agc();
  phy_rfagc_disable();
  phy_wifi_fbw_sel(1);
  return never_send();
}

void set_gain(int gain) { phy_force_rx_gain(true, static_cast<uint8_t>(std::clamp(gain, kLowestGain, kHighestGain))); }

}  // namespace c5::radio
