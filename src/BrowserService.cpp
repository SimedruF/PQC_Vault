#include "BrowserService.h"

#include <algorithm>
#include <array>
#include <chrono>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "PasswordGenerator.h"
#include "SecureMemory.h"
#include "WebOrigin.h"

using BrowserProtocol::Command;
using BrowserProtocol::Error;
using BrowserProtocol::Request;

namespace {

using Bytes32 = std::array<unsigned char, 32>;

std::string ToHex(const Bytes32& bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const unsigned char byte : bytes) {
        text += digits[byte >> 4U];
        text += digits[byte & 0x0fU];
    }
    return text;
}

bool HashToken(const std::string& token, std::string& hash) {
    Bytes32 digest{};
    unsigned int size = 0;
    if (EVP_Digest(token.data(), token.size(), digest.data(), &size, EVP_sha256(),
                   nullptr) != 1 || size != digest.size()) {
        return false;
    }
    hash = ToHex(digest);
    return true;
}

bool GenerateToken(std::string& token) {
    Bytes32 bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        return false;
    }
    token = ToHex(bytes);
    SecureMemory::Cleanse(bytes.data(), bytes.size());
    return true;
}

// The name of the approved browser that holds this token.
std::optional<std::string> FindBrowser(const EncryptedDatabase& database,
                                       const std::string& token) {
    std::string hash;
    std::optional<std::string> name;
    if (HashToken(token, hash)) {
        for (const auto& browser : database.listBrowsers()) {
            if (browser.token_hash.size() == hash.size() &&
                CRYPTO_memcmp(browser.token_hash.data(), hash.data(), hash.size()) == 0) {
                name = browser.name;
            }
        }
    }
    return name;
}

std::string UnixTime() {
    return std::to_string(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
}

// Loads the entry only if it belongs to this website, whatever the browser claims.
Error LoadEntry(const EncryptedDatabase& database, const Request& request,
                EncryptedDatabase::Entry& entry) {
    if (!database.getEntry(request.entry, entry)) {
        return Error::NotFound;
    }
    return std::find(entry.origins.begin(), entry.origins.end(), request.origin) !=
                   entry.origins.end()
               ? Error::None
               : Error::OriginMismatch;
}

// How the user recognizes a card, without its full number.
std::string DescribeCard(const EncryptedDatabase::Card& card) {
    return card.label + ", **** " + card.number.substr(card.number.size() - 4);
}

// The browser sends an exact origin. Anything else is not from our extension.
bool IsExactOrigin(const std::string& text) {
    std::string origin;
    return WebOrigin::Normalize(text, origin) && origin == text;
}

} // namespace

bool BrowserService::Limiter::Allow(double now) {
    while (!accepted_.empty() && now - accepted_.front() >= seconds_) {
        accepted_.pop_front();
    }
    if (accepted_.size() >= count_) {
        return false;
    }
    accepted_.push_back(now);
    return true;
}

void BrowserService::Log(const Request& request, const std::string& browser,
                         Error result) const {
    if (log_ && request.command != Command::Status) {
        log_({browser, request.origin, request.command, result});
    }
}

std::optional<std::string> BrowserService::Handle(std::uint64_t connection,
                                                  const std::string& message,
                                                  EncryptedDatabase* database, double now) {
    Request request;
    Error error = BrowserProtocol::Parse(message, request);
    if (!all_.Allow(now)) {
        return BrowserProtocol::ErrorReply(request.id, Error::RateLimited);
    }
    if (error != Error::None) {
        return BrowserProtocol::ErrorReply(request.id, error);
    }
    const bool locked = database == nullptr || !database->isUnlocked();
    if (request.command == Command::Status) {
        return BrowserProtocol::StatusReply(request.id, locked);
    }

    std::string browserName;
    std::string subject; // What the question is about
    std::string reply;
    bool wait = false;
    if (locked) {
        error = Error::Locked;
    } else if (request.command == Command::Associate) {
        browserName = request.browser;
        if (pending_ || !approvals_.Allow(now)) {
            error = Error::RateLimited;
        } else if (database->listBrowsers().size() >= EncryptedDatabase::MAX_BROWSERS) {
            error = Error::Denied;
        } else {
            wait = true;
        }
    } else if (const auto name = FindBrowser(*database, request.token); !name) {
        error = Error::NotAssociated;
    } else {
        browserName = *name;
        if ((!request.origin.empty() && !IsExactOrigin(request.origin)) ||
            (!request.processor.empty() && (!IsExactOrigin(request.processor) ||
                                            request.processor == request.origin))) {
            error = Error::BadRequest;
        } else if ((request.command == Command::GetPassword ||
                    request.command == Command::CheckLogin) && !passwords_.Allow(now)) {
            error = Error::RateLimited;
        } else if (request.command == Command::SaveLogin && !saves_.Allow(now)) {
            error = Error::RateLimited;
        } else if (request.command == Command::GetCard) {
            EncryptedDatabase::Card card;
            if (!database->getCard(request.entry, card)) {
                error = Error::NotFound;
            } else if (pending_ || !approvals_.Allow(now)) {
                error = Error::RateLimited;
            } else {
                wait = true;
                subject = DescribeCard(card);
            }
        } else if (request.command == Command::UpdateLogin ||
                   (request.command == Command::GetPassword && confirm_passwords_)) {
            EncryptedDatabase::Entry entry;
            error = LoadEntry(*database, request, entry);
            if (error == Error::None && request.command == Command::GetPassword &&
                !entry.hasRecoverablePassword()) {
                error = Error::NoPassword;
            }
            if (error == Error::None && (pending_ || !approvals_.Allow(now))) {
                error = Error::RateLimited;
            }
            if (error == Error::None) {
                wait = true;
                subject = entry.username;
            }
        } else {
            error = Execute(request, *database, reply);
        }
    }
    if (wait) {
        pending_ = Pending{connection, request, browserName, subject,
                           now + APPROVAL_SECONDS, ++questions_};
        return std::nullopt;
    }
    Log(request, browserName, error);
    return error == Error::None ? reply : BrowserProtocol::ErrorReply(request.id, error);
}

Error BrowserService::Execute(const Request& request, EncryptedDatabase& database,
                              std::string& reply) {
    switch (request.command) {
        case Command::FindLogins: {
            std::vector<BrowserProtocol::Login> logins;
            for (const auto& entry : database.findByOrigin(request.origin)) {
                logins.push_back({entry.id, entry.username, entry.title});
            }
            reply = BrowserProtocol::LoginsReply(request.id, logins, MAX_LOGINS);
            return Error::None;
        }
        case Command::GetPassword: {
            EncryptedDatabase::Entry entry;
            const Error error = LoadEntry(database, request, entry);
            if (error != Error::None) {
                return error;
            }
            if (!entry.hasRecoverablePassword()) {
                return Error::NoPassword;
            }
            reply = BrowserProtocol::OkReply(
                request.id, {{"username", entry.username}, {"password", entry.password}});
            return Error::None;
        }
        // Tells whether a typed login is worth saving, without returning a password.
        case Command::CheckLogin: {
            std::string changed;
            for (const auto& summary : database.findByOrigin(request.origin)) {
                EncryptedDatabase::Entry entry;
                if (summary.username != request.username ||
                    !database.getEntry(summary.id, entry)) {
                    continue;
                }
                if (entry.hasRecoverablePassword() &&
                    database.verifyPassword(entry.id, request.password)) {
                    reply = BrowserProtocol::OkReply(request.id, {{"state", "saved"}});
                    return Error::None;
                }
                if (changed.empty()) {
                    changed = entry.id;
                }
            }
            reply = changed.empty()
                ? BrowserProtocol::OkReply(request.id, {{"state", "new"}})
                : BrowserProtocol::OkReply(request.id, {{"state", "changed"}, {"entry", changed}});
            return Error::None;
        }
        case Command::SaveLogin: {
            // A saved account is never replaced here; that needs update-login.
            for (const auto& existing : database.findByOrigin(request.origin)) {
                if (existing.username == request.username) {
                    return Error::AlreadyExists;
                }
            }
            EncryptedDatabase::Entry entry;
            entry.title = request.title.empty() ? WebOrigin::DisplayHost(request.origin)
                                                : request.title;
            entry.username = request.username;
            entry.password = request.password;
            entry.origins = {request.origin};
            entry.created_at = UnixTime();
            entry.last_used = "Never";
            if (!database.addEntry(entry)) {
                return Error::Internal;
            }
            vault_changed_ = true;
            reply = BrowserProtocol::OkReply(request.id, {{"entry", entry.id}});
            return Error::None;
        }
        case Command::GeneratePassword: {
            std::string password = GeneratePassword(request.length, request.symbols);
            SecureMemory::ScopedCleanse guard(password);
            if (password.empty()) {
                return Error::Internal;
            }
            reply = BrowserProtocol::OkReply(request.id, {{"password", password}});
            return Error::None;
        }
        case Command::FindCards: {
            std::vector<BrowserProtocol::Card> cards;
            for (const auto& card : database.listCards()) {
                cards.push_back({card.id, card.label, card.last_digits,
                                 card.exp_month + "/" + card.exp_year});
            }
            reply = BrowserProtocol::CardsReply(request.id, cards);
            return Error::None;
        }
        case Command::Lock:
            lock_requested_ = true;
            reply = BrowserProtocol::OkReply(request.id);
            return Error::None;
        case Command::Status:
        case Command::Associate:
        case Command::UpdateLogin:
        case Command::GetCard:
            break; // Answered by the caller
    }
    return Error::Internal;
}

std::optional<BrowserService::Approval> BrowserService::PendingApproval() const {
    if (!pending_) {
        return std::nullopt;
    }
    const Request& request = pending_->request;
    return Approval{pending_->number, request.command, pending_->browser, request.code, request.origin,
                    request.processor, pending_->subject};
}

Error BrowserService::Approve(const Pending& pending, EncryptedDatabase& database,
                              std::string& reply) {
    const Request& request = pending.request;
    if (request.command == Command::Associate) {
        std::string token;
        SecureMemory::ScopedCleanse guard(token);
        EncryptedDatabase::Browser browser;
        browser.name = request.browser;
        browser.created_at = UnixTime();
        // The token is sent only if its hash was saved.
        if (!GenerateToken(token) || !HashToken(token, browser.token_hash) ||
            !database.addBrowser(browser)) {
            return Error::Internal;
        }
        reply = BrowserProtocol::OkReply(request.id, {{"token", token}});
        return Error::None;
    }

    // While the question was shown, the browser may have been revoked and the entry may
    // have been edited or deleted.
    if (!FindBrowser(database, request.token)) {
        return Error::NotAssociated;
    }
    if (request.command == Command::GetCard) {
        EncryptedDatabase::Card card;
        if (!database.getCard(request.entry, card) || DescribeCard(card) != pending.subject) {
            return Error::NotFound;
        }
        reply = BrowserProtocol::OkReply(
            request.id, {{"number", card.number}, {"holder", card.holder},
                         {"month", card.exp_month}, {"year", card.exp_year}});
        return Error::None;
    }
    EncryptedDatabase::Entry entry;
    const Error error = LoadEntry(database, request, entry);
    if (error != Error::None) {
        return error;
    }
    if (entry.username != pending.subject) {
        return Error::NotFound;
    }
    if (request.command == Command::GetPassword) {
        return Execute(request, database, reply);
    }
    SecureMemory::Cleanse(entry.password);
    entry.password = request.password;
    entry.encrypted_password.clear();
    entry.salt.clear();
    if (!database.updateEntry(entry)) {
        return Error::Internal;
    }
    vault_changed_ = true;
    reply = BrowserProtocol::OkReply(request.id);
    return Error::None;
}

BrowserService::Reply BrowserService::Finish(const Pending& pending, Error error,
                                             std::string reply) {
    Log(pending.request, pending.browser, error);
    return {pending.connection,
            error == Error::None ? std::move(reply)
                                 : BrowserProtocol::ErrorReply(pending.request.id, error)};
}

std::optional<BrowserService::Reply> BrowserService::Decide(bool approved,
                                                            EncryptedDatabase* database,
                                                            double now) {
    if (auto expired = Expire(database, now)) {
        return expired;
    }
    if (!pending_) {
        return std::nullopt;
    }
    const Pending pending = std::move(*pending_);
    pending_.reset();
    std::string reply;
    const Error error = approved ? Approve(pending, *database, reply) : Error::Denied;
    return Finish(pending, error, std::move(reply));
}

std::optional<BrowserService::Reply> BrowserService::Expire(EncryptedDatabase* database,
                                                            double now) {
    if (!pending_) {
        return std::nullopt;
    }
    const bool locked = database == nullptr || !database->isUnlocked();
    if (!locked && now < pending_->deadline) {
        return std::nullopt;
    }
    const Pending pending = std::move(*pending_);
    pending_.reset();
    return Finish(pending, locked ? Error::Locked : Error::Timeout, {});
}
