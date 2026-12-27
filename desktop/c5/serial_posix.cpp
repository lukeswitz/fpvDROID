#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

#include "byte_link.h"

namespace kp::desk {

namespace {
constexpr int kDrainMs = 100;

class Serial final : public ByteLink {
public:
  explicit Serial(int fd) : _fd(fd) {}
  ~Serial() override {
    for (int waited = 0, left = 0; waited < kDrainMs && ioctl(_fd, TIOCOUTQ, &left) == 0 && left > 0; waited += 5)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    tcflush(_fd, TCIOFLUSH);
    ioctl(_fd, TIOCNXCL);
    ::close(_fd);
  }

  int read(uint8_t *into, size_t most, int timeout_ms) override {
    pollfd p{_fd, POLLIN, 0};
    const int ready = poll(&p, 1, timeout_ms);
    if (ready == 0 || (ready < 0 && errno == EINTR)) return 0;
    if (ready < 0) return -1;
    const ssize_t n = ::read(_fd, into, most);
    if (n > 0) return static_cast<int>(n);
    return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
  }

  bool write(std::string_view bytes) override {
    while (!bytes.empty()) {
      const ssize_t n = ::write(_fd, bytes.data(), bytes.size());
      if (n > 0) {
        bytes.remove_prefix(static_cast<size_t>(n));
        continue;
      }
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && errno != EAGAIN) return false;
      pollfd p{_fd, POLLOUT, 0};
      if (poll(&p, 1, 200) <= 0) return false;
    }
    return true;
  }

private:
  const int _fd;
};
}  // namespace

std::unique_ptr<ByteLink> open_serial(const std::string &path, std::string &error) {
  const int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  const auto failed = [&](const char *what) {
    error = std::string(what) + ": " + std::strerror(errno) + (errno == EBUSY ? " (busy)" : "");
    if (fd >= 0) ::close(fd);
    return nullptr;
  };
  if (fd < 0) return failed("open");
  if (ioctl(fd, TIOCEXCL) != 0) return failed("lock");
  termios t{};
  if (tcgetattr(fd, &t) != 0) return failed("settings");
  cfmakeraw(&t);
  t.c_cflag |= CLOCAL | CREAD;
  t.c_cflag &= ~static_cast<tcflag_t>(HUPCL);
  t.c_cc[VMIN] = 0;
  t.c_cc[VTIME] = 0;
  cfsetspeed(&t, B115200);
  if (tcsetattr(fd, TCSANOW, &t) != 0) return failed("settings");
  tcflush(fd, TCIOFLUSH);
  return std::make_unique<Serial>(fd);
}

}  // namespace kp::desk
