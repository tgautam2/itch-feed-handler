#include "itch/platform.hpp"

#include <algorithm>
#include <cstdlib>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace itch {

namespace {

std::uint64_t steady_ns() {
    auto since_start = std::chrono::steady_clock::now().time_since_epoch();
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(since_start);
    return static_cast<std::uint64_t>(ns.count());
}

bool has_invariant_tsc() {
    // CPUID leaf 0x80000007, EDX bit 8 means the counter rate never changes.
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, static_cast<int>(0x80000000));
    if (static_cast<unsigned>(regs[0]) < 0x80000007u) {
        return false;
    }
    __cpuid(regs, static_cast<int>(0x80000007));
    return (regs[3] & (1 << 8)) != 0;
}

// Accepts only plain decimal digits, so "2x" and "-1" are rejected.
bool parse_unsigned(const char* text, unsigned& value) {
    if (text == nullptr || text[0] == '\0') {
        return false;
    }
    unsigned long total = 0;
    for (int i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
        total = total * 10 + static_cast<unsigned long>(text[i] - '0');
        if (total > 100000ul) {
            return false;
        }
    }
    value = static_cast<unsigned>(total);
    return true;
}

}  // namespace

TimerInfo calibrate_timer() {
    TimerInfo info;
    info.invariant_tsc = has_invariant_tsc();

    // Smallest nonzero step of steady_clock.
    std::uint64_t smallest = ~static_cast<std::uint64_t>(0);
    for (int i = 0; i < 20000; i++) {
        std::uint64_t first = steady_ns();
        std::uint64_t second = steady_ns();
        while (second == first) {
            second = steady_ns();
        }
        smallest = std::min(smallest, second - first);
    }
    info.steady_clock_tick_ns = static_cast<double>(smallest);

    // Ratio of cycle counter ticks to wall time over a 100 ms window. A long
    // window makes the 100 ns clock error at each end negligible.
    std::uint64_t start_ns = steady_ns();
    std::uint64_t start_ticks = read_ticks();
    while (steady_ns() - start_ns < 100000000ull) {
    }
    std::uint64_t end_ns = steady_ns();
    std::uint64_t end_ticks = read_ticks();
    info.ticks_per_ns = static_cast<double>(end_ticks - start_ticks) /
                        static_cast<double>(end_ns - start_ns);

    // Cost of reading the timer twice in a row. Latencies we report should be
    // read next to this number. The median ignores interrupts.
    std::vector<std::uint64_t> deltas;
    deltas.reserve(10000);
    for (int i = 0; i < 10000; i++) {
        std::uint64_t first = read_ticks();
        std::uint64_t second = read_ticks();
        deltas.push_back(second - first);
    }
    std::sort(deltas.begin(), deltas.end());
    info.overhead_ns = static_cast<double>(deltas[deltas.size() / 2]) / info.ticks_per_ns;
    return info;
}

bool pin_current_thread(unsigned cpu_index) {
    // The mask has one bit per logical CPU, so 64 is the limit for this call.
    if (cpu_index >= 64) {
        return false;
    }
    DWORD_PTR mask = static_cast<DWORD_PTR>(1) << cpu_index;
    DWORD_PTR previous = SetThreadAffinityMask(GetCurrentThread(), mask);
    return previous != 0;
}

unsigned logical_cpu_count() {
    unsigned n = std::thread::hardware_concurrency();
    if (n == 0) {
        return 1;
    }
    return n;
}

std::vector<CoreInfo> read_core_layout() {
    std::vector<CoreInfo> cores;
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    if (bytes == 0) {
        return cores;
    }
    std::vector<unsigned char> buffer(bytes);
    auto* first = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore, first, &bytes)) {
        return cores;
    }
    for (DWORD offset = 0; offset < bytes;) {
        auto* item = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
        offset += item->Size;
        CoreInfo core;
        core.efficiency_class = item->Processor.EfficiencyClass;
        core.mask = static_cast<std::uint64_t>(item->Processor.GroupMask[0].Mask);
        cores.push_back(core);
    }
    return cores;
}

std::vector<unsigned> select_performance_cpus(const std::vector<CoreInfo>& cores) {
    std::vector<unsigned> result;

    // Higher efficiency class means a faster core. Find the highest class first.
    unsigned best_class = 0;
    for (std::size_t i = 0; i < cores.size(); i++) {
        best_class = std::max(best_class, cores[i].efficiency_class);
    }

    // Then take the lowest set bit of each core's mask in that class. With
    // SMT that is the first hardware thread, and its sibling is skipped.
    for (std::size_t i = 0; i < cores.size(); i++) {
        if (cores[i].efficiency_class != best_class) {
            continue;
        }
        for (unsigned bit = 0; bit < 64; bit++) {
            if ((cores[i].mask >> bit) & 1u) {
                result.push_back(bit);
                break;
            }
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<unsigned> physical_performance_cpus() {
    return select_performance_cpus(read_core_layout());
}

const char* bench_cpu_result_text(BenchCpuResult result) {
    switch (result) {
        case BenchCpuResult::Ok:
            return "ok";
        case BenchCpuResult::NotANumber:
            return "a CPU value is not a plain non-negative number";
        case BenchCpuResult::OutOfRange:
            return "a CPU number does not exist on this machine";
        case BenchCpuResult::SameCpu:
            return "producer and consumer must use different CPUs";
    }
    return "unknown";
}

BenchCpuResult parse_bench_cpus(const char* producer_text, const char* consumer_text,
                                unsigned logical_cpu_total, BenchCpus& out) {
    BenchCpus parsed;
    if (producer_text != nullptr && !parse_unsigned(producer_text, parsed.producer)) {
        return BenchCpuResult::NotANumber;
    }
    if (consumer_text != nullptr && !parse_unsigned(consumer_text, parsed.consumer)) {
        return BenchCpuResult::NotANumber;
    }
    unsigned limit = std::min(logical_cpu_total, 64u);
    if (parsed.producer >= limit || parsed.consumer >= limit) {
        return BenchCpuResult::OutOfRange;
    }
    if (parsed.producer == parsed.consumer) {
        return BenchCpuResult::SameCpu;
    }
    out = parsed;
    return BenchCpuResult::Ok;
}

BenchCpuResult bench_cpus_from_env(BenchCpus& out) {
    // _dupenv_s is the MSVC safe replacement for getenv. It allocates the
    // string, so it must be freed.
    char* producer = nullptr;
    char* consumer = nullptr;
    size_t length = 0;
    _dupenv_s(&producer, &length, "ITCH_PRODUCER_CPU");
    _dupenv_s(&consumer, &length, "ITCH_CONSUMER_CPU");

    BenchCpuResult result = parse_bench_cpus(producer, consumer, logical_cpu_count(), out);

    std::free(producer);
    std::free(consumer);
    return result;
}

}  // namespace itch
