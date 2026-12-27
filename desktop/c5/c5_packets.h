#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "wire.h"

namespace kp::desk {

class C5Packets {
public:
  using Sink = std::function<void(c5::wire::Type type, const uint8_t *payload, size_t size)>;
  explicit C5Packets(Sink sink) : _sink(std::move(sink)) {}

  void feed(const uint8_t *bytes, size_t n);
  uint64_t broken() const { return _broken; }

private:
  Sink _sink;
  std::vector<uint8_t> _held;
  uint64_t _broken = 0;
};

}  // namespace kp::desk
