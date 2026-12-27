#include "c5_receiver.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "app/channels.h"
#include "log.h"

namespace kp::desk {

namespace wire = c5::wire;
using namespace std::chrono_literals;

namespace {
constexpr int kReadMs = 20, kLowestGain = 20, kHighestGain = 84, kTries = 2;
constexpr std::chrono::milliseconds kGreetEvery = 1s, kGreetFirst = 250ms, kCountEvery = 1s, kTellAgain = 1500ms;
constexpr double kSamePlaceMhz = 14;

double seconds(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double>(t.time_since_epoch()).count();
}

std::vector<int> all_channels() {
  std::vector<int> mhz;
  for (const Band &b : kBands)
    for (const Channel &c : channels(b.letter))
      if (C5Receiver::reaches(c.mhz * 1e6)) mhz.push_back(c.mhz);
  std::sort(mhz.begin(), mhz.end());
  mhz.erase(std::unique(mhz.begin(), mhz.end()), mhz.end());
  return mhz;
}
}  // namespace

C5Receiver::C5Receiver(std::unique_ptr<ByteLink> link, FrameSink sink, PictureKeeper keep)
    : C5Receiver(std::move(link), std::move(sink), std::move(keep), Waits{}) {}

C5Receiver::C5Receiver(std::unique_ptr<ByteLink> link, FrameSink sink, PictureKeeper keep, Waits waits)
    : _link(std::move(link)), _waits(waits), _picture(std::move(sink), std::move(keep)),
      _packets([this](wire::Type t, const uint8_t *p, size_t n) { take(t, p, n); }) {
  _st.usb3 = true;
  _st.gain_auto = true;
  _st.c5.emplace();
}

C5Receiver::~C5Receiver() {
  _stop = true;
  if (_thread.joinable()) _thread.join();
}

bool C5Receiver::reaches(double hz) {
  const long mhz = std::lround(hz / 1e6);
  return mhz >= wire::kLowestMhz && mhz <= wire::kHighestMhz;
}

std::string C5Receiver::start() {
  _thread = std::thread([this] { run(); });
  std::unique_lock l(_m);
  _greeted.wait_for(l, std::chrono::milliseconds(_waits.greeting_ms),
                    [this] { return _hello || !_refused.empty() || _st.rx_state == "lost"; });
  if (!_refused.empty()) return _refused;
  if (_st.rx_state == "lost") return "the ESP32 left while it was opened";
  if (!_hello) return "no answer: this ESP32 does not have fpvDROID's receiver firmware on it";
  _st.open = true;
  _st.rx_state = "streaming";
  return "";
}

void C5Receiver::tell(const std::string &words) { _to_send += words + "\n"; }

void C5Receiver::watch(double hz, bool hdzero) {
  const std::lock_guard l(_m);
  const int mhz = static_cast<int>(std::lround(hz / 1e6));
  const bool same = _st.mode == RadioStatus::Mode::Watch && _st.watch_hz == hz && _st.hdzero == hdzero;
  _scan = {};
  _st.mode = RadioStatus::Mode::Watch;
  _st.watch_hz = hz;
  _st.hdzero = hdzero;
  _st.c5->no_hdzero = hdzero;
  _st.c5->out_of_reach = !hdzero && !reaches(hz);
  if (same) return;
  _st.video = {};
  _fresh = true;
  _told_at = Clock::now();
  tell(hdzero || !reaches(hz) ? "I" : "W" + std::to_string(mhz));
}

void C5Receiver::idle() {
  const std::lock_guard l(_m);
  _scan = {};
  _st.mode = RadioStatus::Mode::Idle;
  _st.video = {};
  tell("I");
}

void C5Receiver::scan(double prefer_hz, bool hdzero) {
  const std::lock_guard l(_m);
  _st.mode = RadioStatus::Mode::Scan;
  _st.video = {};
  _st.hdzero = false;
  _st.c5->no_hdzero = _st.c5->out_of_reach = false;
  _st.pilots.clear();
  _found_at = Clock::now();
  _scan = {};
  _scan.channels = all_channels();
  _scan.prefer = !hdzero && prefer_hz > 0 ? static_cast<int>(std::lround(prefer_hz / 1e6)) : 0;
  _st.scan_step = 0;
  _st.scan_steps = static_cast<int>(_scan.channels.size());
  ask_channel();
}

bool C5Receiver::set_gain(std::optional<float> db) {
  const std::lock_guard l(_m);
  _st.gain_auto = !db;
  const int step = db ? std::clamp(static_cast<int>(std::lround(kLowestGain + *db * (kHighestGain - kLowestGain) /
                                                                                  Settings::kGainMax)),
                                   kLowestGain, kHighestGain)
                      : -1;
  if (_gain_told != step) tell("G" + std::to_string(step));
  _gain_told = step;
  return false;
}

RadioStatus C5Receiver::status() const {
  const std::lock_guard l(_m);
  RadioStatus st = _st;
  const auto age = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - _found_at).count();
  for (RadioStatus::Pilot &p : st.pilots) p.age_s = age;
  return st;
}

void C5Receiver::ask_channel() {
  tell("C" + std::to_string(_scan.channels[_scan.next]));
  _scan.asked = Clock::now();
}

void C5Receiver::take_channel(const wire::Channel &c) {
  if (_st.mode != RadioStatus::Mode::Scan || _scan.next >= _scan.channels.size() || c.mhz != _scan.channels[_scan.next])
    return;
  if (c.locked) {
    RadioStatus::Pilot p;
    p.found.mhz = c.mhz;
    p.found.snr_db = c.sync_snr_q4 / 16.f;
    p.found.std = c.pal ? "PAL" : "NTSC";
    if (const auto on = nearest_channel(c.mhz)) p.found.name = on->name();
    const auto near = std::find_if(_st.pilots.begin(), _st.pilots.end(), [&](const RadioStatus::Pilot &x) {
      return std::abs(x.found.mhz - p.found.mhz) < kSamePlaceMhz;
    });
    if (near == _st.pilots.end()) _st.pilots.push_back(p);
    else if (near->found.snr_db < p.found.snr_db) *near = p;
  }
  _found_at = Clock::now();
  _scan.tries = 0;
  _st.scan_step = static_cast<int>(++_scan.next);
  if (_scan.next < _scan.channels.size()) ask_channel();
  else end_scan();
}

void C5Receiver::end_scan() {
  const RadioStatus::Pilot *best = nullptr;
  for (const RadioStatus::Pilot &p : _st.pilots) {
    const bool preferred = _scan.prefer && std::abs(p.found.mhz - _scan.prefer) < kSamePlaceMhz;
    if (preferred) {
      best = &p;
      break;
    }
    if (!best || p.found.snr_db > best->found.snr_db) best = &p;
  }
  const int mhz = best ? static_cast<int>(best->found.mhz) : _scan.prefer;
  _scan = {};
  _st.scan_step = _st.scan_steps = 0;
  if (mhz == 0) {
    _st.mode = RadioStatus::Mode::Idle;
    return tell("I");
  }
  _st.mode = RadioStatus::Mode::Watch;
  _st.watch_hz = mhz * 1e6;
  _st.c5->out_of_reach = !reaches(_st.watch_hz);
  _fresh = true;
  _told_at = Clock::now();
  tell(_st.c5->out_of_reach ? "I" : "W" + std::to_string(mhz));
}

void C5Receiver::take(wire::Type type, const uint8_t *payload, size_t size) {
  if (type == wire::Type::Rows) {
    wire::Rows head;
    if (size < sizeof head) return;
    std::memcpy(&head, payload, sizeof head);
    if (size != sizeof head + static_cast<size_t>(head.count) * wire::kRowBytes) return;
    {
      const std::lock_guard l(_m);
      if (_fresh || _st.mode != RadioStatus::Mode::Watch) return;
    }
    return _picture.rows(head, payload + sizeof head, seconds(Clock::now()));
  }
  const std::lock_guard l(_m);
  switch (type) {
    case wire::Type::Hello: {
      wire::Hello h;
      if (size != sizeof h) return;
      std::memcpy(&h, payload, sizeof h);
      if (h.version != wire::kVersion || h.width != wire::kWidth || h.height != wire::kHeight)
        _refused = "the firmware on this ESP32-C5 is of another fpvDROID version";
      _hello = true;
      return _greeted.notify_all();
    }
    case wire::Type::Text: {
      const std::string words(reinterpret_cast<const char *>(payload), size);
      KP_LOGW("c5: %s", words.c_str());
      if (!_st.open) _refused = "ESP32-C5: " + words;
      _st.last_fault = words;
      return _greeted.notify_all();
    }
    case wire::Type::Channel: {
      wire::Channel c;
      if (size != sizeof c) return;
      std::memcpy(&c, payload, sizeof c);
      return take_channel(c);
    }
    case wire::Type::Status: {
      wire::Status s;
      if (size != sizeof s) return;
      std::memcpy(&s, payload, sizeof s);
      RadioStatus::C5 &c = *_st.c5;
      _st.banks = s.blocks;
      c.gain = s.gain, c.load = s.load, c.level = s.level_q4 / 16.0;
      c.late = s.late, c.rows_left_out = s.rows_left_out;
      c.sync_db = s.locked ? s.sync_snr_q4 / 16.0 : 0;
      const bool ours = _st.mode == RadioStatus::Mode::Watch && s.mode == static_cast<uint8_t>(wire::Mode::Watch) &&
                        s.mhz == std::lround(_st.watch_hz / 1e6);
      if (!ours) {
        const auto now = Clock::now();
        const bool wanted = _st.mode == RadioStatus::Mode::Watch && !c.no_hdzero && !c.out_of_reach;
        if (wanted && now - _told_at > kTellAgain) {
          _told_at = now;
          _fresh = true;
          tell("W" + std::to_string(std::lround(_st.watch_hz / 1e6)));
        }
        return;
      }
      if (std::exchange(_fresh, false)) _picture.start_again();
      RadioStatus::Video &v = _st.video;
      v.locked = s.locked;
      v.lock = s.locked;
      v.std = s.locked ? s.pal ? "PAL" : "NTSC" : "";
      v.video_std = video_std_named(v.std);
      v.rate = s.locked ? s.pal ? 50 : 59.94 : 0;
      if (!s.locked) v.fps = 0;
      return;
    }
    case wire::Type::Rows: return;
  }
}

void C5Receiver::count_fields(Clock::time_point now) {
  if (now - _counted_at < kCountEvery) return;
  const uint64_t fields = _picture.fields();
  const double took = std::chrono::duration<double>(now - _counted_at).count();
  const std::lock_guard l(_m);
  _st.video.fps = _st.video.locked ? static_cast<double>(fields - _fields_were) / took : 0;
  _fields_were = fields;
  _counted_at = now;
}

void C5Receiver::run() {
  std::vector<uint8_t> bytes(65536);
  Clock::time_point greeted{};
  _counted_at = Clock::now();
  while (!_stop) {
    const int n = _link->read(bytes.data(), bytes.size(), kReadMs);
    const auto now = Clock::now();
    if (n > 0) _packets.feed(bytes.data(), static_cast<size_t>(n));
    std::string send;
    bool lost = n < 0;
    {
      const std::lock_guard l(_m);
      if (_scan.next < _scan.channels.size() && now - _scan.asked > std::chrono::milliseconds(_waits.channel_ms)) {
        if (++_scan.tries < kTries) ask_channel();
        else take_channel({static_cast<uint16_t>(_scan.channels[_scan.next]), 0, 0, 0, 0, 0});
      }
      if (now - greeted > (_hello ? kGreetEvery : kGreetFirst)) {
        tell("H");
        greeted = now;
      }
      send.swap(_to_send);
    }
    if (!lost && !send.empty()) lost = !_link->write(send);
    count_fields(now);
    if (lost) {
      const std::lock_guard l(_m);
      _st.rx_state = "lost";
      _st.rx_error = "the ESP32 is gone";
      _greeted.notify_all();
      return;
    }
  }
  _link->write("I\n");
}

}  // namespace kp::desk
