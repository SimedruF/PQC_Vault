#ifdef _WIN32

#include "BrowserPipe.h"

#include <algorithm>

#include "BridgeSystem.h"

namespace {

using BrowserPipe::Handle;
using Clock = std::chrono::steady_clock;

constexpr DWORD CHECK_MILLISECONDS = 100;
// All the places of PQC Wallet can be taken for a moment.
constexpr std::chrono::seconds BUSY_TIMEOUT{2};

// The system reports it only when asked; the browser closes its side to end the bridge.
bool IsClosed(HANDLE pipe) {
    return !PeekNamedPipe(pipe, nullptr, 0, nullptr, nullptr, nullptr) &&
           (GetLastError() == ERROR_BROKEN_PIPE || GetLastError() == ERROR_PIPE_NOT_CONNECTED ||
            GetLastError() == ERROR_NO_DATA);
}

class PipeWallet final : public BridgeSystem::Wallet {
public:
    PipeWallet(Handle pipe, Handle event) : pipe_(std::move(pipe)), event_(std::move(event)) {}
    ~PipeWallet() override { BridgeSystem::Erase(&first_, sizeof(first_)); }

    bool Send(const char* data, std::size_t size) override {
        const auto deadline = Clock::now() + BridgeSystem::TRANSFER_TIMEOUT;
        while (size > 0) {
            OVERLAPPED io = Operation();
            const BOOL done = WriteFile(pipe_.Get(), data, static_cast<DWORD>(size), nullptr, &io);
            DWORD count = 0;
            if (Finish(io, done, deadline, false, count) != Answer::Ready) {
                return false;
            }
            data += count;
            size -= count;
        }
        return true;
    }

    // Takes the first byte of the reply, because only reading can wait without a delay.
    Answer Wait() override {
        OVERLAPPED io = Operation();
        const BOOL done = ReadFile(pipe_.Get(), &first_, 1, nullptr, &io);
        DWORD count = 0;
        const Answer answer =
            Finish(io, done, Clock::now() + BridgeSystem::REPLY_TIMEOUT, true, count);
        has_first_ = answer == Answer::Ready && count == 1;
        return answer == Answer::Ready && !has_first_ ? Answer::Lost : answer;
    }

    bool Receive(char* data, std::size_t size) override {
        if (size > 0 && std::exchange(has_first_, false)) {
            *data++ = first_;
            --size;
        }
        const auto deadline = Clock::now() + BridgeSystem::TRANSFER_TIMEOUT;
        while (size > 0) {
            OVERLAPPED io = Operation();
            const BOOL done = ReadFile(pipe_.Get(), data, static_cast<DWORD>(size), nullptr, &io);
            DWORD count = 0;
            if (Finish(io, done, deadline, false, count) != Answer::Ready) {
                return false;
            }
            data += count;
            size -= count;
        }
        return true;
    }

private:
    OVERLAPPED Operation() const {
        OVERLAPPED io{};
        io.hEvent = event_.Get();
        ResetEvent(event_.Get());
        return io;
    }

    // Waits for an operation that was started. Returns only after the system no longer uses
    // its memory.
    Answer Finish(OVERLAPPED& io, BOOL done, Clock::time_point deadline, bool watch_browser,
                  DWORD& count) const {
        if (!done && GetLastError() != ERROR_IO_PENDING) {
            return Answer::Lost;
        }
        Answer stopped = Answer::Ready;
        while (stopped == Answer::Ready) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - Clock::now()).count();
            const auto pause =
                std::clamp<long long>(left, 0, watch_browser ? CHECK_MILLISECONDS : left + 1);
            if (WaitForSingleObject(event_.Get(), static_cast<DWORD>(pause)) == WAIT_OBJECT_0) {
                break;
            }
            if (left <= 0) {
                stopped = Answer::Lost;
            } else if (watch_browser && IsClosed(GetStdHandle(STD_INPUT_HANDLE))) {
                stopped = Answer::BrowserGone;
            }
        }
        if (stopped != Answer::Ready) {
            CancelIoEx(pipe_.Get(), &io);
        }
        const BOOL finished = GetOverlappedResult(pipe_.Get(), &io, &count, TRUE);
        return stopped != Answer::Ready ? stopped : finished ? Answer::Ready : Answer::Lost;
    }

    Handle pipe_;
    Handle event_;
    char first_ = 0;
    bool has_first_ = false;
};

} // namespace

namespace BridgeSystem {

// A crash must not show a window or write this memory to a report.
void Prepare() { SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); }

void Erase(void* data, std::size_t size) { SecureZeroMemory(data, size); }

bool ReadFromBrowser(char* data, std::size_t size) {
    while (size > 0) {
        DWORD count = 0;
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), data, static_cast<DWORD>(size), &count,
                      nullptr) || count == 0) {
            return false;
        }
        data += count;
        size -= count;
    }
    return true;
}

bool WriteToBrowser(const char* data, std::size_t size) {
    while (size > 0) {
        DWORD count = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), data, static_cast<DWORD>(size), &count,
                       nullptr)) {
            return false;
        }
        data += count;
        size -= count;
    }
    return true;
}

std::unique_ptr<Wallet> Connect() {
    const std::wstring user = BrowserPipe::CurrentUser();
    if (user.empty()) {
        return nullptr;
    }
    const std::wstring name = BrowserPipe::Name(user);
    const auto deadline = Clock::now() + BUSY_TIMEOUT;
    while (true) {
        // The other side may learn who connects, but not act in the name of this user.
        Handle pipe(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                OPEN_EXISTING,
                                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT |
                                    SECURITY_IDENTIFICATION,
                                nullptr));
        if (pipe.IsValid()) {
            Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!event.IsValid() || !BrowserPipe::IsOwnedBy(pipe.Get(), user)) {
                return nullptr;
            }
            return std::make_unique<PipeWallet>(std::move(pipe), std::move(event));
        }
        if (GetLastError() != ERROR_PIPE_BUSY || Clock::now() >= deadline) {
            return nullptr;
        }
        WaitNamedPipeW(name.c_str(), CHECK_MILLISECONDS);
    }
}

} // namespace BridgeSystem

#endif
