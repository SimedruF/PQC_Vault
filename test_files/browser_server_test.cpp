// The local socket: permissions, message framing, limits, timeouts and shutdown.

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "BrowserProtocol.h"
#include "BrowserServer.h"

namespace {

using namespace std::chrono_literals;

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

const std::string STATUS =
    R"({"v":1,"id":"0123456789abcdef0123456789abcdef","type":"status"})";

class Client {
public:
    explicit Client(const std::filesystem::path& path) : fd_(socket(AF_UNIX, SOCK_STREAM, 0)) {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
        const timeval limit{3, 0};
        setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        connected_ = connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
    }
    ~Client() { Close(); }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool IsConnected() const { return connected_; }
    void Close() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }
    void SendBytes(const std::string& bytes) {
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const ssize_t count = send(fd_, bytes.data() + sent, bytes.size() - sent,
                                       MSG_NOSIGNAL);
            if (count <= 0) return;
            sent += static_cast<std::size_t>(count);
        }
    }
    static std::string Frame(const std::string& text) {
        const auto size = static_cast<std::uint32_t>(text.size());
        return std::string(reinterpret_cast<const char*>(&size), sizeof(size)) + text;
    }
    void Send(const std::string& text) { SendBytes(Frame(text)); }

    // Empty if the connection was closed or nothing arrived in time.
    std::string Receive() {
        std::uint32_t size = 0;
        if (!ReadAll(reinterpret_cast<char*>(&size), sizeof(size)) || size > 1000000) return {};
        std::string text(size, '\0');
        return ReadAll(text.data(), text.size()) ? text : std::string();
    }
    bool IsClosed() {
        char byte = 0;
        const ssize_t count = recv(fd_, &byte, 1, 0);
        return count == 0 || (count < 0 && errno == ECONNRESET);
    }

private:
    bool ReadAll(char* data, std::size_t size) {
        std::size_t done = 0;
        while (done < size) {
            const ssize_t count = recv(fd_, data + done, size - done, 0);
            if (count <= 0) return false;
            done += static_cast<std::size_t>(count);
        }
        return true;
    }

    int fd_;
    bool connected_ = false;
};

template <typename Predicate>
bool WaitFor(Predicate predicate) {
    for (int i = 0; i < 300; ++i) {
        if (predicate()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

bool TakeSoon(BrowserServer& server, BrowserServer::Message& message) {
    return WaitFor([&] { return server.Take(message); });
}

unsigned Mode(const std::filesystem::path& path) {
    struct stat info{};
    return lstat(path.c_str(), &info) == 0 ? info.st_mode & 0777U : 0;
}

} // namespace

int main() {
    const auto base = std::filesystem::temp_directory_path() /
        ("pqcw-sock-" + std::to_string(getpid()));
    std::filesystem::create_directories(base);
    const auto directory = base / "pqcwallet";
    const auto path = directory / BrowserServer::SOCKET_NAME;
    std::atomic<int> wakes{0};
    std::string error;

    BrowserServer::Options options;
    options.directory = directory;
    options.wake = [&wakes] { ++wakes; };
    options.transfer_timeout = 400ms;
    options.queue_timeout = 400ms;

    {
        BrowserServer server;
        Check(!server.IsRunning() && !std::filesystem::exists(path), "off until started");
        Check(server.Start(options, error) && server.IsRunning(), "server started " + error);
        Check(Mode(directory) == 0700 && Mode(path) == 0600, "directory 0700, socket 0600");

        BrowserServer::Message message;
        {
            Client client(path);
            client.Send(STATUS);
            Check(client.IsConnected() && TakeSoon(server, message) && message.text == STATUS &&
                      wakes == 1, "message delivered and the application woken");
            Check(!server.Take(message), "a message is delivered once");
            server.Reply(message.connection, "{\"first\":1}");
            Check(client.Receive() == "{\"first\":1}", "reply delivered");

            const std::string bytes = Client::Frame(STATUS);
            for (const char byte : bytes) {
                client.SendBytes(std::string(1, byte));
            }
            Check(TakeSoon(server, message) && message.text == STATUS,
                  "a message sent byte by byte is joined");
            server.Reply(message.connection + 100, "wrong");
            server.Reply(message.connection, "{}");
            Check(client.Receive() == "{}", "a reply goes only to its connection");
            server.Reply(message.connection, "{\"unexpected\":1}");

            client.SendBytes(Client::Frame("one") + Client::Frame("two"));
            Check(TakeSoon(server, message) && message.text == "one" && !server.Take(message),
                  "the second message waits for the first answer");
            server.Reply(message.connection, "1");
            const bool first = client.Receive() == "1";
            Check(first && TakeSoon(server, message) && message.text == "two",
                  "messages are answered in order");
            server.Reply(message.connection, "2");
            client.Receive();

            const std::string large(BrowserProtocol::MAX_MESSAGE_BYTES, 'x');
            client.Send(large);
            const bool taken = TakeSoon(server, message) && message.text == large;
            server.Reply(message.connection, large);
            Check(taken && client.Receive() == large, "the largest message passes both ways");
        }

        for (const std::uint32_t length :
             {0U, static_cast<std::uint32_t>(BrowserProtocol::MAX_MESSAGE_BYTES + 1),
              0xffffffffU}) {
            Client client(path);
            client.SendBytes(std::string(reinterpret_cast<const char*>(&length),
                                         sizeof(length)) + "data");
            Check(client.Receive().find("bad_request") != std::string::npos &&
                      client.IsClosed() && !server.Take(message),
                  "length " + std::to_string(length) + " is refused");
        }
        {
            Client idle(path);
            Client slow(path);
            slow.SendBytes(Client::Frame(STATUS).substr(0, 20));
            Check(slow.IsClosed() && !server.Take(message), "an unfinished message times out");
            idle.Send(STATUS);
            Check(TakeSoon(server, message), "an idle connection stays open");
            server.Reply(message.connection, "{}");
        }
        {
            Client client(path);
            client.Send(STATUS);
            const std::string reply = client.Receive();
            Check(reply.find("\"timeout\"") != std::string::npos &&
                      reply.find("0123456789abcdef") != std::string::npos &&
                      !server.Take(message), "a request that nobody accepts is not run later");
        }
        {
            Client client(path);
            client.Send(STATUS);
            const bool taken = TakeSoon(server, message);
            std::this_thread::sleep_for(900ms);
            Check(taken && server.IsConnected(message.connection),
                  "an accepted request may wait for the user");
            client.Close();
            Check(WaitFor([&] { return !server.IsConnected(message.connection); }),
                  "a closed browser is noticed while waiting");
            server.Reply(message.connection, "late");
        }
        {
            std::vector<std::unique_ptr<Client>> clients;
            WaitFor([&] { return !server.IsConnected(1); });
            std::this_thread::sleep_for(300ms);
            for (std::size_t i = 0; i < BrowserServer::MAX_CONNECTIONS; ++i) {
                clients.push_back(std::make_unique<Client>(path));
            }
            Client extra(path);
            Check(extra.IsClosed(), "a fifth connection is refused");
            clients.front()->Send(STATUS);
            Check(TakeSoon(server, message), "the others keep working");
            clients.clear();
            Check(WaitFor([&] {
                      Client again(path);
                      again.Send(STATUS);
                      const bool taken = WaitFor([&] { return server.Take(message); });
                      return taken;
                  }), "places are freed");
        }

        BrowserServer second;
        Check(!second.Start(options, error) && !error.empty() && std::filesystem::exists(path),
              "a second application does not take over the socket");
        Client client(path);
        server.Stop();
        Check(client.IsClosed() && !std::filesystem::exists(path) && !server.IsRunning(),
              "stopping closes connections and removes the socket");
        Check(second.Start(options, error), "the socket can be used again");
    }

    // Replies that a browser does not read must not outlive a lock
    for (const bool keep : {false, true}) {
        options.transfer_timeout = 30000ms;
        BrowserServer server;
        BrowserServer::Message message;
        server.Start(options, error);
        Client unread(path);
        const std::string large(BrowserProtocol::MAX_MESSAGE_BYTES, 's');
        int answered = 0;
        const auto takeQuickly = [&] {
            for (int i = 0; i < 30; ++i) {
                if (server.Take(message)) return true;
                std::this_thread::sleep_for(10ms);
            }
            return false;
        };
        // The next request is read only after the previous reply has left completely.
        for (; answered < 50; ++answered) {
            unread.Send(STATUS);
            if (!takeQuickly()) break;
            server.Reply(message.connection, large);
        }
        Client other(path);
        other.Send(STATUS);
        BrowserServer::Message waiting;
        const bool taken = TakeSoon(server, waiting);
        Check(answered > 0 && answered < 50 && taken, "a reply is waiting to be read");
        server.DropReplies(keep ? message.connection : 0);
        Check(server.IsConnected(message.connection) == keep,
              keep ? "the browser that asked for the lock gets its reply"
                   : "locking erases unread replies");
        server.Reply(waiting.connection, "{}");
        Check(other.Receive() == "{}", "waiting requests are still answered");
    }
    options.transfer_timeout = 400ms;

    // A socket left by a crash, and a directory open to others
    {
        const int stale = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
        const bool bound = bind(stale, reinterpret_cast<sockaddr*>(&address),
                                sizeof(address)) == 0;
        close(stale);
        chmod(directory.c_str(), 0777);
        BrowserServer server;
        Check(bound && server.Start(options, error) && Client(path).IsConnected() &&
                  Mode(directory) == 0700, "a stale socket is replaced, the directory closed");
    }
    {
        std::filesystem::create_directory(base / "real");
        std::filesystem::create_directory_symlink(base / "real", base / "link");
        BrowserServer server;
        options.directory = base / "link";
        Check(!server.Start(options, error) && std::filesystem::is_empty(base / "real"),
              "a symbolic link is not accepted as the directory");
        options.directory = directory;

        // Browsers installed as a snap. What is in their directories is not trusted.
        const auto common = base / "snap/chromium/common";
        std::filesystem::create_directories(common);
        std::filesystem::create_directories(base / "snap/brave/common");
        Check(BrowserServer::SnapDirectories(base).empty(),
              "no snap directory is used before the installation");
        const auto snap = common / "pqcwallet";
        std::filesystem::create_directory(snap);
        std::filesystem::create_directory_symlink(base / "real",
                                                  base / "snap/brave/common/pqcwallet");
        std::ofstream(base / "victim") << "text";
        chmod((base / "victim").c_str(), 0644);
        std::filesystem::create_symlink(base / "victim", snap / BrowserServer::SOCKET_NAME);
        options.extra_directories = BrowserServer::SnapDirectories(base);
        Check(options.extra_directories.size() == 2, "the installed snap directories are found");
        Check(server.Start(options, error) && server.HasSkippedDirectory() &&
                  std::filesystem::is_empty(base / "real"),
              "a linked snap directory is skipped, the others are used");
        Check(std::filesystem::file_size(base / "victim") == 4 && Mode(base / "victim") == 0644 &&
                  Mode(snap) == 0700 && Mode(snap / BrowserServer::SOCKET_NAME) == 0600,
              "a link in place of the socket is replaced, not followed");
        {
            Client first(path);
            Client second(snap / BrowserServer::SOCKET_NAME);
            BrowserServer::Message message;
            second.Send(STATUS);
            const bool fromSnap = TakeSoon(server, message);
            server.Reply(message.connection, "{\"snap\":1}");
            const bool answered = second.Receive() == "{\"snap\":1}";
            first.Send(STATUS);
            Check(fromSnap && answered && TakeSoon(server, message),
                  "both sockets lead to the same application");
            server.Reply(message.connection, "{}");
            Check(first.Receive() == "{}", "each reply goes to its own socket");
        }
        // The snap moves the directory away while the application is running.
        std::filesystem::rename(snap, common / "moved");
        std::filesystem::create_directory(snap);
        std::ofstream(snap / BrowserServer::SOCKET_NAME) << "other";
        server.Stop();
        Check(!std::filesystem::exists(common / "moved" / BrowserServer::SOCKET_NAME) &&
                  std::filesystem::exists(snap / BrowserServer::SOCKET_NAME) &&
                  !std::filesystem::exists(path),
              "only its own sockets are removed");
        options.extra_directories = {base / "missing"};
        Check(server.Start(options, error) && server.HasSkippedDirectory() &&
                  !std::filesystem::exists(base / "missing"),
              "a missing snap directory is not created");
        server.Stop();
        options.extra_directories.clear();

        options.directory = base / std::string(120, 'd');
        Check(!server.Start(options, error), "a path that is too long is refused");
        options.directory.clear();
        unsetenv("XDG_RUNTIME_DIR");
        Check(!server.Start(options, error), "no directory is guessed without XDG_RUNTIME_DIR");
    }

    std::filesystem::remove_all(base);
    std::cout << (failures == 0 ? "All browser server tests passed" : "Some tests FAILED")
              << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
