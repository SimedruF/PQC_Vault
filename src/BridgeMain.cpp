// pqcwallet-bridge: started by the browser for the PQC Wallet extension. It copies
// messages between the browser (standard input and output) and the local socket of
// PQC Wallet. It does not read their contents, open the vault or keep anything.
//
// Nothing else may be written to standard output: it would corrupt the protocol.

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include <poll.h>
#include <sys/auxv.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "BrowserTransport.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t HEADER_BYTES = sizeof(std::uint32_t);
// Longer than the time in which PQC Wallet waits for the user's approval.
constexpr std::chrono::seconds REPLY_TIMEOUT{90};
constexpr time_t TRANSFER_TIMEOUT_SECONDS = 5;

constexpr std::string_view BAD_REQUEST = R"({"v":1,"ok":false,"error":"bad_request"})";
constexpr std::string_view NOT_RUNNING = R"({"v":1,"ok":false,"error":"not_running"})";
// The request was sent, but its result is not known.
constexpr std::string_view CONNECTION_LOST =
    R"({"v":1,"ok":false,"error":"connection_lost"})";

enum class Result { Ok, NotRunning, ConnectionLost, BrowserGone };

// One message in either direction. It can hold a password, so it is always erased.
struct Frame {
    std::array<char, HEADER_BYTES + BrowserTransport::MAX_MESSAGE_BYTES> bytes{};
    std::size_t size = 0;

    // Reads the length. Returns false if no valid message can follow.
    bool SetSizeFromHeader() {
        std::uint32_t length = 0;
        std::memcpy(&length, bytes.data(), HEADER_BYTES);
        if (length == 0 || length > BrowserTransport::MAX_MESSAGE_BYTES) {
            return false;
        }
        size = HEADER_BYTES + length;
        return true;
    }
    void Assign(std::string_view text) {
        const auto length = static_cast<std::uint32_t>(text.size());
        std::memcpy(bytes.data(), &length, HEADER_BYTES);
        std::memcpy(bytes.data() + HEADER_BYTES, text.data(), text.size());
        size = HEADER_BYTES + text.size();
    }
    void Erase() {
        explicit_bzero(bytes.data(), bytes.size());
        size = 0;
    }
};

bool ReadAll(int fd, char* data, std::size_t size) {
    while (size > 0) {
        const ssize_t count = read(fd, data, size);
        if (count > 0) {
            data += count;
            size -= static_cast<std::size_t>(count);
        } else if (count == 0 || errno != EINTR) {
            return false;
        }
    }
    return true;
}

bool WriteAll(int fd, const char* data, std::size_t size) {
    while (size > 0) {
        const ssize_t count = write(fd, data, size);
        if (count >= 0) {
            data += count;
            size -= static_cast<std::size_t>(count);
        } else if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

int ConnectTo(const std::string& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) {
        return -1;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    const timeval timeout{TRANSFER_TIMEOUT_SECONDS, 0};
    ucred peer{};
    socklen_t size = sizeof(peer);
    // Messages can hold passwords: send them only to a program of the same user.
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || peer.uid != getuid()) {
        close(fd);
        return -1;
    }
    return fd;
}

// Returns a connected socket, or -1 if PQC Wallet is not available.
int Connect() {
    // The copy installed for a snap browser has the socket next to it. The variables of the
    // snap are not used: programs started from another snap inherit them.
    const auto* program = reinterpret_cast<const char*>(getauxval(AT_EXECFN));
    if (program != nullptr && program[0] == '/') {
        const std::string_view path(program);
        const int fd = ConnectTo(std::string(path.substr(0, path.rfind('/') + 1)) +
                                 BrowserTransport::SOCKET_NAME);
        if (fd >= 0) {
            return fd;
        }
    }
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (runtime == nullptr || runtime[0] != '/') {
        return -1;
    }
    return ConnectTo(std::string(runtime) + "/" + BrowserTransport::DIRECTORY_NAME + "/" +
                     BrowserTransport::SOCKET_NAME);
}

// Waits for the reply, which may depend on the user. If the browser closes its side
// meanwhile, the connection is dropped and PQC Wallet withdraws its question.
Result WaitForReply(int fd) {
    const auto deadline = Clock::now() + REPLY_TIMEOUT;
    while (true) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - Clock::now());
        if (left.count() <= 0) {
            return Result::ConnectionLost;
        }
        // Without requested events, only a closed or failed descriptor is reported.
        std::array<pollfd, 3> waiting{{{fd, POLLIN, 0},
                                       {STDIN_FILENO, 0, 0},
                                       {STDOUT_FILENO, 0, 0}}};
        if (poll(waiting.data(), waiting.size(), static_cast<int>(left.count())) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return Result::ConnectionLost;
        }
        if (waiting[1].revents != 0 || waiting[2].revents != 0) {
            return Result::BrowserGone;
        }
        if (waiting[0].revents != 0) {
            return Result::Ok;
        }
    }
}

// Replaces the request in the frame with its reply. A new connection is used for each
// message: an idle browser takes no place, and a restarted PQC Wallet is found again.
Result Exchange(Frame& frame) {
    const int fd = Connect();
    if (fd < 0) {
        return Result::NotRunning;
    }
    // Not repeated after a failure: the request may have been carried out.
    const bool sent = WriteAll(fd, frame.bytes.data(), frame.size);
    frame.Erase();
    Result result = sent ? WaitForReply(fd) : Result::ConnectionLost;
    if (result == Result::Ok &&
        (!ReadAll(fd, frame.bytes.data(), HEADER_BYTES) || !frame.SetSizeFromHeader() ||
         !ReadAll(fd, frame.bytes.data() + HEADER_BYTES, frame.size - HEADER_BYTES))) {
        result = Result::ConnectionLost;
    }
    close(fd);
    return result;
}

bool Reply(Frame& frame) {
    const bool written = WriteAll(STDOUT_FILENO, frame.bytes.data(), frame.size);
    frame.Erase();
    return written;
}

} // namespace

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    // No core dumps, and other programs of this user cannot read this memory.
    prctl(PR_SET_DUMPABLE, 0);

    static Frame frame;
    // The browser ends the program by closing its side.
    while (ReadAll(STDIN_FILENO, frame.bytes.data(), HEADER_BYTES)) {
        if (!frame.SetSizeFromHeader()) {
            // The start of the next message is unknown, so this is the last reply.
            frame.Assign(BAD_REQUEST);
            Reply(frame);
            return EXIT_FAILURE;
        }
        if (!ReadAll(STDIN_FILENO, frame.bytes.data() + HEADER_BYTES,
                     frame.size - HEADER_BYTES)) {
            break;
        }
        const Result result = Exchange(frame);
        if (result == Result::BrowserGone) {
            break;
        }
        if (result != Result::Ok) {
            frame.Erase();
            frame.Assign(result == Result::NotRunning ? NOT_RUNNING : CONNECTION_LOST);
        }
        if (!Reply(frame)) {
            break;
        }
    }
    frame.Erase();
    return EXIT_SUCCESS;
}
