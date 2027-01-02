#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "BrowserTransport.h"

// Carries messages between local programs of this user and the main thread, over a
// Unix socket or, on Windows, a named pipe. Reading and writing happen on a separate thread; the contents are
// decided by BrowserService. Available on Linux and Windows.
class BrowserServer {
public:
    struct Message {
        std::uint64_t connection = 0;
        std::string text;
    };

    struct Options {
        std::filesystem::path directory; // Empty: $XDG_RUNTIME_DIR/pqcwallet
        std::wstring pipe;               // Windows, for tests. Empty: the pipe of this user
        // Linux only. Each one also gets a socket. They must exist; one that is not safe is skipped.
        std::vector<std::filesystem::path> extra_directories;
        std::function<void()> wake;      // Called from the other thread for a new message
        // Time to finish sending a message, or to read a reply.
        std::chrono::milliseconds transfer_timeout{5000};
        // Time in which the main thread has to accept a message.
        std::chrono::milliseconds queue_timeout{10000};
    };

    static constexpr std::size_t MAX_CONNECTIONS = 4;
    static constexpr const char* SOCKET_NAME = BrowserTransport::SOCKET_NAME;

    BrowserServer();
    ~BrowserServer();
    BrowserServer(const BrowserServer&) = delete;
    BrowserServer& operator=(const BrowserServer&) = delete;

    static bool IsSupported();
    // The directories that browser_bridge/install.sh created for browsers installed as
    // a snap, which cannot reach $XDG_RUNTIME_DIR.
    static std::vector<std::filesystem::path> SnapDirectories(const std::filesystem::path& home);

    bool Start(Options options, std::string& error);
    void Stop();
    bool IsRunning() const { return impl_ != nullptr; }
    // True if a directory of Options::extra_directories could not be used.
    bool HasSkippedDirectory() const;

    // Main thread. Each message taken must be answered with Reply(), unless the
    // connection has been closed meanwhile. One connection has one message at a time.
    bool Take(Message& message);
    void Reply(std::uint64_t connection, std::string text);
    bool IsConnected(std::uint64_t connection) const;

    // Erases replies that were not sent completely and closes their connections,
    // except for one. Call when the vault is locked.
    void DropReplies(std::uint64_t keep = 0);

    struct Impl; // Defined in BrowserServerImpl.h

private:
    std::unique_ptr<Impl> impl_;
};
