#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "BrowserProtocol.h"
#include "EncryptedDatabase.h"

// Decides what a browser receives. Runs on the main thread, next to the vault, and
// does not know about sockets or windows. Times are seconds from a steady clock.
class BrowserService {
public:
    static constexpr double APPROVAL_SECONDS = 60.0;
    static constexpr std::size_t MAX_LOGINS = 50;
    static constexpr std::size_t MAX_BROWSERS = 16;

    struct LogRecord {
        std::string browser; // Empty if the browser is not approved
        std::string origin;
        BrowserProtocol::Command command;
        BrowserProtocol::Error result;
    };

    struct Reply {
        std::uint64_t connection;
        std::string text;
    };

    // A decision that only the user can make, shown by the application.
    struct Approval {
        unsigned number; // Different for every question
        BrowserProtocol::Command command; // Associate or UpdateLogin
        std::string browser;
        std::string code;     // Associate
        std::string origin;   // UpdateLogin
        std::string username; // UpdateLogin
    };

    explicit BrowserService(std::function<void(const LogRecord&)> log = {})
        : log_(std::move(log)) {}
    ~BrowserService() { Forget(); }

    BrowserService(const BrowserService&) = delete;
    BrowserService& operator=(const BrowserService&) = delete;

    // Approved browsers belong to one account. Another account starts with none.
    void SetAccount(const std::string& account);

    // Returns the reply, or nothing while the user has to decide. database is null
    // while the vault is locked.
    std::optional<std::string> Handle(std::uint64_t connection, const std::string& message,
                                      EncryptedDatabase* database, double now);

    std::optional<Approval> PendingApproval() const;
    std::uint64_t PendingConnection() const { return pending_ ? pending_->connection : 0; }
    std::optional<Reply> Decide(bool approved, EncryptedDatabase* database, double now);
    // Ends a request that waited too long or whose vault was locked meanwhile.
    std::optional<Reply> Expire(EncryptedDatabase* database, double now);
    // The browser is gone; there is nobody to answer.
    void CancelPending() { pending_.reset(); }

    // Revokes every browser.
    void Forget();
    std::size_t BrowserCount() const { return browsers_.size(); }

    // True once after a browser asked for a lock, or changed the vault.
    bool HasLockRequest() const { return lock_requested_; }
    bool TakeLockRequest() { return std::exchange(lock_requested_, false); }
    bool TakeVaultChange() { return std::exchange(vault_changed_, false); }

private:
    using Digest = std::array<std::uint8_t, 32>;

    struct Browser {
        std::string name;
        Digest token_hash;
    };

    struct Pending {
        std::uint64_t connection;
        BrowserProtocol::Request request;
        std::string browser;
        std::string username;
        double deadline;
        unsigned number;
    };

    class Limiter {
    public:
        Limiter(std::size_t count, double seconds) : count_(count), seconds_(seconds) {}
        bool Allow(double now);

    private:
        std::size_t count_;
        double seconds_;
        std::deque<double> accepted_;
    };

    const Browser* FindBrowser(const std::string& token) const;
    void Log(const BrowserProtocol::Request& request, const std::string& browser,
             BrowserProtocol::Error result) const;
    BrowserProtocol::Error Execute(const BrowserProtocol::Request& request,
                                   EncryptedDatabase& database, std::string& reply);
    BrowserProtocol::Error Approve(const Pending& pending, EncryptedDatabase& database,
                                   std::string& reply);
    Reply Finish(const Pending& pending, BrowserProtocol::Error error, std::string reply);

    std::function<void(const LogRecord&)> log_;
    std::string account_;
    std::vector<Browser> browsers_;
    std::optional<Pending> pending_;
    unsigned questions_ = 0;
    bool lock_requested_ = false;
    bool vault_changed_ = false;
    Limiter all_{10, 1.0};
    Limiter passwords_{10, 60.0};
    Limiter approvals_{5, 60.0};
};
