// The transport on Linux: Unix sockets that only this user can open.

#ifdef __linux__

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "BrowserServerImpl.h"
#include "InstanceLock.h"

namespace {

class Descriptor {
public:
    explicit Descriptor(int fd = -1) : fd_(fd) {}
    ~Descriptor() { Reset(); }
    Descriptor(Descriptor&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Descriptor& operator=(Descriptor&& other) noexcept {
        if (this != &other) Reset(std::exchange(other.fd_, -1));
        return *this;
    }
    void Reset(int fd = -1) {
        if (fd_ >= 0) close(fd_);
        fd_ = fd;
    }
    int Get() const { return fd_; }

private:
    int fd_;
};

// Opens a directory that belongs to this user and closes it to everyone else.
Descriptor OpenDirectory(const std::filesystem::path& directory) {
    Descriptor opened(open(directory.c_str(),
                           O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    struct stat info{};
    if (opened.Get() >= 0 &&
        (fstat(opened.Get(), &info) != 0 || info.st_uid != getuid() ||
         ((info.st_mode & 0777U) != 0700U && fchmod(opened.Get(), 0700) != 0))) {
        opened.Reset();
    }
    return opened;
}

// The bridge connects with the full path.
bool CanBeReached(const std::filesystem::path& directory) {
    return (directory / BrowserTransport::SOCKET_NAME).string().size() <
           sizeof(sockaddr_un::sun_path);
}

// A listening socket, removed when it is closed. A snap can replace its directories at any
// time, so everything is done relative to the open directory and follows no links.
struct Listener {
    Descriptor directory;
    Descriptor fd;

    Listener() = default;
    Listener(Listener&&) = default;
    Listener& operator=(Listener&&) = delete;
    ~Listener() {
        if (fd.Get() >= 0) {
            unlinkat(directory.Get(), BrowserTransport::SOCKET_NAME, 0);
        }
    }

    bool Open(Descriptor opened) {
        directory = std::move(opened);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const std::string path = "/proc/self/fd/" + std::to_string(directory.Get()) + "/" +
                                 BrowserTransport::SOCKET_NAME;
        if (directory.Get() < 0 || path.size() >= sizeof(address.sun_path) ||
            (unlinkat(directory.Get(), BrowserTransport::SOCKET_NAME, 0) != 0 &&
             errno != ENOENT)) {
            return false;
        }
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        Descriptor created(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
        // The mode set before bind() is the one that the file receives.
        if (created.Get() < 0 || fchmod(created.Get(), 0600) != 0 ||
            bind(created.Get(), reinterpret_cast<const sockaddr*>(&address),
                 sizeof(address)) != 0) {
            return false;
        }
        fd = std::move(created);
        return listen(fd.Get(), static_cast<int>(BrowserServer::MAX_CONNECTIONS)) == 0;
    }
};

bool IsSameUser(int fd) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
           size == sizeof(peer) && peer.uid == getuid();
}

struct SocketServer final : BrowserServer::Impl {
    struct Client : Connection {
        Descriptor fd;
    };

    std::unique_ptr<InstanceLock> lock;
    std::vector<Listener> listeners; // Destroyed before the lock
    Descriptor wakeup;
    std::vector<Client> clients;

    ~SocketServer() override { StopThread(); }

    void Wake() const override {
        const std::uint64_t one = 1;
        // Fails only if the counter is full, and then the thread is awake anyway.
        [[maybe_unused]] const ssize_t written = write(wakeup.Get(), &one, sizeof(one));
    }

    bool Open(std::string& error) override {
        std::filesystem::path directory = options.directory;
        if (directory.empty()) {
            const char* runtime = std::getenv("XDG_RUNTIME_DIR");
            if (runtime == nullptr || runtime[0] != '/') {
                error = "XDG_RUNTIME_DIR is not set.";
                return false;
            }
            directory = std::filesystem::path(runtime) / BrowserTransport::DIRECTORY_NAME;
        }
        if (!CanBeReached(directory)) {
            error = "The socket path is too long.";
            return false;
        }
        if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) {
            error = "The socket directory could not be created.";
            return false;
        }
        Descriptor opened = OpenDirectory(directory);
        if (opened.Get() < 0) {
            error = "The socket directory is not private to this user.";
            return false;
        }
        // While the lock is held, a socket found in any of the directories was left by a
        // crash.
        lock = std::make_unique<InstanceLock>(directory / "browser.lock");
        if (lock->GetStatus() != InstanceLock::Status::Acquired) {
            error = lock->GetStatus() == InstanceLock::Status::Busy
                        ? "Another PQC Wallet already serves the browser."
                        : "The socket directory cannot be used.";
            return false;
        }
        wakeup.Reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
        if (wakeup.Get() < 0 || !Listen(std::move(opened))) {
            error = "The socket could not be opened.";
            return false;
        }
        for (const auto& extra : options.extra_directories) {
            skipped = !CanBeReached(extra) || !Listen(OpenDirectory(extra)) || skipped;
        }
        return true;
    }

    bool Listen(Descriptor directory) {
        Listener listener;
        if (!listener.Open(std::move(directory))) {
            return false;
        }
        listeners.push_back(std::move(listener));
        return true;
    }

    void Accept(const Listener& listener) {
        while (true) {
            Descriptor fd(accept4(listener.fd.Get(), nullptr, nullptr,
                                  SOCK_CLOEXEC | SOCK_NONBLOCK));
            if (fd.Get() < 0) {
                return;
            }
            if (clients.size() < BrowserServer::MAX_CONNECTIONS && IsSameUser(fd.Get())) {
                Client client;
                client.id = next_id++;
                client.fd = std::move(fd);
                clients.push_back(std::move(client));
            }
        }
    }

    // Returns false if the connection must be closed.
    bool Read(Client& client) {
        std::size_t missing = 0;
        while (client.NeedsInput(options, missing)) {
            char buffer[4096];
            const ssize_t count =
                recv(client.fd.Get(), buffer, std::min(sizeof(buffer), missing), 0);
            if (count > 0) {
                client.Received(buffer, static_cast<std::size_t>(count), options);
                SecureMemory::Cleanse(buffer);
            } else if (count == 0 || errno != EINTR) {
                return count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
            }
        }
        return true;
    }

    bool Write(Client& client) {
        while (client.sent < client.output.size()) {
            const ssize_t count = send(client.fd.Get(), client.output.data() + client.sent,
                                       client.output.size() - client.sent, MSG_NOSIGNAL);
            if (count >= 0) {
                client.sent += static_cast<std::size_t>(count);
            } else if (errno != EINTR) {
                return errno == EAGAIN || errno == EWOULDBLOCK;
            }
        }
        client.FinishWriting();
        return !client.close_after_write;
    }

    bool Serve(Client& client, short events) {
        if ((events & (POLLERR | POLLNVAL)) != 0) {
            return false;
        }
        if (client.state == State::Reading && (events & (POLLIN | POLLHUP)) != 0 &&
            !Read(client)) {
            return false;
        }
        if (client.state == State::Writing && !Write(client)) {
            return false;
        }
        if ((events & POLLHUP) != 0) {
            return false;
        }
        return Clock::now() < client.deadline || client.Expire(options);
    }

    void Run() override {
        std::vector<pollfd> waiting;
        std::vector<std::uint64_t> ids;
        while (true) {
            waiting = {{wakeup.Get(), POLLIN, 0}};
            for (const auto& listener : listeners) {
                waiting.push_back({listener.fd.Get(), POLLIN, 0});
            }
            const std::size_t first = waiting.size();
            ids.clear();
            bool timed = false;
            {
                const std::lock_guard<std::mutex> guard(mutex);
                if (stopping) {
                    return;
                }
                for (const auto& client : clients) {
                    // Hang-up is always reported, also while an answer is awaited.
                    const short events = client.state == State::Reading   ? POLLIN
                                         : client.state == State::Writing ? POLLOUT
                                                                          : 0;
                    waiting.push_back({client.fd.Get(), events, 0});
                    ids.push_back(client.id);
                    timed = timed || client.deadline != Clock::time_point::max();
                }
            }
            if (poll(waiting.data(), waiting.size(), timed ? TICK_MILLISECONDS : -1) < 0 &&
                errno != EINTR) {
                std::this_thread::sleep_for(std::chrono::milliseconds(TICK_MILLISECONDS));
                continue;
            }
            std::uint64_t ignored = 0;
            [[maybe_unused]] const ssize_t drained =
                read(wakeup.Get(), &ignored, sizeof(ignored));

            const std::lock_guard<std::mutex> guard(mutex);
            for (std::size_t i = 0; i < ids.size(); ++i) {
                const auto client = Locate(ids[i]);
                if (client != clients.end() && !Serve(*client, waiting[first + i].revents)) {
                    clients.erase(client);
                }
            }
            for (std::size_t i = 0; i < listeners.size(); ++i) {
                if ((waiting[i + 1].revents & POLLIN) != 0) {
                    Accept(listeners[i]);
                }
            }
        }
    }

    std::vector<Client>::iterator Locate(std::uint64_t id) {
        return std::find_if(clients.begin(), clients.end(),
                            [id](const auto& client) { return client.id == id; });
    }
    Connection* Find(std::uint64_t id) override {
        const auto client = Locate(id);
        return client != clients.end() ? &*client : nullptr;
    }
    Connection* FindQueued() override {
        for (auto& client : clients) {
            if (client.state == State::Queued) {
                return &client;
            }
        }
        return nullptr;
    }
    void CloseReplies(std::uint64_t keep) override {
        clients.erase(std::remove_if(clients.begin(), clients.end(),
                                     [keep](const auto& client) {
                                         return client.state == State::Writing &&
                                                client.id != keep;
                                     }),
                      clients.end());
    }
};

} // namespace

std::unique_ptr<BrowserServer::Impl> BrowserServer::Impl::Create() {
    return std::make_unique<SocketServer>();
}

std::vector<std::filesystem::path> BrowserServer::SnapDirectories(
    const std::filesystem::path& home) {
    std::vector<std::filesystem::path> directories;
    for (const char* browser : {"chromium", "brave"}) {
        const auto directory =
            home / "snap" / browser / "common" / BrowserTransport::DIRECTORY_NAME;
        std::error_code ignored;
        if (home.is_absolute() && std::filesystem::exists(directory, ignored)) {
            directories.push_back(directory);
        }
    }
    return directories;
}

#endif
