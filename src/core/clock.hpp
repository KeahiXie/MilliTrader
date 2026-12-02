#pragma once
// Two clocks, used for two different jobs.
//
//   wall_clock_ns()       CLOCK_REALTIME. "What time is it?" Stamped on every
//                         received frame, so frames from two venues (and two
//                         machines, with chrony keeping them in sync) can be
//                         merged in receive order. Can jump if NTP steps it.
//   monotonic_ns()        CLOCK_MONOTONIC. "How long did that take?" Never
//                         jumps; used only for latency measurement.
//
// Both go through the vDSO on Linux, so a call is ~20-40 ns and never enters
// the kernel.
//
// The trading engine itself never calls either one for a decision: "now" for
// the engine is the timestamp on the event it is processing (timers arrive as
// events too). That is what makes a journal replay produce the exact same
// decisions. The engine reads monotonic_ns() only to time its own hops for
// the stats thread, which does not affect any decision.

#include <cstdint>
#include <ctime>
#include <string>

namespace mt {

inline int64_t wall_clock_ns() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

inline int64_t monotonic_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

inline constexpr int64_t kNanosPerMilli = 1'000'000;
inline constexpr int64_t kNanosPerSecond = 1'000'000'000;

// Hint to the CPU that we are in a spin-wait loop. On x86 this is PAUSE,
// on ARM it is YIELD: it saves power and, on hyper-threaded cores, gives
// the sibling thread the execution resources while we wait.
inline void cpu_relax() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#endif
}

// "2026-11-11T20:45:00.123Z" (UTC, millisecond precision).
std::string format_utc_iso8601(int64_t wall_ns);
// "2026-11-11" and "20" for building hourly file paths (UTC).
std::string utc_date(int64_t wall_ns);
std::string utc_hour(int64_t wall_ns);
// Parses "2026-11-12T01:45:00Z" or with fractional seconds; returns 0 on failure.
int64_t parse_utc_iso8601(const std::string& text);

}  // namespace mt
