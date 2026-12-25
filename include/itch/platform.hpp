#pragma once
// Windows only. All OS and CPU specific code lives behind this header, so the
// rest of the project does not include windows.h or intrinsics.
#include <chrono>
#include <cstdint>
#include <vector>

#include <intrin.h>

namespace itch {

// ---- Timing ----------------------------------------------------------------
// steady_clock ticks every 100 ns on Windows, which is too coarse for
// latencies of a few hundred ns. rdtscp reads the CPU cycle counter instead.
//
// Two fences are needed to time a block of code:
//   rdtscp  waits until all earlier instructions have finished, so the work
//           we are timing is not still in flight when the counter is read.
//   lfence  stops later instructions from starting until rdtscp has read the
//           counter. Without it the CPU may begin the next work early, and
//           that work would be missing from the measured interval.
inline std::uint64_t read_ticks() {
    unsigned int aux = 0;
    std::uint64_t ticks = __rdtscp(&aux);
    _mm_lfence();
    return ticks;
}

struct TimerInfo {
    double ticks_per_ns = 1.0;        // measured against steady_clock
    double overhead_ns = 0.0;         // median cost of one back-to-back read pair
    double steady_clock_tick_ns = 0;  // smallest step steady_clock showed
    bool invariant_tsc = false;       // true if the counter rate is constant
};

// Takes about 100 ms. Call once at startup, from the thread that will time.
TimerInfo calibrate_timer();

inline double ticks_to_ns(std::uint64_t ticks, const TimerInfo& info) {
    return static_cast<double>(ticks) / info.ticks_per_ns;
}

// ---- Threads and CPUs ------------------------------------------------------
// Pins the calling thread to one logical CPU. Returns false if the OS refused.
bool pin_current_thread(unsigned cpu_index);

// Number of logical CPUs the OS reports, at least 1.
unsigned logical_cpu_count();

// One physical core as the OS describes it. `mask` has one bit per logical CPU
// of that core, and a higher efficiency_class means a faster core.
struct CoreInfo {
    unsigned efficiency_class = 0;
    std::uint64_t mask = 0;
};

// Asks the OS for the real core layout. Empty if the query fails.
std::vector<CoreInfo> read_core_layout();

// Pure function, so it can be tested with made-up layouts. Keeps the cores of
// the highest efficiency class and returns the first logical CPU of each, so
// the SMT sibling is left out. The result is sorted.
std::vector<unsigned> select_performance_cpus(const std::vector<CoreInfo>& cores);

// select_performance_cpus applied to the real machine.
std::vector<unsigned> physical_performance_cpus();

// CPUs for the two benchmark threads. The defaults are 2 and 4: each is the
// first thread of its own P-core on this machine, and CPU 0 is left alone
// because Windows tends to run interrupt work there.
struct BenchCpus {
    unsigned producer = 2;
    unsigned consumer = 4;
};

enum class BenchCpuResult {
    Ok,
    NotANumber,  // empty, signed, or has trailing characters
    OutOfRange,  // a CPU number is not below logical_cpu_total (or is 64 or more)
    SameCpu,     // producer and consumer would share one CPU
};

const char* bench_cpu_result_text(BenchCpuResult result);

// Pure function: the machine size is a parameter, never read from the OS. A
// null text keeps that CPU's default, and the default is range checked too.
// On any result other than Ok, `out` is left untouched.
BenchCpuResult parse_bench_cpus(const char* producer_text, const char* consumer_text,
                                unsigned logical_cpu_total, BenchCpus& out);

// Reads ITCH_PRODUCER_CPU and ITCH_CONSUMER_CPU and checks them against the
// real machine.
BenchCpuResult bench_cpus_from_env(BenchCpus& out);

}  // namespace itch
