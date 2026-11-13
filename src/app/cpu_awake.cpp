#include "cpu_awake.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {
std::vector<std::thread> g_threads;
int g_cores_now = -1;
std::atomic<bool> g_stop{false};
std::atomic<int> g_duty{50};

void lowest_priority() {
#if defined(__linux__)
    sched_param sp{};
    sp.sched_priority = 0;
    if (pthread_setschedparam(pthread_self(), SCHED_IDLE, &sp) != 0)         // not allowed: at least the lowest nice level
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
#endif
}

void run(int pin) {                                                           // pin >= 0: keep this thread on that core
    using clk = std::chrono::steady_clock;
    lowest_priority();
#if defined(__linux__)
    if (pin >= 0) {
        cpu_set_t set;  CPU_ZERO(&set);  CPU_SET(pin, &set);
        pthread_setaffinity_np(pthread_self(), sizeof set, &set);
    }
#endif
    volatile unsigned sink = 1;
    constexpr int PERIOD_US = 10000;
    while (!g_stop.load(std::memory_order_relaxed)) {
        const int busy_us = PERIOD_US * g_duty.load(std::memory_order_relaxed) / 100;
        const auto t0 = clk::now();
        for (;;) {                                                                // busy: plain arithmetic, the clock is read every 256 rounds
            for (int i = 0; i < 256; ++i) sink = sink * 1664525u + 1013904223u;
            if (std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count() >= busy_us) break;
            if (g_stop.load(std::memory_order_relaxed)) return;
        }
        if (busy_us < PERIOD_US) std::this_thread::sleep_for(std::chrono::microseconds(PERIOD_US - busy_us));
    }
}
}  // namespace

int cpu_awake_core_count() { return std::max(1, (int)std::thread::hardware_concurrency()); }

void cpu_awake_update(bool on, int duty_percent, int cores) {
    g_duty.store(std::clamp(duty_percent, 10, 100), std::memory_order_relaxed);
    const int hw = cpu_awake_core_count();
    const int want = cores <= 0 || cores >= hw ? hw : std::min(cores, 8);
    const bool all = want == hw;
    if (!on) { if (!g_threads.empty()) cpu_awake_stop();  return; }
    if (!g_threads.empty() && want == g_cores_now) return;
    if (!g_threads.empty()) cpu_awake_stop();
    g_stop = false;
    g_cores_now = want;
    for (int i = 0; i < want; ++i) g_threads.emplace_back(run, all ? i : -1);
}

void cpu_awake_stop() {
    if (g_threads.empty()) return;
    g_stop = true;
    for (auto& t : g_threads) t.join();
    g_threads.clear();
    g_cores_now = -1;
}

bool cpu_awake_running() { return !g_threads.empty(); }
