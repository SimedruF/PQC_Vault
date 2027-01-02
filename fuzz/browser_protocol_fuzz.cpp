#include "BrowserProtocol.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace BrowserProtocol;
    const std::string text(reinterpret_cast<const char*>(data), size);
    Request request;
    const Error error = Parse(text, request);

    // Accepted requests must respect the limits that the vault code relies on.
    const auto require = [](bool condition) {
        if (!condition) std::abort();
    };
    require(request.id.empty() || request.id.size() == 32);
    if (error == Error::None) {
        require(size <= MAX_MESSAGE_BYTES && request.id.size() == 32);
        require(request.token.empty() || request.token.size() == 64);
        require(request.entry.empty() || request.entry.size() == 32);
        require(request.origin.size() <= MAX_ORIGIN_BYTES);
        require(request.username.size() <= MAX_TEXT_BYTES);
        require(request.title.size() <= MAX_TEXT_BYTES);
        require(request.password.size() <= MAX_PASSWORD_BYTES);
        require(request.length <= MAX_GENERATED_LENGTH);
    }

    // Replies stay within the limit and hold any text, valid UTF-8 or not.
    require(ErrorReply(request.id, error).size() <= MAX_MESSAGE_BYTES);
    require(OkReply(request.id, {{"password", text}}).size() <= MAX_MESSAGE_BYTES);
    require(LoginsReply(request.id, {{"entry", text, text}, {"entry", "user", "title"}}, 50)
                .size() <= MAX_MESSAGE_BYTES);
    require(CardsReply(request.id, {{"entry", text, "4242", text}, {"entry", "card", "4242", ""}})
                .size() <= MAX_MESSAGE_BYTES);
    return 0;
}
