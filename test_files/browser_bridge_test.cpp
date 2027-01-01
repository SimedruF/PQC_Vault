// Runs the real pqcwallet-bridge as a browser would, against the real server.

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include "BrowserServer.h"

namespace {

using namespace std::chrono_literals;

int failures = 0;
std::string bridgePath;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

const std::string REQUEST =
    R"({"v":1,"id":"0123456789abcdef0123456789abcdef","type":"status"})";

template <typename Predicate>
bool WaitFor(Predicate predicate) {
    for (int i = 0; i < 300; ++i) {
        if (predicate()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

std::string Frame(const std::string& text) {
    const auto size = static_cast<std::uint32_t>(text.size());
    return std::string(reinterpret_cast<const char*>(&size), sizeof(size)) + text;
}

class Bridge {
public:
    Bridge() {
        int input[2];
        int output[2];
        if (pipe2(input, O_CLOEXEC) != 0 || pipe2(output, O_CLOEXEC) != 0) std::abort();
        process_ = fork();
        if (process_ == 0) {
            dup2(input[0], STDIN_FILENO);
            dup2(output[1], STDOUT_FILENO);
            // The argument that Chrome passes
            execl(bridgePath.c_str(), bridgePath.c_str(), "chrome-extension://test/",
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        close(input[0]);
        close(output[1]);
        input_ = input[1];
        output_ = output[0];
    }
    ~Bridge() {
        CloseInput();
        close(output_);
        if (process_ > 0) {
            kill(process_, SIGKILL);
            waitpid(process_, nullptr, 0);
        }
    }
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    void CloseInput() {
        if (input_ >= 0) close(input_);
        input_ = -1;
    }
    void SendBytes(const std::string& bytes) {
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const ssize_t count = write(input_, bytes.data() + sent, bytes.size() - sent);
            if (count <= 0) return;
            sent += static_cast<std::size_t>(count);
        }
    }
    void Send(const std::string& text) { SendBytes(Frame(text)); }
    std::string Receive() {
        std::uint32_t size = 0;
        if (!ReadAll(reinterpret_cast<char*>(&size), sizeof(size)) || size > 1000000) return {};
        std::string text(size, '\0');
        return ReadAll(text.data(), size) ? text : std::string();
    }
    bool HasOutput(int milliseconds) {
        pollfd waiting{output_, POLLIN, 0};
        return poll(&waiting, 1, milliseconds) > 0 && (waiting.revents & POLLIN) != 0;
    }
    // The exit code, or -1 if the program is still running after a few seconds.
    int Exit() {
        int status = 0;
        if (!WaitFor([&] { return waitpid(process_, &status, WNOHANG) == process_; })) return -1;
        process_ = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
    }
    pid_t Process() const { return process_; }

private:
    bool ReadAll(char* data, std::size_t size) {
        while (size > 0) {
            pollfd waiting{output_, POLLIN, 0};
            if (poll(&waiting, 1, 3000) <= 0) return false;
            const ssize_t count = read(output_, data, size);
            if (count <= 0) return false;
            data += count;
            size -= static_cast<std::size_t>(count);
        }
        return true;
    }

    pid_t process_ = -1;
    int input_ = -1;
    int output_ = -1;
};

bool Is(const std::string& reply, const std::string& error) {
    return reply == R"({"v":1,"ok":false,"error":")" + error + "\"}";
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return EXIT_FAILURE;
    bridgePath = argv[1];
    std::signal(SIGPIPE, SIG_IGN);
    const auto base = std::filesystem::temp_directory_path() /
        ("pqcw-bridge-" + std::to_string(getpid()));
    std::filesystem::create_directories(base);
    setenv("XDG_RUNTIME_DIR", base.c_str(), 1);

    BrowserServer server;
    BrowserServer::Message message;
    std::string error;
    const auto take = [&] { return WaitFor([&] { return server.Take(message); }); };
    const auto start = [&] { return server.Start({}, error); };

    {
        Bridge bridge;
        bridge.Send(REQUEST);
        Check(Is(bridge.Receive(), "not_running"), "PQC Wallet closed: not_running");
        Check(start(), "server started " + error);
        bridge.Send(REQUEST);
        Check(take() && message.text == REQUEST, "the same bridge finds it after it starts");
        server.Reply(message.connection, "{\"ok\":true}");
        Check(bridge.Receive() == "{\"ok\":true}", "the reply reaches the browser unchanged");

        for (const char byte : Frame(REQUEST)) bridge.SendBytes(std::string(1, byte));
        Check(take() && message.text == REQUEST, "a message in small parts is joined");
        server.Reply(message.connection, "{}");
        bridge.Receive();

        std::string large(BrowserTransport::MAX_MESSAGE_BYTES, 'x');
        for (std::size_t i = 0; i < large.size(); ++i) large[i] = static_cast<char>(i * 7);
        std::thread writer([&] { bridge.Send(large); });
        const bool same = take() && message.text == large;
        writer.join();
        server.Reply(message.connection, large);
        Check(same && bridge.Receive() == large, "the largest message, any bytes, both ways");

        bridge.SendBytes(Frame("one") + Frame("two"));
        const bool first = take() && message.text == "one";
        std::this_thread::sleep_for(100ms);
        BrowserServer::Message early;
        const bool waited = !server.Take(early);
        server.Reply(message.connection, "1");
        const bool second = take() && message.text == "two";
        server.Reply(message.connection, "2");
        Check(first && waited && second && bridge.Receive() == "1" && bridge.Receive() == "2",
              "messages are answered in order");
        Check(WaitFor([&] { return !server.IsConnected(message.connection); }),
              "no connection is kept between messages");

        bridge.Send(REQUEST);
        take();
        server.Stop();
        Check(Is(bridge.Receive(), "connection_lost"),
              "closed during a request: the result is reported as unknown");
        start();
        Check(!bridge.HasOutput(200) && !server.Take(message), "the request is not repeated");

        bridge.CloseInput();
        Check(bridge.Exit() == 0 && !bridge.HasOutput(50),
              "the bridge ends with the browser, without extra output");
    }
    {
        Bridge bridge;
        bridge.Send(REQUEST);
        const bool taken = take();
        bridge.CloseInput();
        Check(taken && bridge.Exit() == 0 &&
                  WaitFor([&] { return !server.IsConnected(message.connection); }),
              "a browser closed while the user is asked withdraws the request");
    }
    {
        Bridge bridge;
        bridge.SendBytes(Frame(REQUEST).substr(0, 30));
        bridge.CloseInput();
        Check(bridge.Exit() == 0 && !server.Take(message), "an unfinished message is not sent");
    }
    for (const std::uint32_t length :
         {0U, static_cast<std::uint32_t>(BrowserTransport::MAX_MESSAGE_BYTES + 1), 0xffffffffU}) {
        Bridge bridge;
        bridge.SendBytes(std::string(reinterpret_cast<const char*>(&length), sizeof(length)));
        Check(Is(bridge.Receive(), "bad_request") && bridge.Exit() == 1 && !server.Take(message),
              "length " + std::to_string(length) + " is refused");
    }
    {
        Bridge bridge;
        bridge.Send(REQUEST);
        take();
        const std::string memory = "/proc/" + std::to_string(bridge.Process()) + "/mem";
        const int fd = open(memory.c_str(), O_RDONLY | O_CLOEXEC);
        Check(fd < 0 || getuid() == 0, "another program of the user cannot read its memory");
        if (fd >= 0) close(fd);
        server.Reply(message.connection, "{}");
        bridge.Receive();
    }
    {
        Bridge bridge;
        bridge.Send(REQUEST);
        const bool asked = take() && server.IsConnected(message.connection);
        kill(bridge.Process(), SIGKILL);
        Check(asked && WaitFor([&] { return !server.IsConnected(message.connection); }),
              "a bridge that is killed withdraws the request");
        Bridge next;
        next.Send(REQUEST);
        const bool again = take();
        server.Reply(message.connection, "{}");
        Check(again && next.Receive() == "{}", "the next bridge is served");
    }
    server.Stop();
    {
        unsetenv("XDG_RUNTIME_DIR");
        Bridge bridge;
        bridge.Send(REQUEST);
        Check(Is(bridge.Receive(), "not_running"), "no socket is guessed without XDG_RUNTIME_DIR");
    }
    {
        // A snap browser: its copy of the bridge uses the socket next to it, also when the
        // variable leads elsewhere.
        const auto snap = base / "snap";
        std::filesystem::create_directory(snap);
        std::filesystem::copy_file(bridgePath, snap / "pqcwallet-bridge");
        bridgePath = (snap / "pqcwallet-bridge").string();
        setenv("XDG_RUNTIME_DIR", (base / "private").c_str(), 1);
        BrowserServer::Options options;
        options.directory = base / "pqcwallet";
        options.extra_directories = {snap};
        Check(server.Start(options, error) && !server.HasSkippedDirectory(),
              "server started for a snap browser " + error);
        Bridge bridge;
        bridge.Send(REQUEST);
        const bool found = take() && message.text == REQUEST;
        server.Reply(message.connection, "{}");
        Check(found && bridge.Receive() == "{}", "the copy of a snap uses the socket next to it");
        server.Stop();
        bridge.Send(REQUEST);
        Check(Is(bridge.Receive(), "not_running"), "and reports when PQC Wallet is closed");
    }

    std::filesystem::remove_all(base);
    std::cout << (failures == 0 ? "All bridge tests passed" : "Some tests FAILED") << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
