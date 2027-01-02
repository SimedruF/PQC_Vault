#include "BrowserProtocol.h"

#include <algorithm>
#include <map>
#include <optional>

#include <nlohmann/json.hpp>

namespace {

using BrowserProtocol::Command;
using BrowserProtocol::Error;
using Json = nlohmann::json;

enum Field : unsigned {
    TOKEN = 1U << 0U,
    BROWSER = 1U << 1U,
    CODE = 1U << 2U,
    ORIGIN = 1U << 3U,
    ENTRY = 1U << 4U,
    USERNAME = 1U << 5U,
    PASSWORD = 1U << 6U,
    TITLE = 1U << 7U,
    LENGTH = 1U << 8U,
    SYMBOLS = 1U << 9U,
    PROCESSOR = 1U << 10U // May be missing
};

struct CommandInfo {
    Command command;
    const char* name;
    unsigned fields;
};

constexpr CommandInfo COMMANDS[] = {
    {Command::Status, "status", 0},
    {Command::Associate, "associate", BROWSER | CODE},
    {Command::FindLogins, "find-logins", TOKEN | ORIGIN},
    {Command::GetPassword, "get-password", TOKEN | ORIGIN | ENTRY},
    {Command::CheckLogin, "check-login", TOKEN | ORIGIN | USERNAME | PASSWORD},
    {Command::SaveLogin, "save-login", TOKEN | ORIGIN | USERNAME | PASSWORD | TITLE},
    {Command::UpdateLogin, "update-login", TOKEN | ORIGIN | ENTRY | PASSWORD},
    {Command::GeneratePassword, "generate-password", TOKEN | LENGTH | SYMBOLS},
    {Command::FindCards, "find-cards", TOKEN | ORIGIN},
    {Command::GetCard, "get-card", TOKEN | ORIGIN | ENTRY | PROCESSOR},
    {Command::Lock, "lock", TOKEN},
};

bool IsHex(const std::string& text, std::size_t size) {
    return text.size() == size &&
           text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool IsLine(const std::string& text, std::size_t min, std::size_t max) {
    return text.size() >= min && text.size() <= max &&
           std::none_of(text.begin(), text.end(),
                        [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

// Receives the parser events of one flat object. The parser itself checks the JSON
// syntax, the UTF-8 encoding and that nothing follows the object.
class FlatObject final : public nlohmann::json_sax<Json> {
public:
    std::map<std::string, std::string> strings;
    std::map<std::string, std::uint64_t> numbers;
    std::map<std::string, bool> booleans;

    FlatObject() = default;
    FlatObject(const FlatObject&) = delete;
    FlatObject& operator=(const FlatObject&) = delete;
    ~FlatObject() override {
        for (auto& [name, value] : strings) {
            SecureMemory::Cleanse(value);
        }
    }

    bool start_object(std::size_t) override {
        const bool first = !opened_;
        opened_ = true;
        return first;
    }
    bool end_object() override { return true; }
    bool key(string_t& name) override {
        key_ = name;
        return strings.count(name) == 0 && numbers.count(name) == 0 &&
               booleans.count(name) == 0;
    }
    bool string(string_t& value) override {
        if (!opened_) return false;
        strings[key_] = value;
        SecureMemory::Cleanse(value);
        return true;
    }
    bool number_unsigned(number_unsigned_t value) override {
        if (!opened_) return false;
        numbers[key_] = value;
        return true;
    }
    bool boolean(bool value) override {
        if (!opened_) return false;
        booleans[key_] = value;
        return true;
    }
    bool null() override { return false; }
    bool number_integer(number_integer_t) override { return false; }
    bool number_float(number_float_t, const string_t&) override { return false; }
    bool binary(binary_t&) override { return false; }
    bool start_array(std::size_t) override { return false; }
    bool end_array() override { return false; }
    bool parse_error(std::size_t, const std::string&, const Json::exception&) override {
        return false;
    }

private:
    bool opened_ = false;
    std::string key_;
};

Json Reply(const std::string& id, bool ok) {
    Json reply = {{"v", BrowserProtocol::VERSION}, {"ok", ok}};
    if (!id.empty()) {
        reply["id"] = id;
    }
    return reply;
}

std::string Serialize(Json& reply, const std::string& id) {
    std::string text;
    try {
        text = reply.dump();
    } catch (const Json::exception&) { // A stored value is not valid UTF-8
        text.clear();
    }
    for (auto& value : reply) {
        if (value.is_string()) {
            SecureMemory::Cleanse(value.get_ref<std::string&>());
        }
    }
    return text.empty() || text.size() > BrowserProtocol::MAX_MESSAGE_BYTES
               ? BrowserProtocol::ErrorReply(id, Error::Internal)
               : text;
}

// A reply with a list. Leaves out the items that do not fit and reports that.
std::string ListReply(const std::string& id, const char* name, std::vector<Json> items,
                      std::size_t max_items) {
    Json list = Json::array();
    std::size_t size = 256; // The rest of the reply
    bool truncated = false;
    for (auto& item : items) {
        try {
            size += item.dump().size() + 1;
        } catch (const Json::exception&) {
            truncated = true;
            continue;
        }
        if (list.size() == max_items || size > BrowserProtocol::MAX_MESSAGE_BYTES) {
            truncated = true;
            break;
        }
        list.push_back(std::move(item));
    }
    Json reply = Reply(id, true);
    reply[name] = std::move(list);
    reply["truncated"] = truncated;
    return Serialize(reply, id);
}

} // namespace

const char* BrowserProtocol::CommandName(Command command) {
    for (const auto& info : COMMANDS) {
        if (info.command == command) return info.name;
    }
    return "unknown";
}

const char* BrowserProtocol::ErrorName(Error error) {
    switch (error) {
        case Error::None: return "ok";
        case Error::BadRequest: return "bad_request";
        case Error::UnsupportedVersion: return "unsupported_version";
        case Error::Locked: return "locked";
        case Error::NotAssociated: return "not_associated";
        case Error::Denied: return "denied";
        case Error::NotFound: return "not_found";
        case Error::NoPassword: return "no_password";
        case Error::AlreadyExists: return "already_exists";
        case Error::OriginMismatch: return "origin_mismatch";
        case Error::RateLimited: return "rate_limited";
        case Error::Timeout: return "timeout";
        case Error::Internal: break;
    }
    return "internal";
}

Error BrowserProtocol::Parse(const std::string& text, Request& request) {
    request = Request();
    if (text.size() > MAX_MESSAGE_BYTES) {
        return Error::BadRequest;
    }
    FlatObject object;
    const bool parsed = Json::sax_parse(text, &object);

    // Each value is taken out, so that anything left over is an unknown field.
    const auto take = [](auto& values, const char* name, auto& target) {
        const auto found = values.find(name);
        if (found == values.end()) return false;
        target = static_cast<std::decay_t<decltype(target)>>(found->second);
        if constexpr (std::is_same_v<std::decay_t<decltype(target)>, std::string>) {
            SecureMemory::Cleanse(found->second);
        }
        values.erase(found);
        return true;
    };

    std::string id;
    if (take(object.strings, "id", id) && IsHex(id, 32)) {
        request.id = id;
    }
    std::uint64_t version = 0;
    std::string type;
    if (!parsed || request.id.empty() || !take(object.numbers, "v", version)) {
        return Error::BadRequest;
    }
    if (version != VERSION) {
        return Error::UnsupportedVersion;
    }
    const CommandInfo* info = nullptr;
    if (take(object.strings, "type", type)) {
        info = std::find_if(std::begin(COMMANDS), std::end(COMMANDS),
                            [&type](const auto& known) { return type == known.name; });
    }
    if (info == nullptr || info == std::end(COMMANDS)) {
        return Error::BadRequest;
    }
    request.command = info->command;

    std::uint64_t length = MIN_GENERATED_LENGTH;
    const auto needs = [info](Field field) { return (info->fields & field) != 0; };
    const bool present =
        (!needs(TOKEN) || take(object.strings, "token", request.token)) &&
        (!needs(BROWSER) || take(object.strings, "browser", request.browser)) &&
        (!needs(CODE) || take(object.strings, "code", request.code)) &&
        (!needs(ORIGIN) || take(object.strings, "origin", request.origin)) &&
        (!needs(ENTRY) || take(object.strings, "entry", request.entry)) &&
        (!needs(USERNAME) || take(object.strings, "username", request.username)) &&
        (!needs(PASSWORD) || take(object.strings, "password", request.password)) &&
        (!needs(TITLE) || take(object.strings, "title", request.title)) &&
        (!needs(LENGTH) || take(object.numbers, "length", length)) &&
        (!needs(SYMBOLS) || take(object.booleans, "symbols", request.symbols));
    const bool framed = needs(PROCESSOR) &&
                        take(object.strings, "processor", request.processor);
    const bool valid = present && object.strings.empty() && object.numbers.empty() &&
        object.booleans.empty() &&
        (!needs(TOKEN) || IsHex(request.token, 64)) &&
        (!needs(BROWSER) || IsLine(request.browser, 1, MAX_BROWSER_BYTES)) &&
        (!needs(CODE) || (request.code.size() == 6 &&
                          request.code.find_first_not_of("0123456789") == std::string::npos)) &&
        (!needs(ORIGIN) || IsLine(request.origin, 1, MAX_ORIGIN_BYTES)) &&
        (!framed || IsLine(request.processor, 1, MAX_ORIGIN_BYTES)) &&
        (!needs(ENTRY) || IsHex(request.entry, 32)) &&
        (!needs(USERNAME) || IsLine(request.username, 1, MAX_TEXT_BYTES)) &&
        (!needs(PASSWORD) || IsLine(request.password, 1, MAX_PASSWORD_BYTES)) &&
        (!needs(TITLE) || IsLine(request.title, 0, MAX_TEXT_BYTES)) &&
        length >= MIN_GENERATED_LENGTH && length <= MAX_GENERATED_LENGTH;
    request.length = needs(LENGTH) && valid ? static_cast<unsigned>(length) : 0;
    return valid ? Error::None : Error::BadRequest;
}

std::string BrowserProtocol::ErrorReply(const std::string& id, Error error) {
    Json reply = Reply(id, false);
    reply["error"] = ErrorName(error);
    return reply.dump();
}

std::string BrowserProtocol::OkReply(
    const std::string& id, const std::vector<std::pair<const char*, std::string>>& fields) {
    Json reply = Reply(id, true);
    for (const auto& [name, value] : fields) {
        reply[name] = value;
    }
    return Serialize(reply, id);
}

std::string BrowserProtocol::StatusReply(const std::string& id, bool locked) {
    Json reply = Reply(id, true);
    reply["locked"] = locked;
    return Serialize(reply, id);
}

std::string BrowserProtocol::LoginsReply(const std::string& id,
                                         const std::vector<Login>& logins,
                                         std::size_t max_logins) {
    std::vector<Json> items;
    for (const auto& login : logins) {
        items.push_back({{"entry", login.entry}, {"username", login.username},
                         {"title", login.title}});
    }
    return ListReply(id, "logins", std::move(items), max_logins);
}

std::string BrowserProtocol::CardsReply(const std::string& id, const std::vector<Card>& cards) {
    std::vector<Json> items;
    for (const auto& card : cards) {
        items.push_back({{"entry", card.entry}, {"label", card.label},
                         {"digits", card.digits}, {"expires", card.expires}});
    }
    return ListReply(id, "cards", std::move(items), cards.size());
}
