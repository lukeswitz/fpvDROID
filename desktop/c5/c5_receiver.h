#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/radio_status.h"
#include "c5/byte_link.h"
#include "c5/c5_packets.h"
#include "c5/c5_picture.h"

namespace kp::desk {

class C5Receiver {
public:
  struct Waits {
    int greeting_ms = 4000, channel_ms = 600;
  };
  C5Receiver(std::unique_ptr<ByteLink> link, FrameSink sink, PictureKeeper keep);
  C5Receiver(std::unique_ptr<ByteLink> link, FrameSink sink, PictureKeeper keep, Waits waits);
  ~C5Receiver();

  std::string start();
  void scan(double prefer_hz, bool hdzero);
  void watch(double hz, bool hdzero);
  void idle();
  bool set_gain(std::optional<float> db);
  void set_strips(bool on) { _picture.set_strips(on); }
  RadioStatus status() const;

  static bool reaches(double hz);

private:
  using Clock = std::chrono::steady_clock;
  struct Scan {
    std::vector<int> channels;
    size_t next = 0;
    int tries = 0;
    int prefer = 0;
    Clock::time_point asked;
  };

  void run();
  void take(c5::wire::Type type, const uint8_t *payload, size_t size);
  void take_channel(const c5::wire::Channel &c);
  void ask_channel();
  void end_scan();
  void tell(const std::string &words);
  void count_fields(Clock::time_point now);

  const std::unique_ptr<ByteLink> _link;
  const Waits _waits;
  C5Picture _picture;
  C5Packets _packets;

  mutable std::mutex _m;
  std::condition_variable _greeted;
  bool _hello = false;
  std::string _refused;
  std::string _to_send;
  RadioStatus _st;
  Scan _scan;
  std::optional<int> _gain_told;
  bool _fresh = false;
  Clock::time_point _found_at;
  uint64_t _fields_were = 0;
  Clock::time_point _counted_at, _told_at;

  std::atomic<bool> _stop{false};
  std::thread _thread;
};

}  // namespace kp::desk
