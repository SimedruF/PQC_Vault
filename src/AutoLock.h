#pragma once

#include <optional>
#include <string>

// Why an open session ended without the user logging out.
enum class LockReason { Manual, Inactivity, Suspend, ScreenLock };

const char* LockMessage(LockReason reason);

// Decides when an unattended session must be locked. It holds no secrets and does
// not depend on the interface, so it can be tested with simulated clocks.
class AutoLock {
public:
    static constexpr int DEFAULT_MINUTES = 10;
    static constexpr int MIN_MINUTES = 1;
    static constexpr int MAX_MINUTES = 120;

    // Seconds from two clocks that differ only by the time spent suspended.
    struct Clocks {
        double awake = 0.0;
        double elapsed = 0.0;
    };
    static Clocks Now();

    // Whole minutes within the limits; anything else gives the default.
    static int ParseMinutes(const std::string& text);

    explicit AutoLock(const Clocks& now) : last_activity_(now), last_check_(now) {}

    // Call once per loop, before RecordActivity(): input that arrives after the
    // limit has passed must not keep the session open.
    std::optional<LockReason> Check(const Clocks& now, int idle_minutes);
    void RecordActivity(const Clocks& now) { last_activity_ = now; }
    double SecondsLeft(const Clocks& now, int idle_minutes) const;

private:
    Clocks last_activity_;
    Clocks last_check_;
};
