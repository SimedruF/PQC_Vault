#include "BrowserIntegration.h"

#include <chrono>
#include <cstdlib>

#include "SecureMemory.h"
#include "Settings.h"
#include "imgui.h"

namespace {

constexpr double RETRY_SECONDS = 5.0;
// A question that appears under the pointer must not be answered by accident.
constexpr double ANSWER_DELAY_SECONDS = 1.0;
constexpr const char* POPUP_NAME = "Browser request";

double Now() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

BrowserIntegration::BrowserIntegration(std::function<void()> wake)
    : wake_(std::move(wake)), log_("browser_access.log"),
      service_([this](const BrowserService::LogRecord& record) {
          if (logging_) {
              log_.Write(record);
          }
      }) {}

void BrowserIntegration::Stop() {
    server_.Stop();
    service_.CancelPending();
}

void BrowserIntegration::SessionEnded() {
    server_.DropReplies(lock_connection_);
    lock_connection_ = 0;
    Send(service_.Expire(nullptr, Now()));
}

void BrowserIntegration::Send(const std::optional<BrowserService::Reply>& reply) {
    if (reply) {
        server_.Reply(reply->connection, reply->text);
    }
}

void BrowserIntegration::Update(const Settings& settings, EncryptedDatabase* database) {
    logging_ = settings.GetEnableLogging();
    service_.SetConfirmPasswords(settings.GetConfirmBrowserPasswords());
    const double now = Now();
    if (!settings.GetEnableBrowser()) {
        if (server_.IsRunning()) {
            Stop();
        }
        error_.clear();
        retry_time_ = 0.0;
        return;
    }
    if (!server_.IsRunning()) {
        if (now < retry_time_) {
            return;
        }
        retry_time_ = now + RETRY_SECONDS;
        BrowserServer::Options options;
        options.wake = wake_;
        if (const char* home = std::getenv("HOME")) {
            options.extra_directories = BrowserServer::SnapDirectories(home);
        }
        if (!server_.Start(std::move(options), error_)) {
            return;
        }
        error_.clear();
    }

    if (service_.PendingApproval() && !server_.IsConnected(service_.PendingConnection())) {
        service_.CancelPending();
    }
    Send(service_.Expire(database, now));

    BrowserServer::Message message;
    while (server_.Take(message)) {
        auto reply = service_.Handle(message.connection, message.text, database, now);
        SecureMemory::Cleanse(message.text);
        if (reply) {
            server_.Reply(message.connection, std::move(*reply));
        }
        if (service_.HasLockRequest()) {
            lock_connection_ = message.connection;
            break; // Anything after this must find the vault locked
        }
    }
    const auto approval = service_.PendingApproval();
    if (approval && approval->number != announced_) {
        announced_ = approval->number;
        attention_ = true;
    }
}

void BrowserIntegration::DrawApproval(EncryptedDatabase* database) {
    const auto approval = service_.PendingApproval();
    const double now = Now();
    // Opening it now would close another dialog and lose what was typed there.
    if (approval && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId |
                                                ImGuiPopupFlags_AnyPopupLevel)) {
        ImGui::OpenPopup(POPUP_NAME);
    }
    ImGui::SetNextWindowSize(ImVec2(Settings::DialogSize(460.0f, 0.0f).x, 0.0f),
                             ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(POPUP_NAME, nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    if (!approval) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    if (approval->number != shown_) {
        shown_ = approval->number;
        shown_time_ = now;
    }

    const Settings& settings = Settings::Instance();
    if (approval->command == BrowserProtocol::Command::Associate) {
        settings.DialogHeader(Settings::UiIcon::Lock, "Connect a browser?",
                              "It will be able to request passwords and see the names and last digits of your "
                              "cards until you revoke it in Settings.");
        ImGui::TextWrapped("Name given by the browser: %s", approval->browser.c_str());
        ImGui::Spacing();
        ImGui::Text("Code: %s %s", approval->code.substr(0, 3).c_str(),
                    approval->code.substr(3).c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("Approve only if you started this and the browser shows the same "
                           "code.");
    } else {
        if (approval->command == BrowserProtocol::Command::GetPassword) {
            settings.DialogHeader(Settings::UiIcon::Lock, "Send a password?",
                                  "Approve only if you are signing in now.");
        } else if (approval->command == BrowserProtocol::Command::GetCard) {
            settings.DialogHeader(Settings::UiIcon::Warning, "Send a payment card?",
                                  approval->processor.empty()
                                      ? "Approve only if you are paying on this website now. "
                                        "Check its address."
                                      : "Approve only if you are paying on this website now. "
                                        "Check both addresses.");
        } else {
            settings.DialogHeader(Settings::UiIcon::Warning, "Replace a saved password?",
                                  "The current password will be lost.");
        }
        ImGui::TextWrapped("Website: %s", approval->origin.c_str());
        if (!approval->processor.empty()) {
            ImGui::TextWrapped("Sent to its payment frame: %s", approval->processor.c_str());
        }
        ImGui::TextWrapped(approval->command == BrowserProtocol::Command::GetCard
                               ? "Card: %s" : "Username: %s", approval->subject.c_str());
        ImGui::TextWrapped("Requested by: %s", approval->browser.c_str());
    }
    ImGui::Spacing();

    bool approved = false;
    bool answered = settings.Button("Deny", Settings::ButtonVariant::Secondary, 140.0f) ||
                    ImGui::IsKeyPressed(ImGuiKey_Escape);
    ImGui::SameLine();
    ImGui::BeginDisabled(now - shown_time_ < ANSWER_DELAY_SECONDS);
    if (settings.Button("Approve", Settings::ButtonVariant::Primary, 140.0f) && !answered) {
        approved = true;
        answered = true;
    }
    ImGui::EndDisabled();
    if (answered) {
        Send(service_.Decide(approved, database, now));
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

std::string BrowserIntegration::StatusText() const {
    if (!error_.empty()) {
        return error_;
    }
    if (server_.HasSkippedDirectory()) {
        return "On, but not for every snap browser. Run browser_bridge/install.sh again.";
    }
    return server_.IsRunning() ? "On. Approved browsers can connect."
                               : "Off. No browser can connect.";
}
