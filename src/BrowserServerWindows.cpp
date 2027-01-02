// The transport on Windows: a named pipe that only this user can open.

#ifdef _WIN32

#include "BrowserPipe.h"

#include <array>
#include <vector>

#include "BrowserServerImpl.h"

namespace {

using BrowserPipe::Handle;

struct PipeServer final : BrowserServer::Impl {
    enum class Operation { None, Connect, Read, Write };

    // One place for a client. It exists for as long as the server runs and is used again.
    // id is 0 while nobody is connected.
    struct Instance : Connection {
        Handle pipe;
        Handle event;
        OVERLAPPED io{};
        Operation operation = Operation::None; // Started and not finished yet
        bool leaving = false;                  // Only waits for the client to read and close
        std::array<char, 4096> buffer{};
    };

    Handle wakeup;
    std::array<Instance, BrowserServer::MAX_CONNECTIONS> instances;

    ~PipeServer() override {
        StopThread();
        for (auto& instance : instances) {
            Close(instance);
        }
    }

    void Wake() const override { SetEvent(wakeup.Get()); }

    bool Open(std::string& error) override {
        const std::wstring user = BrowserPipe::CurrentUser();
        const std::wstring name = options.pipe.empty() ? BrowserPipe::Name(user) : options.pipe;
        // Only this user, without inherited rules, and no program of low integrity, such as
        // the process in which a browser shows a page.
        const std::wstring rules =
            L"O:" + user + L"D:P(A;;GRGW;;;" + user + L")S:(ML;;NW;;;ME)";
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (user.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(
                                rules.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
            error = "The browser pipe could not be protected.";
            return false;
        }
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
        wakeup.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        bool opened = wakeup.IsValid();
        DWORD reason = ERROR_SUCCESS;
        // All places are taken from the start, so nobody can add another one. The first one
        // fails if the name is already used.
        for (std::size_t i = 0; opened && i < instances.size(); ++i) {
            instances[i].event.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            instances[i].pipe.Reset(CreateNamedPipeW(
                name.c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
                    (i == 0 ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                static_cast<DWORD>(instances.size()),
                static_cast<DWORD>(instances[i].buffer.size()),
                static_cast<DWORD>(instances[i].buffer.size()), 0, &attributes));
            reason = instances[i].pipe.IsValid() ? ERROR_SUCCESS : GetLastError();
            opened = instances[i].event.IsValid() && instances[i].pipe.IsValid();
        }
        LocalFree(descriptor);
        if (!opened) {
            error = reason == ERROR_ACCESS_DENIED || reason == ERROR_PIPE_BUSY
                        ? "Another PQC Wallet already serves the browser."
                        : "The browser pipe could not be opened.";
        }
        return opened;
    }

    // Returns only after the system no longer uses the memory of the connection. What the
    // client has not read is lost.
    static void Close(Instance& instance) {
        if (instance.operation != Operation::None) {
            DWORD count = 0;
            CancelIoEx(instance.pipe.Get(), &instance.io);
            GetOverlappedResult(instance.pipe.Get(), &instance.io, &count, TRUE);
            instance.operation = Operation::None;
        }
        if (instance.pipe.IsValid()) {
            DisconnectNamedPipe(instance.pipe.Get());
        }
        SecureMemory::Cleanse(instance.buffer.data(), instance.buffer.size());
        instance.FinishWriting();
        instance.close_after_write = false;
        instance.leaving = false;
        instance.id = 0;
    }

    // Starts an operation. Its event is set when it is finished, also if that is at once.
    static bool Begin(Instance& instance, Operation operation, std::size_t missing = 0) {
        instance.io = {};
        instance.io.hEvent = instance.event.Get();
        ResetEvent(instance.event.Get());
        const HANDLE pipe = instance.pipe.Get();
        BOOL done = FALSE;
        if (operation == Operation::Connect) {
            done = ConnectNamedPipe(pipe, &instance.io);
        } else if (operation == Operation::Read) {
            done = ReadFile(pipe, instance.buffer.data(),
                            static_cast<DWORD>(std::min(instance.buffer.size(), missing)),
                            nullptr, &instance.io);
        } else {
            done = WriteFile(pipe, instance.output.data() + instance.sent,
                             static_cast<DWORD>(instance.output.size() - instance.sent),
                             nullptr, &instance.io);
        }
        if (!done && GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        instance.operation = operation;
        return true;
    }

    void Listen(Instance& instance) {
        if (Begin(instance, Operation::Connect)) {
            return;
        }
        if (GetLastError() == ERROR_PIPE_CONNECTED) {
            instance.id = next_id++; // Arrived before the call
        } else {
            DisconnectNamedPipe(instance.pipe.Get()); // Came and left; tried again later
        }
    }

    // Uses the result of the operation, if it is finished. Returns false on failure.
    bool Collect(Instance& instance) {
        DWORD count = 0;
        if (instance.operation == Operation::None) {
            return true;
        }
        if (!GetOverlappedResult(instance.pipe.Get(), &instance.io, &count, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) {
                return true;
            }
            instance.operation = Operation::None;
            return false;
        }
        switch (std::exchange(instance.operation, Operation::None)) {
            case Operation::Connect:
                instance.id = next_id++;
                break;
            case Operation::Read:
                instance.Received(instance.buffer.data(), count, options);
                SecureMemory::Cleanse(instance.buffer.data(), count);
                break;
            case Operation::Write:
                instance.sent += count;
                break;
            case Operation::None:
                break;
        }
        return true;
    }

    // Starts whatever the connection needs next. Returns false if it must be closed.
    bool Advance(Instance& instance) {
        std::size_t missing = 0;
        if (instance.state == State::Reading && instance.NeedsInput(options, missing)) {
            return Begin(instance, Operation::Read, missing);
        }
        if (instance.state == State::Writing) {
            if (instance.sent < instance.output.size()) {
                return Begin(instance, Operation::Write);
            }
            if (!instance.close_after_write) {
                instance.FinishWriting();
                return Advance(instance);
            }
            instance.leaving = true; // Closing now would take the reply away from the client
        }
        // No operation is running that would notice a client that leaves.
        return PeekNamedPipe(instance.pipe.Get(), nullptr, 0, nullptr, nullptr, nullptr) != 0;
    }

    void Serve(Instance& instance) {
        bool open = Collect(instance);
        if (open && instance.operation == Operation::None && instance.id != 0) {
            open = Advance(instance);
        }
        if (open && Clock::now() >= instance.deadline) {
            open = instance.Expire(options) && Advance(instance);
        }
        if (!open) {
            Close(instance);
        }
        if (instance.id == 0 && instance.operation == Operation::None) {
            Listen(instance);
            if (instance.id != 0 && !Advance(instance)) {
                Close(instance);
            }
        }
    }

    void Run() override {
        std::vector<HANDLE> waiting;
        while (true) {
            waiting = {wakeup.Get()};
            bool timed = false;
            {
                const std::lock_guard<std::mutex> guard(mutex);
                if (stopping) {
                    return;
                }
                for (auto& instance : instances) {
                    Serve(instance);
                    if (instance.operation != Operation::None) {
                        waiting.push_back(instance.event.Get());
                    }
                    timed = timed || instance.operation == Operation::None ||
                            instance.deadline != Clock::time_point::max();
                }
            }
            if (WaitForMultipleObjects(static_cast<DWORD>(waiting.size()), waiting.data(), FALSE,
                                       timed ? TICK_MILLISECONDS : INFINITE) == WAIT_FAILED) {
                Sleep(TICK_MILLISECONDS);
            }
        }
    }

    Connection* Find(std::uint64_t id) override {
        for (auto& instance : instances) {
            if (id != 0 && instance.id == id) {
                return &instance;
            }
        }
        return nullptr;
    }
    Connection* FindQueued() override {
        for (auto& instance : instances) {
            if (instance.state == State::Queued) {
                return &instance;
            }
        }
        return nullptr;
    }
    void CloseReplies(std::uint64_t keep) override {
        for (auto& instance : instances) {
            if (instance.state == State::Writing && instance.id != keep) {
                Close(instance);
            }
        }
    }
};

} // namespace

std::unique_ptr<BrowserServer::Impl> BrowserServer::Impl::Create() {
    return std::make_unique<PipeServer>();
}

#endif
