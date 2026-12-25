// Prints what the benchmarks need to record: timer facts and the core layout.
#include <algorithm>
#include <cstdio>

#include "itch/platform.hpp"

static bool is_first_thread_of_p_core(const std::vector<unsigned>& p_cores, unsigned cpu) {
    return std::find(p_cores.begin(), p_cores.end(), cpu) != p_cores.end();
}

int main() {
    itch::BenchCpus bench;
    itch::BenchCpuResult result = itch::bench_cpus_from_env(bench);
    bool bench_ok = (result == itch::BenchCpuResult::Ok);

    // Timer cost differs between P-cores and E-cores, so measure on the CPU
    // the benchmark producer will use. If the CPUs are unusable, measure
    // wherever the thread happens to run and say so.
    bool pinned = false;
    if (bench_ok) {
        pinned = itch::pin_current_thread(bench.producer);
    }
    itch::TimerInfo info = itch::calibrate_timer();

    std::printf("steady_clock smallest step : %.0f ns\n", info.steady_clock_tick_ns);
    std::printf("invariant TSC              : %s\n", info.invariant_tsc ? "yes" : "no");
    std::printf("ticks per ns (calibrated)  : %.4f\n", info.ticks_per_ns);
    if (pinned) {
        std::printf("timer overhead (median)    : %.1f ns per read pair, measured on CPU %u\n",
                    info.overhead_ns, bench.producer);
    } else {
        std::printf("timer overhead (median)    : %.1f ns per read pair, NOT pinned\n",
                    info.overhead_ns);
    }
    std::printf("logical CPUs               : %u\n", itch::logical_cpu_count());

    std::vector<unsigned> cpus = itch::physical_performance_cpus();
    std::printf("physical performance cores :");
    for (std::size_t i = 0; i < cpus.size(); i++) {
        std::printf(" %u", cpus[i]);
    }
    std::printf("  (one logical CPU per core)\n");

    if (!bench_ok) {
        std::printf("bench CPUs                 : UNUSABLE, %s\n", itch::bench_cpu_result_text(result));
        std::printf("                             this machine has logical CPUs 0 to %u.\n",
                    itch::logical_cpu_count() - 1);
        std::printf("                             Defaults are 2 and 4. Set ITCH_PRODUCER_CPU and\n");
        std::printf("                             ITCH_CONSUMER_CPU to two different CPUs.\n");
        return 1;
    }
    if (!pinned) {
        std::printf("bench CPUs                 : CPU %u exists but pinning to it failed\n", bench.producer);
        return 1;
    }
    std::printf("bench CPUs                 : producer %u (%s), consumer %u (%s)\n",
                bench.producer,
                is_first_thread_of_p_core(cpus, bench.producer) ? "P-core" : "NOT a first P-core thread",
                bench.consumer,
                is_first_thread_of_p_core(cpus, bench.consumer) ? "P-core" : "NOT a first P-core thread");
    return 0;
}
