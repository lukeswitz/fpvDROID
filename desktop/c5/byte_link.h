#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace kp::desk {

class ByteLink {
public:
  virtual ~ByteLink() = default;
  virtual int read(uint8_t *into, size_t most, int timeout_ms) = 0;
  virtual bool write(std::string_view bytes) = 0;
};

std::unique_ptr<ByteLink> open_serial(const std::string &path, std::string &error);

}  // namespace kp::desk
