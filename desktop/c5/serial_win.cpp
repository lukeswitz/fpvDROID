#include "byte_link.h"

namespace kp::desk {

std::unique_ptr<ByteLink> open_serial(const std::string &path, std::string &error) {
  error = "an ESP32-C5 (" + path + ") is not supported on Windows";
  return nullptr;
}

}  // namespace kp::desk
