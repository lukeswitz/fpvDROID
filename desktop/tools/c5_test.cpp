#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "c5/c5_receiver.h"
#include "platform/platform.h"

using namespace kp::desk;
using Clock = std::chrono::steady_clock;

namespace {
long long since(Clock::time_point t) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

bool write_picture(const std::string &path, const std::vector<uint8_t> &px, int width, int height) {
  std::FILE *f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P5\n%d %d\n255\n", width, height);
  for (size_t i = 0; i < px.size(); i += 4) std::fputc(px[i], f);
  return std::fclose(f) == 0;
}
}  // namespace

int main(int argc, char **argv) {
  const int mhz = argc > 1 ? std::atoi(argv[1]) : 0, seconds = argc > 2 ? std::atoi(argv[2]) : 5;
  const std::string picture = argc > 3 ? argv[3] : "";
  std::string path, error;
  for (const Adapter &a : list_adapters()) {
    std::printf("%s %04x:%04x%s\n", a.key().c_str(), a.vid, a.pid, a.c5() ? " ESP32" : "");
    if (a.c5()) path = a.serial;
  }
  if (path.empty()) return std::printf("no ESP32 plugged in\n"), 1;
  std::unique_ptr<ByteLink> link = open_serial(path, error);
  if (!link) return std::printf("not opened: %s\n", error.c_str()), 1;

  std::mutex m;
  std::vector<uint8_t> last;
  int width = 0, height = 0, strips = 0;
  C5Receiver c5(std::move(link),
                [&](const kp::Frame &f) {
                  const std::lock_guard l(m);
                  ++strips;
                  if (!f.finished()) return;
                  width = f.width, height = f.height;
                  last.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
                  f.copy_rows(last.data(), 0, height);
                },
                {});
  auto began = Clock::now();
  error = c5.start();
  if (!error.empty()) return std::printf("not started: %s\n", error.c_str()), 1;
  std::printf("started in %lld ms\n", since(began));
  if (mhz > 0) {
    c5.watch(mhz * 1e6, false);
  } else {
    began = Clock::now();
    c5.scan(0, false);
    while (c5.status().mode == RadioStatus::Mode::Scan && since(began) < 60000)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const RadioStatus st = c5.status();
    std::printf("scanned in %lld ms, %zu found\n", since(began), st.pilots.size());
    for (const auto &p : st.pilots)
      std::printf("  %.0f MHz %s, sync %.0f dB\n", p.found.mhz, p.found.name.c_str(), static_cast<double>(p.found.snr_db));
  }
  for (int s = 0; s < seconds; ++s) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const RadioStatus st = c5.status();
    std::printf("%.0f MHz %s %.1f fps, sync %.0f dB, level %.1f, gain %d, chip %d%% busy, %lld hiccups, %lld rows left out, %s\n",
                st.watch_hz / 1e6, st.video.locked ? st.video.std.c_str() : "no video", st.video.fps, st.c5->sync_db,
                st.c5->level, st.c5->gain, st.c5->load, static_cast<long long>(st.c5->late),
                static_cast<long long>(st.c5->rows_left_out), st.rx_state.c_str());
  }
  const std::lock_guard l(m);
  std::printf("%d strips of picture\n", strips);
  if (!picture.empty() && !last.empty() && !write_picture(picture, last, width, height)) return 1;
  return 0;
}
