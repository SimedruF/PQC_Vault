#pragma once

#include <functional>
#include <string>

#include "BrowserLog.h"
#include "BrowserServer.h"
#include "BrowserService.h"

// Connects the browser server to the application: the setting, the open vault, the
// log and the questions that the user has to answer. Used on the main thread.
class BrowserIntegration {
public:
    explicit BrowserIntegration(std::function<void()> wake);

    // Call in every loop, also while minimized. database is null while locked.
    void Update(bool enabled, bool logging, EncryptedDatabase* database);
    // Shows the pending question, if any. Call inside a frame.
    void DrawApproval(EncryptedDatabase* database);
    // Call before the windows are destroyed.
    void Stop();

    void SessionOpened(const std::string& account) { service_.SetAccount(account); }
    // Approved browsers stay approved after a lock, not after a logout.
    void SessionEnded(bool logged_out);

    bool TakeLockRequest() { return service_.TakeLockRequest(); }
    bool TakeVaultChange() { return service_.TakeVaultChange(); }
    // True once for each new question.
    bool TakeAttention() { return std::exchange(attention_, false); }
    std::string StatusText() const;

private:
    void Send(const std::optional<BrowserService::Reply>& reply);

    std::function<void()> wake_;
    BrowserLog log_;
    BrowserService service_;
    BrowserServer server_;
    std::string error_;
    bool logging_ = false;
    double retry_time_ = 0.0;
    std::uint64_t lock_connection_ = 0;
    bool attention_ = false;
    unsigned announced_ = 0;    // Last question that asked for attention
    unsigned shown_ = 0;        // Question on the screen
    double shown_time_ = 0.0;
};
