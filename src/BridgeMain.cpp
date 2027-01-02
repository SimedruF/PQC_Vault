// pqcwallet-bridge: started by the browser for the PQC Wallet extension. It copies
// messages between the browser (standard input and output) and the local socket or pipe
// of PQC Wallet. It does not read their contents, open the vault or keep anything.
//
// Nothing else may be written to standard output: it would corrupt the protocol.

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "BridgeSystem.h"
#include "BrowserTransport.h"

namespace {

constexpr std::size_t HEADER_BYTES = sizeof(std::uint32_t);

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
        BridgeSystem::Erase(bytes.data(), bytes.size());
        size = 0;
    }
};

// Replaces the request in the frame with its reply. A new connection is used for each
// message: an idle browser takes no place, and a restarted PQC Wallet is found again.
Result Exchange(Frame& frame) {
    using Answer = BridgeSystem::Wallet::Answer;
    const auto wallet = BridgeSystem::Connect();
    if (!wallet) {
        return Result::NotRunning;
    }
    // Not repeated after a failure: the request may have been carried out.
    const bool sent = wallet->Send(frame.bytes.data(), frame.size);
    frame.Erase();
    const Answer answer = sent ? wallet->Wait() : Answer::Lost;
    if (answer == Answer::BrowserGone) {
        return Result::BrowserGone;
    }
    const bool received =
        answer == Answer::Ready && wallet->Receive(frame.bytes.data(), HEADER_BYTES) &&
        frame.SetSizeFromHeader() &&
        wallet->Receive(frame.bytes.data() + HEADER_BYTES, frame.size - HEADER_BYTES);
    return received ? Result::Ok : Result::ConnectionLost;
}

bool Reply(Frame& frame) {
    const bool written = BridgeSystem::WriteToBrowser(frame.bytes.data(), frame.size);
    frame.Erase();
    return written;
}

} // namespace

int main() {
    BridgeSystem::Prepare();

    static Frame frame;
    // The browser ends the program by closing its side.
    while (BridgeSystem::ReadFromBrowser(frame.bytes.data(), HEADER_BYTES)) {
        if (!frame.SetSizeFromHeader()) {
            // The start of the next message is unknown, so this is the last reply.
            frame.Assign(BAD_REQUEST);
            Reply(frame);
            return EXIT_FAILURE;
        }
        if (!BridgeSystem::ReadFromBrowser(frame.bytes.data() + HEADER_BYTES,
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
