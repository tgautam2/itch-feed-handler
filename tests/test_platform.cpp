#include <gtest/gtest.h>

#include <algorithm>

#include "itch/platform.hpp"

using itch::BenchCpuResult;
using itch::BenchCpus;
using itch::CoreInfo;

namespace {

// Made-up layouts. None of these depend on the machine running the tests.
//
// Hybrid with SMT on the fast cores, like this laptop:
//   four P-cores with two threads each (0..7), four E-cores (8..11).
std::vector<CoreInfo> hybrid_layout() {
    std::vector<CoreInfo> cores;
    cores.push_back({1, 0x003});
    cores.push_back({1, 0x00C});
    cores.push_back({1, 0x030});
    cores.push_back({1, 0x0C0});
    cores.push_back({0, 0x100});
    cores.push_back({0, 0x200});
    cores.push_back({0, 0x400});
    cores.push_back({0, 0x800});
    return cores;
}

// Four identical cores with SMT, no E-cores.
std::vector<CoreInfo> smt_only_layout() {
    std::vector<CoreInfo> cores;
    cores.push_back({0, 0x03});
    cores.push_back({0, 0x0C});
    cores.push_back({0, 0x30});
    cores.push_back({0, 0xC0});
    return cores;
}

// Two cores, no SMT, no E-cores. Too small for the default CPUs 2 and 4.
std::vector<CoreInfo> tiny_layout() {
    std::vector<CoreInfo> cores;
    cores.push_back({0, 0x1});
    cores.push_back({0, 0x2});
    return cores;
}

}  // namespace

// ---- Timer: runs anywhere ---------------------------------------------------

TEST(Timer, TicksNeverGoBackwardsOnOneThread) {
    std::uint64_t previous = itch::read_ticks();
    for (int i = 0; i < 1000; i++) {
        std::uint64_t current = itch::read_ticks();
        EXPECT_GE(current, previous);
        previous = current;
    }
}

TEST(Timer, CalibrationGivesSaneNumbers) {
    itch::TimerInfo info = itch::calibrate_timer();
    // Any real CPU counts between 0.1 and 10 ticks per ns.
    EXPECT_GT(info.ticks_per_ns, 0.1);
    EXPECT_LT(info.ticks_per_ns, 10.0);
    EXPECT_GE(info.overhead_ns, 0.0);
    // Reading the timer must be far cheaper than one microsecond.
    EXPECT_LT(info.overhead_ns, 1000.0);
}

// ---- Core selection: pure logic, made-up layouts ------------------------------

TEST(SelectPerformanceCpus, HybridLayoutKeepsFirstThreadOfEachPCore) {
    std::vector<unsigned> cpus = itch::select_performance_cpus(hybrid_layout());
    std::vector<unsigned> expected = {0, 2, 4, 6};
    EXPECT_EQ(cpus, expected);
}

TEST(SelectPerformanceCpus, NoEfficiencyCoresMeansEveryCoreCounts) {
    std::vector<unsigned> cpus = itch::select_performance_cpus(smt_only_layout());
    std::vector<unsigned> expected = {0, 2, 4, 6};
    EXPECT_EQ(cpus, expected);
}

TEST(SelectPerformanceCpus, NoSmtGivesEveryCpu) {
    std::vector<unsigned> cpus = itch::select_performance_cpus(tiny_layout());
    std::vector<unsigned> expected = {0, 1};
    EXPECT_EQ(cpus, expected);
}

TEST(SelectPerformanceCpus, EmptyLayoutGivesEmptyResult) {
    EXPECT_TRUE(itch::select_performance_cpus({}).empty());
}

TEST(SelectPerformanceCpus, ResultIsSortedEvenIfInputIsNot) {
    std::vector<CoreInfo> cores;
    cores.push_back({1, 0x30});
    cores.push_back({1, 0x03});
    cores.push_back({1, 0x0C});
    std::vector<unsigned> expected = {0, 2, 4};
    EXPECT_EQ(itch::select_performance_cpus(cores), expected);
}

TEST(SelectPerformanceCpus, SkipsCoresWithAnEmptyMask) {
    std::vector<CoreInfo> cores;
    cores.push_back({1, 0x0});
    cores.push_back({1, 0x4});
    std::vector<unsigned> expected = {2};
    EXPECT_EQ(itch::select_performance_cpus(cores), expected);
}

// ---- Bench CPU parsing: pure logic, machine size passed in ---------------------

TEST(BenchCpus, DefaultsAreTwoAndFour) {
    BenchCpus cpus;
    EXPECT_EQ(cpus.producer, 2u);
    EXPECT_EQ(cpus.consumer, 4u);
}

TEST(BenchCpus, MissingTextKeepsDefaults) {
    BenchCpus cpus;
    cpus.producer = 0;
    cpus.consumer = 1;
    ASSERT_EQ(itch::parse_bench_cpus(nullptr, nullptr, 12, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(cpus.producer, 2u);
    EXPECT_EQ(cpus.consumer, 4u);
}

TEST(BenchCpus, ParsesOverrides) {
    BenchCpus cpus;
    ASSERT_EQ(itch::parse_bench_cpus("0", "6", 12, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(cpus.producer, 0u);
    EXPECT_EQ(cpus.consumer, 6u);
}

TEST(BenchCpus, OneOverrideKeepsTheOtherDefault) {
    BenchCpus cpus;
    ASSERT_EQ(itch::parse_bench_cpus("5", nullptr, 12, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(cpus.producer, 5u);
    EXPECT_EQ(cpus.consumer, 4u);
}

TEST(BenchCpus, RejectsTextThatIsNotAPlainNumber) {
    BenchCpus cpus;
    EXPECT_EQ(itch::parse_bench_cpus("abc", "4", 12, cpus), BenchCpuResult::NotANumber);
    EXPECT_EQ(itch::parse_bench_cpus("-1", "4", 12, cpus), BenchCpuResult::NotANumber);
    EXPECT_EQ(itch::parse_bench_cpus("2x", "4", 12, cpus), BenchCpuResult::NotANumber);
    EXPECT_EQ(itch::parse_bench_cpus("", "4", 12, cpus), BenchCpuResult::NotANumber);
    EXPECT_EQ(itch::parse_bench_cpus("2", " 4", 12, cpus), BenchCpuResult::NotANumber);
}

TEST(BenchCpus, RejectsSameCpu) {
    BenchCpus cpus;
    EXPECT_EQ(itch::parse_bench_cpus("3", "3", 12, cpus), BenchCpuResult::SameCpu);
}

TEST(BenchCpus, RangeFollowsTheMachineSizePassedIn) {
    BenchCpus cpus;
    EXPECT_EQ(itch::parse_bench_cpus("2", "4", 12, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(itch::parse_bench_cpus("2", "4", 5, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(itch::parse_bench_cpus("2", "4", 4, cpus), BenchCpuResult::OutOfRange);
    EXPECT_EQ(itch::parse_bench_cpus("12", "1", 12, cpus), BenchCpuResult::OutOfRange);
}

TEST(BenchCpus, DefaultsAreRangeCheckedOnSmallMachines) {
    // A two CPU machine cannot use the default CPU 2 or CPU 4.
    BenchCpus cpus;
    EXPECT_EQ(itch::parse_bench_cpus(nullptr, nullptr, 2, cpus), BenchCpuResult::OutOfRange);
    EXPECT_EQ(itch::parse_bench_cpus("0", "1", 2, cpus), BenchCpuResult::Ok);
}

TEST(BenchCpus, NeverAcceptsSixtyFourOrMoreEvenOnABigMachine) {
    BenchCpus cpus;
    EXPECT_EQ(itch::parse_bench_cpus("64", "1", 128, cpus), BenchCpuResult::OutOfRange);
    EXPECT_EQ(itch::parse_bench_cpus("63", "1", 128, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(itch::parse_bench_cpus("99999999999", "1", 128, cpus), BenchCpuResult::NotANumber);
}

TEST(BenchCpus, FailedParseLeavesOutputUntouched) {
    BenchCpus cpus;
    cpus.producer = 7;
    cpus.consumer = 9;
    EXPECT_NE(itch::parse_bench_cpus("2", "2", 12, cpus), BenchCpuResult::Ok);
    EXPECT_NE(itch::parse_bench_cpus("x", "2", 12, cpus), BenchCpuResult::Ok);
    EXPECT_NE(itch::parse_bench_cpus("2", "40", 12, cpus), BenchCpuResult::Ok);
    EXPECT_EQ(cpus.producer, 7u);
    EXPECT_EQ(cpus.consumer, 9u);
}

TEST(BenchCpus, EveryResultHasText) {
    EXPECT_STRNE(itch::bench_cpu_result_text(BenchCpuResult::Ok), "unknown");
    EXPECT_STRNE(itch::bench_cpu_result_text(BenchCpuResult::NotANumber), "unknown");
    EXPECT_STRNE(itch::bench_cpu_result_text(BenchCpuResult::OutOfRange), "unknown");
    EXPECT_STRNE(itch::bench_cpu_result_text(BenchCpuResult::SameCpu), "unknown");
}

// ---- Real hardware: runs on any machine, asserts only what is always true --------

TEST(Machine, ReportsAtLeastOneCpu) {
    EXPECT_GE(itch::logical_cpu_count(), 1u);
}

TEST(Machine, PerformanceCoresAreDistinctAndInRange) {
    std::vector<unsigned> cpus = itch::physical_performance_cpus();
    ASSERT_FALSE(cpus.empty());
    for (std::size_t i = 0; i < cpus.size(); i++) {
        EXPECT_LT(cpus[i], itch::logical_cpu_count());
    }
    std::vector<unsigned> sorted = cpus;
    std::sort(sorted.begin(), sorted.end());
    EXPECT_EQ(std::adjacent_find(sorted.begin(), sorted.end()), sorted.end());
}

TEST(Machine, CanPinToFirstPerformanceCore) {
    std::vector<unsigned> cpus = itch::physical_performance_cpus();
    ASSERT_FALSE(cpus.empty());
    EXPECT_TRUE(itch::pin_current_thread(cpus[0]));
}

TEST(Machine, RejectsAbsurdCpuIndex) {
    EXPECT_FALSE(itch::pin_current_thread(100000));
}

// ---- Real hardware: needs a specific kind of machine, skipped otherwise ----------

TEST(MachineNeedsHybridCpu, EfficiencyCoresAreNotInThePerformanceList) {
    std::vector<CoreInfo> cores = itch::read_core_layout();
    unsigned best = 0;
    unsigned worst = ~0u;
    for (std::size_t i = 0; i < cores.size(); i++) {
        best = std::max(best, cores[i].efficiency_class);
        worst = std::min(worst, cores[i].efficiency_class);
    }
    if (cores.empty() || best == worst) {
        GTEST_SKIP() << "this machine has one core class only, so there are no E-cores to check";
    }

    std::vector<unsigned> p_cpus = itch::physical_performance_cpus();
    for (std::size_t i = 0; i < cores.size(); i++) {
        if (cores[i].efficiency_class == best) {
            continue;
        }
        for (unsigned bit = 0; bit < 64; bit++) {
            if ((cores[i].mask >> bit) & 1u) {
                EXPECT_EQ(std::find(p_cpus.begin(), p_cpus.end(), bit), p_cpus.end())
                    << "E-core CPU " << bit << " was listed as a P-core";
            }
        }
    }
}

TEST(MachineNeedsCpusTwoAndFour, DefaultsAreDistinctPerformanceCores) {
    std::vector<unsigned> p_cpus = itch::physical_performance_cpus();
    BenchCpus defaults;
    bool has_both = std::find(p_cpus.begin(), p_cpus.end(), defaults.producer) != p_cpus.end() &&
                    std::find(p_cpus.begin(), p_cpus.end(), defaults.consumer) != p_cpus.end();
    if (!has_both) {
        GTEST_SKIP() << "default benchmark CPUs 2 and 4 are not both the first thread of a "
                        "P-core on this machine (it has "
                     << itch::logical_cpu_count() << " logical CPUs)";
    }
    EXPECT_NE(defaults.producer, defaults.consumer);
}
