#include "BrowserServer.h"

#ifdef __linux__

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "BrowserProtocol.h"
#include "InstanceLock.h"
#include "SecureMemory.h"

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t HEADER_BYTES = sizeof(std::uint32_t);
constexpr int TICK_MILLISECONDS = 200;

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

// The directory must belong to this user and be closed to everyone else.
bool PrepareDirectory(const std::filesystem::path& directory, std::string& error) {
    if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) {
        error = "The socket directory could not be created.";
        return false;
    }
    const Descriptor opened(open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
                                                        O_CLOEXEC));
    struct stat info{};
    if (opened.Get() < 0 || fstat(opened.Get(), &info) != 0 || info.st_uid != getuid() ||
        ((info.st_mode & 0777U) != 0700U && fchmod(opened.Get(), 0700) != 0)) {
        error = "The socket directory is not private to this user.";
        return false;
    }
    return true;
}

bool IsSameUser(int fd) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
           size == sizeof(peer) && peer.uid == getuid();
}

} // namespace

struct BrowserServer::Impl {
    enum class State { Reading, Queued, Taken, Writing };

    struct Connection {
        std::uint64_t id = 0;
        Descriptor fd;
        State state = State::Reading;
        std::string input;  // Length and message; exactly one message at a time
        std::string output;
        std::size_t sent = 0;
        bool close_after_write = false;
        Clock::time_point deadline = Clock::time_point::max();

        Connection() = default;
        Connection(Connection&&) = default;
        Connection& operator=(Connection&& other) noexcept {
            Erase();
            id = other.id;
            fd = std::move(other.fd);
            state = other.state;
            input = std::move(other.input);
            output = std::move(other.output);
            sent = other.sent;
            close_after_write = other.close_after_write;
            deadline = other.deadline;
            return *this;
        }
        ~Connection() { Erase(); }
        void Erase() {
            SecureMemory::Cleanse(input);
            SecureMemory::Cleanse(output);
            input.clear();
            output.clear();
        }
    };

    Options options;
    std::filesystem::path socket_path;
    std::unique_ptr<InstanceLock> lock;
    bool bound = false;
    Descriptor listener;
    Descriptor wakeup;
    std::thread thread;

    mutable std::mutex mutex; // Protects everything below
    std::vector<Connection> connections;
    std::uint64_t next_id = 1;
    bool stopping = false;

    ~Impl() {
        {
            const std::lock_guard<std::mutex> guard(mutex);
            stopping = true;
        }
        if (thread.joinable()) {
            Wake();
            thread.join();
        }
        // Only the holder of the lock may remove the socket of this directory.
        if (bound) {
            unlink(socket_path.c_str());
        }
    }

    void Wake() const {
        const std::uint64_t one = 1;
        // Fails only if the counter is full, and then the thread is awake anyway.
        [[maybe_unused]] const ssize_t written = write(wakeup.Get(), &one, sizeof(one));
    }

    bool Open(std::string& error) {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const std::string path = socket_path.string();
        if (path.size() >= sizeof(address.sun_path)) {
            error = "The socket path is too long.";
            return false;
        }
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

        // While the lock is held, a socket found here was left by a crash.
        lock = std::make_unique<InstanceLock>(socket_path.parent_path() / "browser.lock");
        if (lock->GetStatus() != InstanceLock::Status::Acquired) {
            error = lock->GetStatus() == InstanceLock::Status::Busy
                        ? "Another PQC Wallet already serves the browser."
                        : "The socket directory cannot be used.";
            return false;
        }
        if (unlink(path.c_str()) != 0 && errno != ENOENT) {
            error = "An old socket could not be removed.";
            return false;
        }
        listener.Reset(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
        wakeup.Reset(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
        bound = listener.Get() >= 0 && wakeup.Get() >= 0 &&
                bind(listener.Get(), reinterpret_cast<const sockaddr*>(&address),
                     sizeof(address)) == 0;
        if (!bound || chmod(path.c_str(), 0600) != 0 ||
            listen(listener.Get(), static_cast<int>(MAX_CONNECTIONS)) != 0) {
            error = "The socket could not be opened.";
            return false;
        }
        return true;
    }

    void Accept() {
        while (true) {
            Descriptor fd(accept4(listener.Get(), nullptr, nullptr,
                                  SOCK_CLOEXEC | SOCK_NONBLOCK));
            if (fd.Get() < 0) {
                return;
            }
            if (connections.size() < MAX_CONNECTIONS && IsSameUser(fd.Get())) {
                Connection connection;
                connection.id = next_id++;
                connection.fd = std::move(fd);
                connections.push_back(std::move(connection));
            }
        }
    }

    static void StartWriting(Connection& connection, std::string text,
                             std::chrono::milliseconds timeout) {
        SecureMemory::Cleanse(connection.input);
        connection.input.clear();
        const auto size = static_cast<std::uint32_t>(text.size());
        connection.output.resize(HEADER_BYTES);
        std::memcpy(connection.output.data(), &size, HEADER_BYTES);
        connection.output += text;
        SecureMemory::Cleanse(text);
        connection.sent = 0;
        connection.state = State::Writing;
        connection.deadline = Clock::now() + timeout;
    }

    // Returns false if the connection must be closed.
    bool Read(Connection& connection) {
        while (true) {
            std::uint32_t length = 0;
            std::size_t wanted = HEADER_BYTES;
            if (connection.input.size() >= HEADER_BYTES) {
                std::memcpy(&length, connection.input.data(), HEADER_BYTES);
                if (length == 0 || length > BrowserProtocol::MAX_MESSAGE_BYTES) {
                    // The next message cannot be found any more.
                    connection.close_after_write = true;
                    StartWriting(connection,
                                 BrowserProtocol::ErrorReply(
                                     {}, BrowserProtocol::Error::BadRequest),
                                 options.transfer_timeout);
                    return true;
                }
                wanted += length;
            }
            if (connection.input.size() == wanted) {
                connection.state = State::Queued;
                connection.deadline = Clock::now() + options.queue_timeout;
                if (options.wake) {
                    options.wake();
                }
                return true;
            }
            char buffer[4096];
            const std::size_t part = std::min(sizeof(buffer), wanted - connection.input.size());
            const ssize_t count = recv(connection.fd.Get(), buffer, part, 0);
            if (count > 0) {
                if (connection.input.empty()) {
                    connection.deadline = Clock::now() + options.transfer_timeout;
                }
                connection.input.append(buffer, static_cast<std::size_t>(count));
                SecureMemory::Cleanse(buffer);
            } else if (count < 0 && errno == EINTR) {
                continue;
            } else {
                return count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
            }
        }
    }

    bool Write(Connection& connection) {
        while (connection.sent < connection.output.size()) {
            const ssize_t count = send(connection.fd.Get(),
                                       connection.output.data() + connection.sent,
                                       connection.output.size() - connection.sent, MSG_NOSIGNAL);
            if (count >= 0) {
                connection.sent += static_cast<std::size_t>(count);
            } else if (errno != EINTR) {
                return errno == EAGAIN || errno == EWOULDBLOCK;
            }
        }
        connection.Erase();
        connection.state = State::Reading;
        connection.deadline = Clock::time_point::max();
        return !connection.close_after_write;
    }

    bool Serve(Connection& connection, short events) {
        if ((events & (POLLERR | POLLNVAL)) != 0) {
            return false;
        }
        if (connection.state == State::Reading && (events & (POLLIN | POLLHUP)) != 0 &&
            !Read(connection)) {
            return false;
        }
        if (connection.state == State::Writing && !Write(connection)) {
            return false;
        }
        if ((events & POLLHUP) != 0) {
            return false;
        }
        if (Clock::now() >= connection.deadline) {
            if (connection.state != State::Queued) {
                return false;
            }
            // Still in the queue, so the request has certainly not been carried out.
            BrowserProtocol::Request request;
            BrowserProtocol::Parse(connection.input.substr(HEADER_BYTES), request);
            StartWriting(connection,
                         BrowserProtocol::ErrorReply(request.id,
                                                     BrowserProtocol::Error::Timeout),
                         options.transfer_timeout);
        }
        return true;
    }

    void Run() {
        std::vector<pollfd> waiting;
        std::vector<std::uint64_t> ids;
        while (true) {
            waiting = {{wakeup.Get(), POLLIN, 0}, {listener.Get(), POLLIN, 0}};
            ids.clear();
            bool timed = false;
            {
                const std::lock_guard<std::mutex> guard(mutex);
                if (stopping) {
                    return;
                }
                for (const auto& connection : connections) {
                    // Hang-up is always reported, also while an answer is awaited.
                    const short events = connection.state == State::Reading   ? POLLIN
                                         : connection.state == State::Writing ? POLLOUT
                                                                              : 0;
                    waiting.push_back({connection.fd.Get(), events, 0});
                    ids.push_back(connection.id);
                    timed = timed || connection.deadline != Clock::time_point::max();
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
                const auto connection = Find(ids[i]);
                if (connection != connections.end() &&
                    !Serve(*connection, waiting[i + 2].revents)) {
                    connections.erase(connection);
                }
            }
            if ((waiting[1].revents & POLLIN) != 0) {
                Accept();
            }
        }
    }

    std::vector<Connection>::iterator Find(std::uint64_t id) {
        return std::find_if(connections.begin(), connections.end(),
                            [id](const auto& connection) { return connection.id == id; });
    }
};

BrowserServer::BrowserServer() = default;
BrowserServer::~BrowserServer() = default;

bool BrowserServer::IsSupported() { return true; }

bool BrowserServer::Start(Options options, std::string& error) {
    Stop();
    std::filesystem::path directory = options.directory;
    if (directory.empty()) {
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        if (runtime == nullptr || runtime[0] != '/') {
            error = "XDG_RUNTIME_DIR is not set.";
            return false;
        }
        directory = std::filesystem::path(runtime) / BrowserTransport::DIRECTORY_NAME;
    }
    if (!PrepareDirectory(directory, error)) {
        return false;
    }
    auto impl = std::make_unique<Impl>();
    impl->options = std::move(options);
    impl->socket_path = directory / SOCKET_NAME;
    if (!impl->Open(error)) {
        return false;
    }
    try {
        impl->thread = std::thread([server = impl.get()] { server->Run(); });
    } catch (const std::system_error&) {
        error = "The browser thread could not be started.";
        return false;
    }
    impl_ = std::move(impl);
    return true;
}

void BrowserServer::Stop() { impl_.reset(); }

bool BrowserServer::Take(Message& message) {
    if (!impl_) {
        return false;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    for (auto& connection : impl_->connections) {
        if (connection.state == Impl::State::Queued) {
            SecureMemory::Cleanse(message.text);
            message.connection = connection.id;
            message.text = connection.input.substr(HEADER_BYTES);
            SecureMemory::Cleanse(connection.input);
            connection.input.clear();
            connection.state = Impl::State::Taken;
            connection.deadline = Clock::time_point::max();
            return true;
        }
    }
    return false;
}

void BrowserServer::Reply(std::uint64_t connection, std::string text) {
    if (impl_) {
        const std::lock_guard<std::mutex> guard(impl_->mutex);
        const auto found = impl_->Find(connection);
        if (found != impl_->connections.end() && found->state == Impl::State::Taken) {
            Impl::StartWriting(*found, std::move(text), impl_->options.transfer_timeout);
            impl_->Wake();
        }
    }
    SecureMemory::Cleanse(text);
}

bool BrowserServer::IsConnected(std::uint64_t connection) const {
    if (!impl_) {
        return false;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->Find(connection) != impl_->connections.end();
}

void BrowserServer::DropReplies(std::uint64_t keep) {
    if (!impl_) {
        return;
    }
    const std::lock_guard<std::mutex> guard(impl_->mutex);
    auto& connections = impl_->connections;
    connections.erase(std::remove_if(connections.begin(), connections.end(),
                                     [keep](const auto& connection) {
                                         return connection.state == Impl::State::Writing &&
                                                connection.id != keep;
                                     }),
                      connections.end());
    impl_->Wake();
}

#else

struct BrowserServer::Impl {};

BrowserServer::BrowserServer() = default;
BrowserServer::~BrowserServer() = default;
bool BrowserServer::IsSupported() { return false; }
bool BrowserServer::Start(Options, std::string& error) {
    error = "The browser connection is available only on Linux.";
    return false;
}
void BrowserServer::Stop() {}
bool BrowserServer::Take(Message&) { return false; }
void BrowserServer::Reply(std::uint64_t, std::string) {}
bool BrowserServer::IsConnected(std::uint64_t) const { return false; }
void BrowserServer::DropReplies(std::uint64_t) {}

#endif
