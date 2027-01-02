#ifdef __linux__

#include <array>
#include <cerrno>
#include <csignal>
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

#include "BridgeSystem.h"
#include "BrowserTransport.h"

namespace {

using Clock = std::chrono::steady_clock;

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
    const timeval timeout{BridgeSystem::TRANSFER_TIMEOUT.count(), 0};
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
int ConnectToWallet() {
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

class SocketWallet final : public BridgeSystem::Wallet {
public:
    explicit SocketWallet(int fd) : fd_(fd) {}
    ~SocketWallet() override { close(fd_); }
    SocketWallet(const SocketWallet&) = delete;
    SocketWallet& operator=(const SocketWallet&) = delete;

    bool Send(const char* data, std::size_t size) override { return WriteAll(fd_, data, size); }
    bool Receive(char* data, std::size_t size) override { return ReadAll(fd_, data, size); }

    Answer Wait() override {
        const auto deadline = Clock::now() + BridgeSystem::REPLY_TIMEOUT;
        while (true) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - Clock::now());
            if (left.count() <= 0) {
                return Answer::Lost;
            }
            // Without requested events, only a closed or failed descriptor is reported.
            std::array<pollfd, 3> waiting{{{fd_, POLLIN, 0},
                                           {STDIN_FILENO, 0, 0},
                                           {STDOUT_FILENO, 0, 0}}};
            if (poll(waiting.data(), waiting.size(), static_cast<int>(left.count())) < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return Answer::Lost;
            }
            if (waiting[1].revents != 0 || waiting[2].revents != 0) {
                return Answer::BrowserGone;
            }
            if (waiting[0].revents != 0) {
                return Answer::Ready;
            }
        }
    }

private:
    int fd_;
};

} // namespace

namespace BridgeSystem {

void Prepare() {
    std::signal(SIGPIPE, SIG_IGN);
    // No core dumps, and other programs of this user cannot read this memory.
    prctl(PR_SET_DUMPABLE, 0);
}

void Erase(void* data, std::size_t size) { explicit_bzero(data, size); }

bool ReadFromBrowser(char* data, std::size_t size) { return ReadAll(STDIN_FILENO, data, size); }

bool WriteToBrowser(const char* data, std::size_t size) {
    return WriteAll(STDOUT_FILENO, data, size);
}

std::unique_ptr<Wallet> Connect() {
    const int fd = ConnectToWallet();
    return fd >= 0 ? std::make_unique<SocketWallet>(fd) : nullptr;
}

} // namespace BridgeSystem

#endif
