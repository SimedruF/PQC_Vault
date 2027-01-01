#include "AutoLock.h"

#include <algorithm>
#include <charconv>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

namespace {

// The two clocks are read one after the other, so small differences are normal.
constexpr double SUSPEND_THRESHOLD_SECONDS = 2.0;

#ifndef _WIN32
double ReadClock(clockid_t id) {
    timespec value{};
    clock_gettime(id, &value);
    return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_nsec) * 1e-9;
}
#endif

} // namespace

const char* LockMessage(LockReason reason) {
    switch (reason) {
        case LockReason::Inactivity: return "Locked after inactivity.";
        case LockReason::Suspend: return "Locked because the computer was suspended.";
        case LockReason::ScreenLock: return "Locked together with the screen.";
        case LockReason::Manual: break;
    }
    return "The vault is locked.";
}

AutoLock::Clocks AutoLock::Now() {
#if defined(_WIN32)
    ULONGLONG unbiased = 0; // 100 ns units, without the time spent suspended
    QueryUnbiasedInterruptTime(&unbiased);
    return {static_cast<double>(unbiased) * 1e-7,
            static_cast<double>(GetTickCount64()) * 1e-3};
#elif defined(__APPLE__)
    return {ReadClock(CLOCK_UPTIME_RAW), ReadClock(CLOCK_MONOTONIC)};
#elif defined(CLOCK_BOOTTIME)
    return {ReadClock(CLOCK_MONOTONIC), ReadClock(CLOCK_BOOTTIME)};
#else
    const double now = ReadClock(CLOCK_MONOTONIC);
    return {now, now};
#endif
}

int AutoLock::ParseMinutes(const std::string& text) {
    int minutes = 0;
    const char* end = text.data() + text.size();
    const auto [parsed, error] = std::from_chars(text.data(), end, minutes);
    return error == std::errc() && parsed == end && minutes >= MIN_MINUTES &&
                   minutes <= MAX_MINUTES
               ? minutes
               : DEFAULT_MINUTES;
}

std::optional<LockReason> AutoLock::Check(const Clocks& now, int idle_minutes) {
    const double suspended = (now.elapsed - last_check_.elapsed) -
                             (now.awake - last_check_.awake);
    last_check_ = now;
    std::optional<LockReason> reason;
    if (suspended > SUSPEND_THRESHOLD_SECONDS) {
        reason = LockReason::Suspend;
    } else if (SecondsLeft(now, idle_minutes) <= 0.0) {
        reason = LockReason::Inactivity;
    }
    if (reason) {
        last_activity_ = now;
    }
    return reason;
}

double AutoLock::SecondsLeft(const Clocks& now, int idle_minutes) const {
    const int minutes = std::clamp(idle_minutes, MIN_MINUTES, MAX_MINUTES);
    return minutes * 60.0 - (now.elapsed - last_activity_.elapsed);
}
