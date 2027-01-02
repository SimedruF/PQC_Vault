#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "BrowserTransport.h"
#include "SecureMemory.h"

// Messages exchanged with the browser extension. The format is described in
// documentation/BROWSER_PROTOCOL.md.
namespace BrowserProtocol {

constexpr unsigned VERSION = 1;
constexpr std::size_t MAX_MESSAGE_BYTES = BrowserTransport::MAX_MESSAGE_BYTES;
constexpr std::size_t MAX_ORIGIN_BYTES = 300;
constexpr std::size_t MAX_TEXT_BYTES = 1024;
constexpr std::size_t MAX_PASSWORD_BYTES = 4096;
constexpr std::size_t MAX_BROWSER_BYTES = 64;
constexpr unsigned MIN_GENERATED_LENGTH = 8;
constexpr unsigned MAX_GENERATED_LENGTH = 128;

enum class Command {
    Status,
    Associate,
    FindLogins,
    GetPassword,
    CheckLogin,
    SaveLogin,
    UpdateLogin,
    GeneratePassword,
    FindCards,
    GetCard,
    Lock
};
const char* CommandName(Command command);

enum class Error {
    None,
    BadRequest,
    UnsupportedVersion,
    Locked,
    NotAssociated,
    Denied,
    NotFound,
    NoPassword,
    AlreadyExists,
    OriginMismatch,
    RateLimited,
    Timeout,
    Internal
};
const char* ErrorName(Error error);

// Only the fields that belong to the command are set.
struct Request {
    std::string id;
    Command command = Command::Status;
    std::string token;
    std::string browser;
    std::string code;
    std::string origin;
    std::string processor; // For get-card, if the card fields are in a frame of this address
    std::string entry; // Of a login or, for get-card, of a card
    std::string username;
    std::string password;
    std::string title;
    unsigned length = 0;
    bool symbols = false;

    Request() = default;
    Request(const Request&) = default;
    Request& operator=(const Request&) = default;
    Request(Request&&) = default;
    Request& operator=(Request&&) = default;
    ~Request() {
        SecureMemory::Cleanse(token);
        SecureMemory::Cleanse(password);
    }
};

// Accepts one flat object with exactly the fields of its command, each of the right
// type and within its limits. Only "processor" may be missing. Duplicate and unknown fields are refused. request.id is
// set even on failure if it was readable, so that the error can be matched.
Error Parse(const std::string& text, Request& request);

struct Login {
    std::string entry;
    std::string username;
    std::string title;
};

// Never the full number: that needs get-card and the approval of the user.
struct Card {
    std::string entry;
    std::string label;
    std::string digits;  // The last four
    std::string expires; // MM/YYYY
};

std::string ErrorReply(const std::string& id, Error error);
// Values must be valid UTF-8 or the reply becomes an internal error.
std::string OkReply(const std::string& id,
                    const std::vector<std::pair<const char*, std::string>>& fields = {});
std::string StatusReply(const std::string& id, bool locked);
// Leaves out the accounts that do not fit and reports that in "truncated".
std::string LoginsReply(const std::string& id, const std::vector<Login>& logins,
                        std::size_t max_logins);
std::string CardsReply(const std::string& id, const std::vector<Card>& cards);

} // namespace BrowserProtocol
