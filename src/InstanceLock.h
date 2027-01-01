#pragma once

#include <filesystem>

// Held while the application runs, so that one data directory is never opened by
// two instances. The system releases it even if the application crashes.
class InstanceLock {
public:
    enum class Status {
        Acquired,
        Busy,        // Another instance holds the lock
        Unavailable  // The lock file cannot be used, e.g. in a read-only directory
    };

    explicit InstanceLock(const std::filesystem::path& file);
    ~InstanceLock();

    InstanceLock(const InstanceLock&) = delete;
    InstanceLock& operator=(const InstanceLock&) = delete;

    Status GetStatus() const { return status_; }

private:
    Status status_ = Status::Unavailable;
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};
