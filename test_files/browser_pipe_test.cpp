// Windows: the named pipe of PQC Wallet and the real pqcwallet-bridge.exe, started as a
// browser would start it. Uses only synthetic data.

#include "BrowserPipe.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "BrowserProtocol.h"
#include "BrowserServer.h"

namespace {

using namespace std::chrono_literals;
using BrowserPipe::Handle;

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

const std::string STATUS =
    R"({"v":1,"id":"0123456789abcdef0123456789abcdef","type":"status"})";

std::string Frame(const std::string& text) {
    const auto size = static_cast<std::uint32_t>(text.size());
    return std::string(reinterpret_cast<const char*>(&size), sizeof(size)) + text;
}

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

// Reads from a pipe without waiting longer than a few seconds.
bool ReadAll(HANDLE pipe, char* data, std::size_t size) {
    while (size > 0) {
        DWORD available = 0;
        bool open = true;
        WaitFor([&] {
            open = PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) != 0;
            return !open || available > 0;
        });
        DWORD count = 0;
        if (!open || available == 0 ||
            !ReadFile(pipe, data, static_cast<DWORD>(size), &count, nullptr)) {
            return false;
        }
        data += count;
        size -= count;
    }
    return true;
}

std::string ReceiveFrom(HANDLE pipe) {
    std::uint32_t size = 0;
    if (!ReadAll(pipe, reinterpret_cast<char*>(&size), sizeof(size)) || size > 1000000) return {};
    std::string text(size, '\0');
    return ReadAll(pipe, text.data(), size) ? text : std::string();
}

void SendTo(HANDLE pipe, const std::string& bytes) {
    std::size_t sent = 0;
    DWORD count = 0;
    while (sent < bytes.size() &&
           WriteFile(pipe, bytes.data() + sent, static_cast<DWORD>(bytes.size() - sent), &count,
                     nullptr)) {
        sent += count;
    }
}

HANDLE OpenPipe(const std::wstring& name, DWORD access = GENERIC_READ | GENERIC_WRITE) {
    return CreateFileW(name.c_str(), access, 0, nullptr, OPEN_EXISTING, 0, nullptr);
}

class Client {
public:
    explicit Client(const std::wstring& name) {
        WaitFor([&] {
            pipe_.Reset(OpenPipe(name));
            return pipe_.IsValid() || GetLastError() != ERROR_PIPE_BUSY;
        });
    }
    bool IsConnected() const { return pipe_.IsValid(); }
    void Close() { pipe_.Reset(); }
    void SendBytes(const std::string& bytes) { SendTo(pipe_.Get(), bytes); }
    void Send(const std::string& text) { SendBytes(Frame(text)); }
    std::string Receive() { return ReceiveFrom(pipe_.Get()); }
    bool IsClosed() {
        return WaitFor([&] {
            return !PeekNamedPipe(pipe_.Get(), nullptr, 0, nullptr, nullptr, nullptr);
        });
    }

private:
    Handle pipe_;
};

class Bridge {
public:
    explicit Bridge(const std::filesystem::path& program) {
        SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
        HANDLE ends[4] = {};
        if (!CreatePipe(&ends[0], &ends[1], &inherited, 0) ||
            !CreatePipe(&ends[2], &ends[3], &inherited, 0)) std::abort();
        const Handle input(ends[0]);
        const Handle output(ends[3]);
        input_.Reset(ends[1]);
        output_.Reset(ends[2]);
        SetHandleInformation(input_.Get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(output_.Get(), HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input.Get();
        startup.hStdOutput = output.Get();
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION process{};
        // The arguments that Chrome passes
        std::wstring command = L"\"" + program.wstring() +
                               L"\" chrome-extension://test/ --parent-window=0";
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &startup, &process)) {
            process_.Reset(process.hProcess);
            CloseHandle(process.hThread);
        }
    }
    ~Bridge() { Kill(); }

    bool IsStarted() const { return process_.IsValid(); }
    void Kill() {
        if (process_.IsValid()) {
            TerminateProcess(process_.Get(), 9);
            WaitForSingleObject(process_.Get(), 3000);
        }
    }
    void CloseInput() { input_.Reset(); }
    void SendBytes(const std::string& bytes) { SendTo(input_.Get(), bytes); }
    void Send(const std::string& text) { SendBytes(Frame(text)); }
    std::string Receive() { return ReceiveFrom(output_.Get()); }
    bool HasOutput() {
        DWORD available = 0;
        PeekNamedPipe(output_.Get(), nullptr, 0, nullptr, &available, nullptr);
        return available > 0;
    }
    int Exit() {
        DWORD code = 0;
        if (WaitForSingleObject(process_.Get(), 5000) != WAIT_OBJECT_0 ||
            !GetExitCodeProcess(process_.Get(), &code)) return -1;
        return static_cast<int>(code);
    }

private:
    Handle input_;
    Handle output_;
    Handle process_;
};

bool Is(const std::string& reply, const std::string& error) {
    return reply == R"({"v":1,"ok":false,"error":")" + error + "\"}";
}

// The rules of the pipe as text, or empty.
std::wstring Rules(HANDLE pipe) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    wchar_t* text = nullptr;
    std::wstring rules;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                        nullptr, nullptr, &descriptor) == ERROR_SUCCESS &&
        ConvertSecurityDescriptorToStringSecurityDescriptorW(
            descriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr)) {
        rules = text;
    }
    LocalFree(text);
    LocalFree(descriptor);
    return rules;
}

// Wine does not enforce integrity levels or anonymous access.
bool IsWine() {
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
}

// Opens the pipe with a token of this user that was lowered like that of a browser's page
// process. Returns the error.
DWORD OpenWithLowIntegrity(const std::wstring& name) {
    HANDLE opened = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &opened);
    const Handle own(opened);
    opened = nullptr;
    DuplicateTokenEx(own.Get(), TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation,
                     TokenImpersonation, &opened);
    const Handle low(opened);
    PSID sid = nullptr;
    ConvertStringSidToSidW(L"S-1-16-4096", &sid);
    TOKEN_MANDATORY_LABEL label{};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = sid;
    const bool lowered =
        SetTokenInformation(low.Get(), TokenIntegrityLevel, &label,
                            static_cast<DWORD>(sizeof(label) + GetLengthSid(sid))) &&
        SetThreadToken(nullptr, low.Get());
    LocalFree(sid);
    if (!lowered) return ERROR_INVALID_FUNCTION;
    const Handle pipe(OpenPipe(name));
    const DWORD error = pipe.IsValid() ? ERROR_SUCCESS : GetLastError();
    RevertToSelf();
    return error;
}

DWORD OpenAnonymously(const std::wstring& name) {
    if (!ImpersonateAnonymousToken(GetCurrentThread())) return ERROR_INVALID_FUNCTION;
    const Handle pipe(OpenPipe(name));
    const DWORD error = pipe.IsValid() ? ERROR_SUCCESS : GetLastError();
    RevertToSelf();
    return error;
}

void TestServer() {
    const std::wstring name =
        L"\\\\.\\pipe\\pqcwallet-test-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring user = BrowserPipe::CurrentUser();
    std::atomic<int> wakes{0};
    std::string error;
    BrowserServer::Options options;
    options.pipe = name;
    options.wake = [&wakes] { ++wakes; };
    options.transfer_timeout = 400ms;
    options.queue_timeout = 400ms;
    BrowserServer server;
    BrowserServer::Message message;

    Check(BrowserServer::IsSupported() && !Client(name).IsConnected(), "off until started");
    Check(server.Start(options, error) && server.IsRunning(), "server started " + error);
    {
        Client client(name);
        client.Send(STATUS);
        Check(client.IsConnected() && TakeSoon(server, message) && message.text == STATUS &&
                  wakes == 1, "message delivered and the application woken");
        Check(!server.Take(message), "a message is delivered once");
        server.Reply(message.connection, "{\"first\":1}");
        Check(client.Receive() == "{\"first\":1}", "reply delivered");

        for (const char byte : Frame(STATUS)) client.SendBytes(std::string(1, byte));
        Check(TakeSoon(server, message) && message.text == STATUS,
              "a message sent byte by byte is joined");
        server.Reply(message.connection + 100, "wrong");
        server.Reply(message.connection, "{}");
        Check(client.Receive() == "{}", "a reply goes only to its connection");

        client.SendBytes(Frame("one") + Frame("two"));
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
         {0U, static_cast<std::uint32_t>(BrowserProtocol::MAX_MESSAGE_BYTES + 1), 0xffffffffU}) {
        Client client(name);
        client.SendBytes(std::string(reinterpret_cast<const char*>(&length), sizeof(length)));
        Check(client.Receive().find("bad_request") != std::string::npos && client.IsClosed() &&
                  !server.Take(message), "length " + std::to_string(length) + " is refused");
    }
    {
        Client idle(name);
        Client slow(name);
        slow.SendBytes(Frame(STATUS).substr(0, 20));
        Check(slow.IsClosed() && !server.Take(message), "an unfinished message times out");
        idle.Send(STATUS);
        Check(TakeSoon(server, message), "an idle connection stays open");
        server.Reply(message.connection, "{}");
        idle.Receive();
    }
    {
        Client client(name);
        client.Send(STATUS);
        const std::string reply = client.Receive();
        Check(reply.find("\"timeout\"") != std::string::npos &&
                  reply.find("0123456789abcdef") != std::string::npos && !server.Take(message),
              "a request that nobody accepts is not run later");
    }
    {
        Client client(name);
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
        for (std::size_t i = 0; i < BrowserServer::MAX_CONNECTIONS; ++i) {
            clients.push_back(std::make_unique<Client>(name));
        }
        const Handle extra(OpenPipe(name));
        Check(!extra.IsValid() && GetLastError() == ERROR_PIPE_BUSY,
              "a fifth connection is refused");
        clients.front()->Send(STATUS);
        Check(TakeSoon(server, message), "the others keep working");
        clients.clear();
        Client again(name);
        again.Send(STATUS);
        Check(TakeSoon(server, message), "places are freed");
        server.Reply(message.connection, "{}");
        again.Receive();
    }

    // Who can use the pipe
    {
        const Handle pipe(OpenPipe(name));
        const std::wstring rules = Rules(pipe.Get());
        Check(BrowserPipe::IsOwnedBy(pipe.Get(), user) &&
                  !BrowserPipe::IsOwnedBy(pipe.Get(), L"S-1-1-0"), "the pipe belongs to this user");
        const std::size_t rule = rules.find(L"(A;;");
        const bool only = rule != std::wstring::npos &&
                          rules.find(L'(', rule + 1) == std::wstring::npos &&
                          rules.find(user + L")") != std::wstring::npos;
        if (IsWine()) {
            std::cout << "[SKIP] access rules and low integrity: not enforced by Wine\n";
        } else {
            // A known account, such as that of CI, may be written with its short name.
            Check(rule != std::wstring::npos && rules.find(L"D:P") == 0 &&
                      rules.find(L'(', rule + 1) == std::wstring::npos &&
                      (only || rules.find(L";;;LA)") != std::wstring::npos),
                  "only this user has access");
            const DWORD low = OpenWithLowIntegrity(name);
            Check(low == ERROR_ACCESS_DENIED,
                  "a program of low integrity is refused, error " + std::to_string(low));
            const DWORD anonymous = OpenAnonymously(name);
            Check(anonymous == ERROR_ACCESS_DENIED,
                  "an anonymous user is refused, error " + std::to_string(anonymous));
        }
    }
    {
        BrowserServer second;
        Check(!second.Start(options, error) && !error.empty(),
              "a second application does not take over the pipe");
        const Handle added(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 255,
                                            16, 16, 0, nullptr));
        Check(!added.IsValid(), "another program cannot add its own place to the pipe");
        Client client(name);
        server.Stop();
        Check(client.IsClosed() && !server.IsRunning(), "stopping closes connections");
        client.Close();
        Check(second.Start(options, error), "the pipe can be used again");
    }

    // Replies that a browser does not read must not outlive a lock
    for (const bool keep : {false, true}) {
        options.transfer_timeout = 30000ms;
        server.Start(options, error);
        Client unread(name);
        const std::string large(BrowserProtocol::MAX_MESSAGE_BYTES, 's');
        unread.Send(STATUS);
        const bool asked = TakeSoon(server, message);
        server.Reply(message.connection, large);
        std::this_thread::sleep_for(300ms);
        Client other(name);
        other.Send(STATUS);
        BrowserServer::Message waiting;
        const bool taken = TakeSoon(server, waiting);
        server.DropReplies(keep ? message.connection : 0);
        const bool connected = server.IsConnected(message.connection);
        const std::string read = unread.Receive();
        if (IsWine() && !keep) {
            std::cout << "[SKIP] unread replies: Wine accepts them at once\n";
        } else {
            Check(asked && taken && connected == keep && (read == large) == keep,
                  keep ? "the browser that asked for the lock gets its reply"
                       : "locking erases unread replies");
        }
        server.Reply(waiting.connection, "{}");
        Check(other.Receive() == "{}", "waiting requests are still answered");
        server.Stop();
    }
}

void TestBridge(const std::filesystem::path& program) {
    BrowserServer server;
    BrowserServer::Message message;
    std::string error;
    const auto take = [&] { return TakeSoon(server, message); };
    {
        Bridge bridge(program);
        bridge.Send(STATUS);
        Check(bridge.IsStarted() && Is(bridge.Receive(), "not_running"),
              "PQC Wallet closed: not_running (close PQC Wallet before this test)");
        Check(server.Start({}, error), "server started " + error);
        bridge.Send(STATUS);
        Check(take() && message.text == STATUS, "the same bridge finds it after it starts");
        server.Reply(message.connection, "{\"ok\":true}");
        Check(bridge.Receive() == "{\"ok\":true}", "the reply reaches the browser unchanged");

        std::string large(BrowserTransport::MAX_MESSAGE_BYTES, 'x');
        for (std::size_t i = 0; i < large.size(); ++i) large[i] = static_cast<char>(i * 7);
        std::thread writer([&] { bridge.Send(large); });
        const bool same = take() && message.text == large;
        writer.join();
        server.Reply(message.connection, large);
        Check(same && bridge.Receive() == large, "the largest message, any bytes, both ways");

        bridge.SendBytes(Frame("one") + Frame("two"));
        const bool first = take() && message.text == "one";
        server.Reply(message.connection, "1");
        const bool second = take() && message.text == "two";
        server.Reply(message.connection, "2");
        Check(first && second && bridge.Receive() == "1" && bridge.Receive() == "2",
              "messages are answered in order");
        Check(WaitFor([&] { return !server.IsConnected(message.connection); }),
              "no connection is kept between messages");

        bridge.Send(STATUS);
        take();
        server.Stop();
        Check(Is(bridge.Receive(), "connection_lost"),
              "closed during a request: the result is reported as unknown");
        server.Start({}, error);
        std::this_thread::sleep_for(200ms);
        Check(!bridge.HasOutput() && !server.Take(message), "the request is not repeated");
        bridge.CloseInput();
        Check(bridge.Exit() == 0 && !bridge.HasOutput(),
              "the bridge ends with the browser, without extra output");
    }
    {
        Bridge bridge(program);
        bridge.Send(STATUS);
        const bool taken = take();
        bridge.CloseInput();
        Check(taken && bridge.Exit() == 0 &&
                  WaitFor([&] { return !server.IsConnected(message.connection); }),
              "a browser closed while the user is asked withdraws the request");
    }
    {
        Bridge bridge(program);
        bridge.SendBytes(Frame(STATUS).substr(0, 30));
        bridge.CloseInput();
        Check(bridge.Exit() == 0 && !server.Take(message), "an unfinished message is not sent");
    }
    for (const std::uint32_t length :
         {0U, static_cast<std::uint32_t>(BrowserTransport::MAX_MESSAGE_BYTES + 1), 0xffffffffU}) {
        Bridge bridge(program);
        bridge.SendBytes(std::string(reinterpret_cast<const char*>(&length), sizeof(length)));
        Check(Is(bridge.Receive(), "bad_request") && bridge.Exit() == 1 && !server.Take(message),
              "length " + std::to_string(length) + " is refused by the bridge");
    }
    {
        Bridge bridge(program);
        bridge.Send(STATUS);
        const bool asked = take();
        bridge.Kill();
        Check(asked && WaitFor([&] { return !server.IsConnected(message.connection); }),
              "a bridge that is killed withdraws the request");
    }
    server.Stop();
    {
        // Another program took the name while PQC Wallet was closed. A pipe of another
        // user cannot be made here, so only the owner rule of Windows is trusted for that.
        const Handle fake(CreateNamedPipeW(
            BrowserPipe::Name(BrowserPipe::CurrentUser()).c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE, 1, 16, 16, 0,
            nullptr));
        Check(fake.IsValid() && !server.Start({}, error) && !error.empty(),
              "a name that is already used is reported");
    }
}

} // namespace

int main() {
    wchar_t path[32768];
    const DWORD size = GetModuleFileNameW(nullptr, path, 32768);
    const auto program =
        std::filesystem::path(std::wstring(path, size)).parent_path() / "pqcwallet-bridge.exe";
    TestServer();
    TestBridge(program);
    std::cout << (failures == 0 ? "All browser pipe tests passed" : "Some tests FAILED")
              << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
