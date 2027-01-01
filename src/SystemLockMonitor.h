#pragma once

#include <memory>
#include <optional>

#include "AutoLock.h"

// Reports that the desktop is locking the screen or that the computer is about to
// suspend. Uses D-Bus on Linux; elsewhere, or without libdbus, it reports nothing
// and a suspend is still noticed by AutoLock after the computer resumes.
class SystemLockMonitor {
public:
    SystemLockMonitor();
    ~SystemLockMonitor();

    SystemLockMonitor(const SystemLockMonitor&) = delete;
    SystemLockMonitor& operator=(const SystemLockMonitor&) = delete;

    // True if the application was built with support for these signals.
    static bool IsSupported();

    // Returns the next pending reason to lock. Never blocks.
    std::optional<LockReason> Poll();

    // The system is asked to delay a suspend until the secrets are erased. Call
    // this once Poll() has been handled. Does nothing if no suspend is pending.
    void AllowSuspend();

    // True while a suspend would wait for AllowSuspend().
    bool HoldsSuspendDelay() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
