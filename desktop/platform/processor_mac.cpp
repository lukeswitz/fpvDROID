#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "platform/processor.h"
#include "platform/program_name_mac.h"

namespace kp::desk {

namespace {

double tick_seconds() {
  int translated = 0;
  size_t n = sizeof translated;
  if (sysctlbyname("sysctl.proc_translated", &translated, &n, nullptr, 0) == 0 && translated) return 1. / 24e6;
  mach_timebase_info_data_t t{};
  return mach_timebase_info(&t) == KERN_SUCCESS && t.denom ? 1e-9 * t.numer / t.denom : 1e-9;
}

}  // namespace

unsigned long this_process() { return static_cast<unsigned long>(getpid()); }

ProcessorLook look_at_processor() {
  static const host_t host = mach_host_self();
  static const double tick = tick_seconds(), whole_tick = 1. / static_cast<double>(sysconf(_SC_CLK_TCK));
  ProcessorLook look;
  host_cpu_load_info_data_t all{};
  mach_msg_type_number_t n = HOST_CPU_LOAD_INFO_COUNT;
  if (host_statistics(host, HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&all), &n) != KERN_SUCCESS) return look;
  for (const natural_t t : all.cpu_ticks) look.all += t * whole_tick;
  look.idle = all.cpu_ticks[CPU_STATE_IDLE] * whole_tick;

  std::vector<pid_t> pids(static_cast<size_t>(std::max(proc_listallpids(nullptr, 0), 0)) + 64);
  const int there = proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  pids.resize(static_cast<size_t>(std::max(there, 0)));
  for (const pid_t pid : pids) {
    proc_taskallinfo p{};
    if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &p, sizeof p) != sizeof p) continue;
    std::string file = program_file(program_path(static_cast<unsigned long>(pid)));
    if (file.empty()) file = p.pbsd.pbi_name[0] ? p.pbsd.pbi_name : p.pbsd.pbi_comm;
    look.programs.push_back({static_cast<unsigned long>(pid), p.pbsd.pbi_ppid,
                             p.pbsd.pbi_start_tvsec * 1'000'000 + p.pbsd.pbi_start_tvusec, std::move(file),
                             static_cast<double>(p.ptinfo.pti_total_user + p.ptinfo.pti_total_system) * tick});
  }
  return look;
}

}  // namespace kp::desk
