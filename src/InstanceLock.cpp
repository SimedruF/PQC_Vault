#include "InstanceLock.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#ifdef _WIN32

InstanceLock::InstanceLock(const std::filesystem::path& file) {
    // No sharing: a second open fails for as long as this handle exists.
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        handle_ = handle;
        status_ = Status::Acquired;
    } else if (GetLastError() == ERROR_SHARING_VIOLATION) {
        status_ = Status::Busy;
    }
}

InstanceLock::~InstanceLock() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

#else

InstanceLock::InstanceLock(const std::filesystem::path& file) {
    fd_ = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd_ < 0) {
        return;
    }
    int result = 0;
    do {
        result = flock(fd_, LOCK_EX | LOCK_NB);
    } while (result != 0 && errno == EINTR);
    if (result == 0) {
        status_ = Status::Acquired;
    } else if (errno == EWOULDBLOCK) {
        status_ = Status::Busy;
    }
}

// The file stays: deleting it would let two instances lock different files.
InstanceLock::~InstanceLock() {
    if (fd_ >= 0) {
        close(fd_);
    }
}

#endif
