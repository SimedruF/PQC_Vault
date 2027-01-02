#include "DatabaseManagerWindow.h"
#include "PasswordGenerator.h"
#include "Settings.h"
#include "WebOrigin.h"
#include <imgui.h>
#include <iostream>
#include <algorithm>
#include <ctime>
#include <chrono>
#include <array>
#include <cstring>
#include <filesystem>
#include <cstdio>
#include <sstream>
#include <openssl/rand.h>

namespace {

ImVec4 ErrorColor() {
    const auto colors = Settings::Instance().GetThemeColors();
    return ImVec4(colors.errorText[0], colors.errorText[1],
                  colors.errorText[2], colors.errorText[3]);
}

ImVec4 SuccessColor() {
    const auto colors = Settings::Instance().GetThemeColors();
    return ImVec4(colors.successText[0], colors.successText[1],
                  colors.successText[2], colors.successText[3]);
}

// Continue on the same line only if the next button fits; otherwise wrap.
void SameLineIfFits(const char* nextLabel) {
    const float nextEnd = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x +
                          Settings::ButtonWidth(nextLabel);
    if (nextEnd <= ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) {
        ImGui::SameLine();
    }
}

constexpr std::chrono::seconds CLIPBOARD_CLEAR_DELAY{30};

} // namespace

DatabaseManagerWindow::DatabaseManagerWindow(std::shared_ptr<EncryptedDatabase> database)
    : database_(database), show_window_(false), show_add_entry_popup_(false),
      show_edit_entry_popup_(false), show_delete_confirmation_(false),
      show_export_backup_popup_(false), show_import_backup_popup_(false),
      show_backup_password_(false), confirm_restore_(false),
      show_passwords_(false), password_verified_(false), message_timer_(0.0f) {
    
    // Initialize buffers
    memset(search_buffer_, 0, sizeof(search_buffer_));
    memset(new_username_, 0, sizeof(new_username_));
    memset(new_email_, 0, sizeof(new_email_));
    memset(new_title_, 0, sizeof(new_title_));
    memset(new_origins_, 0, sizeof(new_origins_));
    memset(new_notes_, 0, sizeof(new_notes_));
    memset(new_password_, 0, sizeof(new_password_));
    memset(confirm_password_, 0, sizeof(confirm_password_));
    memset(verification_password_, 0, sizeof(verification_password_));
    memset(backup_path_, 0, sizeof(backup_path_));
    memset(backup_password_, 0, sizeof(backup_password_));
    memset(backup_confirm_password_, 0, sizeof(backup_confirm_password_));
    
    // Load the initial list
    updateFilteredEntries();
}

DatabaseManagerWindow::~DatabaseManagerWindow() {
    clearCopiedPassword();
    clearSensitiveUiState();
}

void DatabaseManagerWindow::render() {
    expireCopiedPassword();
    if (!show_window_) {
        return;
    }
    
    // Update message timer
    if (message_timer_ > 0.0f) {
        message_timer_ -= ImGui::GetIO().DeltaTime;
        if (message_timer_ <= 0.0f) {
            error_message_.clear();
            success_message_.clear();
        }
    }
    
    Settings::PrepareFloatingWindow(ImVec2(800.0f, 600.0f));
    const bool windowOpen =
        ImGui::Begin("Database Manager", &show_window_, ImGuiWindowFlags_MenuBar);
    Settings::KeepWindowInViewport();
    if (windowOpen) {
        
        // Menu bar
        if (ImGui::BeginMenuBar()) {
            if (ImGui::BeginMenu("Database")) {
                if (ImGui::MenuItem("Statistics")) {
                    show_statistics_popup_ = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Export Backup")) {
                    const auto now = std::chrono::system_clock::to_time_t(
                        std::chrono::system_clock::now());
                    const std::filesystem::path databasePath(database_->getDatabasePath());
                    const std::filesystem::path suggested =
                        std::filesystem::path("backups") /
                        (databasePath.stem().string() + "-" + std::to_string(now) +
                         ".pqcbak");
                    std::snprintf(backup_path_, sizeof(backup_path_), "%s",
                                  suggested.string().c_str());
                    clearBackupSensitiveState();
                    show_export_backup_popup_ = true;
                }
                if (ImGui::MenuItem("Import Backup")) {
                    backup_path_[0] = '\0';
                    clearBackupSensitiveState();
                    show_import_backup_popup_ = true;
                }
                if (ImGui::MenuItem("Import from Browser")) {
                    csv_import_.Open();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Change Master Password")) {
                    request_ = Request::ChangeMasterPassword;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View")) {
                ImGui::Checkbox("Show Typed Passwords", &show_passwords_);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Help")) {
                if (ImGui::MenuItem("About")) {
                    request_ = Request::About;
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }
        
        // Show messages
        if (!error_message_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ErrorColor());
            ImGui::TextWrapped("%s", error_message_.c_str());
            ImGui::PopStyleColor();
        }
        if (!success_message_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, SuccessColor());
            ImGui::TextWrapped("%s", success_message_.c_str());
            ImGui::PopStyleColor();
        }
        
        // Main content
        renderToolbar();
        ImGui::Separator();
        
        renderSearchBar();
        ImGui::Separator();
        
        // Split panes
        ImGui::BeginChild("EntryList", ImVec2(ImGui::GetContentRegionAvail().x * 0.4f, 0), true);
        renderEntryList();
        ImGui::EndChild();
        
        ImGui::SameLine();
        
        ImGui::BeginChild("EntryDetails", ImVec2(0, 0), true);
        renderEntryDetails();
        ImGui::EndChild();
        
        // Handle popups
        renderAddEntryPopup();
        renderEditEntryPopup();
        renderDeleteConfirmation();
        renderBackupPopups();
        renderStatisticsPopup();
        cards_.Draw(*database_, [this](const std::string& secret) { return copySecret(secret); });
        if (csv_import_.Draw(*database_)) {
            updateFilteredEntries();
        }
        
    }
    ImGui::End();
    if (!show_window_) {
        clearSensitiveUiState();
    }
}

void DatabaseManagerWindow::renderToolbar() {
    if (ImGui::Button("Add Entry")) {
        show_add_entry_popup_ = true;
        clearInputFields();
    }
    
    SameLineIfFits("Edit Entry");
    if (ImGui::Button("Edit Entry")) {
        if (!selected_id_.empty()) {
            beginEditEntry();
        } else {
            showError("Select an entry to edit");
        }
    }
    
    SameLineIfFits("Delete Entry");
    if (ImGui::Button("Delete Entry")) {
        if (!selected_id_.empty()) {
            show_delete_confirmation_ = true;
        } else {
            showError("Select an entry to delete");
        }
    }
    
    SameLineIfFits("Refresh");
    if (ImGui::Button("Refresh")) {
        updateFilteredEntries();
        showSuccess("List refreshed");
    }
    
    SameLineIfFits("Generate Password");
    if (ImGui::Button("Generate Password")) {
        // Opens the new-entry form with the generated password already filled in.
        clearInputFields();
        show_add_entry_popup_ = generatePassword();
    }

    SameLineIfFits("Cards");
    if (ImGui::Button("Cards")) {
        cards_.Open();
    }
}

void DatabaseManagerWindow::renderSearchBar() {
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Search:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(300);
    if (ImGui::InputText("##search", search_buffer_, sizeof(search_buffer_))) {
        updateFilteredEntries();
    }
    
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        memset(search_buffer_, 0, sizeof(search_buffer_));
        updateFilteredEntries();
    }
}

void DatabaseManagerWindow::renderEntryList() {
    ImGui::Text("Entries (%zu)", filtered_entries_.size());
    ImGui::Separator();
    
    // Entries are sorted by title, so each title is shown once above its accounts.
    const std::string* group = nullptr;
    const auto* clicked = static_cast<const EncryptedDatabase::EntrySummary*>(nullptr);
    for (const auto& entry : filtered_entries_) {
        if (group == nullptr || *group != entry.title) {
            group = &entry.title;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", entry.title.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PushID(entry.id.c_str());
        ImGui::Indent();
        // "###" keeps a username that contains "##" visible and the id stable.
        if (ImGui::Selectable("###entry", entry.id == selected_id_)) {
            clicked = &entry;
        }
        const ImVec2 position = ImGui::GetItemRectMin();
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Edit")) {
                selectEntry(entry);
                beginEditEntry();
            }
            if (ImGui::MenuItem("Delete")) {
                selectEntry(entry);
                show_delete_confirmation_ = true;
            }
            ImGui::EndPopup();
        }
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(position.x + ImGui::GetStyle().ItemSpacing.x * 0.5f,
                   position.y + ImGui::GetStyle().ItemSpacing.y * 0.5f),
            ImGui::GetColorU32(ImGuiCol_Text), entry.username.c_str());
        ImGui::Unindent();
        ImGui::PopID();
    }
    if (clicked != nullptr) {
        selectEntry(*clicked);
    }
}

// Timestamps are stored as Unix seconds; anything else (such as "Never") is shown as it is.
static std::string FormatTimestamp(const std::string& value) {
    if (value.empty() || value.size() > 11 ||
        value.find_first_not_of("0123456789") != std::string::npos) {
        return value;
    }
    const std::time_t seconds = static_cast<std::time_t>(std::stoll(value));
    const std::tm* local = std::localtime(&seconds);
    char text[32];
    if (local == nullptr || std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", local) == 0) {
        return value;
    }
    return text;
}

void DatabaseManagerWindow::renderEntryDetails() {
    if (selected_id_.empty()) {
        ImGui::Text("Select an entry to view details");
        return;
    }
    
    EncryptedDatabase::Entry record;
    if (database_->getEntry(selected_id_, record)) {
        ImGui::TextWrapped("%s", record.title.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("Username: %s", record.username.c_str());
        if (!record.email.empty()) {
            ImGui::TextWrapped("Email: %s", record.email.c_str());
        }
        for (const auto& origin : record.origins) {
            ImGui::TextWrapped("Website: %s", origin.c_str());
        }
        if (!record.unconfirmed_address.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ErrorColor());
            ImGui::TextWrapped("Address to confirm: %s", record.unconfirmed_address.c_str());
            ImGui::PopStyleColor();
            ImGui::TextWrapped("This older text is not an exact https address. "
                               "Edit the entry to correct it.");
        }
        
        if (record.hasRecoverablePassword()) {
            if (reveal_password_) {
                ImGui::TextUnformatted("Password:");
                ImGui::SameLine();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(record.password.c_str());
                ImGui::PopTextWrapPos();
            } else {
                ImGui::TextUnformatted("Password: ********");
            }
            if (ImGui::Button(reveal_password_ ? "Hide Password" : "Show Password")) {
                reveal_password_ = !reveal_password_;
            }
            SameLineIfFits("Copy Password");
            if (ImGui::Button("Copy Password")) {
                if (copySecret(record.password)) {
                    showSuccess("Password copied; the clipboard is cleared in 30 seconds");
                } else {
                    showError("Failed to copy the password");
                }
            }
        }
        
        ImGui::Text("Created: %s", FormatTimestamp(record.created_at).c_str());
        ImGui::Text("Last Used: %s", FormatTimestamp(record.last_used).c_str());
        if (!record.notes.empty()) {
            ImGui::TextUnformatted("Notes:");
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(record.notes.c_str());
            ImGui::PopTextWrapPos();
        }
        
        ImGui::Separator();
        
        if (!record.hasRecoverablePassword()) {
            ImGui::TextWrapped("This entry was saved by an older version, which kept only a "
                               "verifier. Its password cannot be shown. Edit the entry and "
                               "enter the password again to store it.");
            ImGui::Text("Verify Password:");
            if (ImGui::InputText("##verifyPassword", verification_password_,
                                 sizeof(verification_password_), ImGuiInputTextFlags_Password)) {
                password_verified_ = false;
            }

            SameLineIfFits("Verify");
            if (ImGui::Button("Verify")) {
                SecureMemory::SecureString submittedPassword(verification_password_);
                SecureMemory::Cleanse(verification_password_);
                password_verified_ = !submittedPassword.empty() &&
                    database_->verifyPassword(selected_id_, submittedPassword.get());
                if (password_verified_) {
                    showSuccess("Password verified successfully!");
                } else {
                    showError("Password verification failed!");
                }
            }

            if (password_verified_) {
                ImGui::PushStyleColor(ImGuiCol_Text, SuccessColor());
                ImGui::TextWrapped("Password verified; plaintext was discarded.");
                ImGui::PopStyleColor();
            }

            ImGui::Separator();
        }
        
        if (ImGui::Button("Mark as Used Now")) {
            record.last_used = std::to_string(std::chrono::system_clock::to_time_t(
                std::chrono::system_clock::now()));
            if (database_->updateEntry(record)) {
                showSuccess("Last use updated");
            } else {
                showError("Failed to update the last use");
            }
        }
    } else {
        ImGui::Text("Failed to load the entry");
    }
}

bool DatabaseManagerWindow::generatePassword() {
    std::string password =
        GeneratePassword(static_cast<std::size_t>(generated_length_), generated_symbols_);
    if (password.empty()) {
        showError("Failed to generate a password");
        return false;
    }
    std::snprintf(new_password_, sizeof(new_password_), "%s", password.c_str());
    std::snprintf(confirm_password_, sizeof(confirm_password_), "%s", password.c_str());
    SecureMemory::Cleanse(password);
    return true;
}

// Fields shared by the add and edit dialogs.
void DatabaseManagerWindow::renderEntryForm(bool editing) {
    if (!error_message_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ErrorColor());
        ImGui::TextWrapped("%s", error_message_.c_str());
        ImGui::PopStyleColor();
    }
    // Fixed width: the dialog is sized from its content, labels included.
    const float fieldWidth = Settings::DialogSize(300.0f, 0.0f).x;
    const float lineHeight = ImGui::GetTextLineHeight();
    const float padding = ImGui::GetStyle().FramePadding.y * 2.0f;
    ImGui::PushItemWidth(fieldWidth);
    ImGui::InputText("Username", new_username_, sizeof(new_username_));
    const ImGuiInputTextFlags passwordFlags =
        show_passwords_ ? ImGuiInputTextFlags_None : ImGuiInputTextFlags_Password;
    ImGui::InputText(editing ? "New Password" : "Password", new_password_,
                     sizeof(new_password_), passwordFlags);
    ImGui::InputText("Confirm Password", confirm_password_, sizeof(confirm_password_),
                     passwordFlags);
    ImGui::Checkbox("Show passwords", &show_passwords_);
    if (editing) {
        ImGui::TextDisabled("Leave both empty to keep the current password.");
    }
    if (ImGui::Button("Generate Password")) {
        generatePassword();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Settings::DialogSize(110.0f, 0.0f).x);
    ImGui::SliderInt("##length", &generated_length_, 8, 128, "%d characters",
                     ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::Checkbox("Symbols", &generated_symbols_);
    ImGui::InputTextMultiline("Websites", new_origins_, sizeof(new_origins_),
                              ImVec2(fieldWidth, lineHeight * 2.0f + padding));
    ImGui::TextDisabled("One https address per line, such as example.com");
    ImGui::InputTextWithHint("Title", "Website name when empty", new_title_,
                             sizeof(new_title_));
    ImGui::InputTextWithHint("Email", "Optional", new_email_, sizeof(new_email_));
    ImGui::InputTextMultiline("Notes", new_notes_, sizeof(new_notes_),
                              ImVec2(fieldWidth, lineHeight * 2.0f + padding));
    ImGui::PopItemWidth();
    ImGui::Separator();
}

void DatabaseManagerWindow::renderAddEntryPopup() {
    if (show_add_entry_popup_) {
        ImGui::OpenPopup("Add Entry");
        show_add_entry_popup_ = false; // Reset flag after opening
    }
    
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Add Entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        renderEntryForm(false);
        if (ImGui::Button("Save Entry") && addNewEntry()) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            clearInputFields();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DatabaseManagerWindow::renderEditEntryPopup() {
    if (show_edit_entry_popup_) {
        ImGui::OpenPopup("Edit Entry");
        show_edit_entry_popup_ = false; // Reset flag after opening
    }
    
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Edit Entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        renderEntryForm(true);
        if (ImGui::Button("Save Changes") && editEntry()) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            clearInputFields();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DatabaseManagerWindow::renderDeleteConfirmation() {
    if (show_delete_confirmation_) {
        ImGui::OpenPopup("Delete Entry");
        show_delete_confirmation_ = false; // Reset flag after opening
    }
    
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Delete Entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Are you sure you want to delete this entry?");
        ImGui::Text("   %s", selected_title_.c_str());
        ImGui::Text("This action cannot be undone!");
        
        ImGui::Separator();
        
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.2f, 0.2f, 1.0f));
        if (ImGui::Button("Delete Forever")) {
            deleteEntry();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor();
        
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        
        ImGui::EndPopup();
    }
}

void DatabaseManagerWindow::renderBackupPopups() {
    if (show_export_backup_popup_) {
        ImGui::OpenPopup("Export Encrypted Backup");
        show_export_backup_popup_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Export Encrypted Backup", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("The backup key is independent of the master password. "
                           "Store it offline; the backup cannot be restored without it.");
        if (!error_message_.empty()) {
            ImGui::TextColored(ErrorColor(), "%s",
                               error_message_.c_str());
        } else if (!success_message_.empty()) {
            ImGui::TextColored(SuccessColor(), "%s",
                               success_message_.c_str());
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("Backup path", backup_path_, sizeof(backup_path_));

        const ImGuiInputTextFlags passwordFlags =
            show_backup_password_ ? ImGuiInputTextFlags_None : ImGuiInputTextFlags_Password;
        ImGui::SetNextItemWidth(360.0f);
        ImGui::InputText("Backup key", backup_password_, sizeof(backup_password_), passwordFlags);
        ImGui::SetNextItemWidth(360.0f);
        ImGui::InputText("Confirm key", backup_confirm_password_,
                         sizeof(backup_confirm_password_), passwordFlags);
        ImGui::Checkbox("Show backup key", &show_backup_password_);

        if (ImGui::Button("Generate 256-bit recovery key")) {
            std::string generated;
            if (database_->generateRecoveryKey(generated)) {
                std::snprintf(backup_password_, sizeof(backup_password_), "%s",
                              generated.c_str());
                std::snprintf(backup_confirm_password_, sizeof(backup_confirm_password_), "%s",
                              generated.c_str());
                show_backup_password_ = true;
                showSuccess("Recovery key generated. Save it before closing this dialog.");
            } else {
                showError("Could not generate a recovery key.");
            }
            SecureMemory::Cleanse(generated);
        }

        ImGui::Separator();
        if (ImGui::Button("Export", ImVec2(120, 0))) {
            SecureMemory::SecureString submittedKey(backup_password_);
            SecureMemory::SecureString confirmation(backup_confirm_password_);
            SecureMemory::Cleanse(backup_password_);
            SecureMemory::Cleanse(backup_confirm_password_);
            if (backup_path_[0] == '\0' || submittedKey.size() < 12) {
                showError("Choose a path and use a backup key of at least 12 characters.");
            } else if (!submittedKey.equals(confirmation.get())) {
                showError("Backup keys do not match.");
            } else if (database_->exportBackup(backup_path_, submittedKey.get())) {
                showSuccess("Encrypted backup exported successfully.");
                clearBackupSensitiveState();
                ImGui::CloseCurrentPopup();
            } else {
                showError("Backup export failed; an existing backup was not modified.");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            clearBackupSensitiveState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (show_import_backup_popup_) {
        ImGui::OpenPopup("Restore Encrypted Backup");
        show_import_backup_popup_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Restore Encrypted Backup", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Restore replaces the current credential database only after "
                           "the complete backup has been authenticated and validated.");
        if (!error_message_.empty()) {
            ImGui::TextColored(ErrorColor(), "%s",
                               error_message_.c_str());
        }
        ImGui::Separator();
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("Backup path", backup_path_, sizeof(backup_path_));
        ImGui::SetNextItemWidth(360.0f);
        ImGui::InputText("Backup key", backup_password_, sizeof(backup_password_),
                         show_backup_password_ ? ImGuiInputTextFlags_None
                                               : ImGuiInputTextFlags_Password);
        ImGui::Checkbox("Show backup key", &show_backup_password_);
        ImGui::Checkbox("I understand that current database records will be replaced",
                        &confirm_restore_);

        ImGui::Separator();
        if (ImGui::Button("Authenticate and Restore")) {
            SecureMemory::SecureString submittedKey(backup_password_);
            SecureMemory::Cleanse(backup_password_);
            if (backup_path_[0] == '\0' || submittedKey.empty()) {
                showError("Select a backup and enter its backup key.");
            } else if (!confirm_restore_) {
                showError("Confirm replacement of the current database first.");
            } else if (database_->importBackup(backup_path_, submittedKey.get())) {
                selected_id_.clear();
                selected_title_.clear();
                password_verified_ = false;
                updateFilteredEntries();
                showSuccess("Backup authenticated and restored successfully.");
                clearBackupSensitiveState();
                ImGui::CloseCurrentPopup();
            } else {
                showError("Restore failed. The current database remains unchanged.");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            clearBackupSensitiveState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

static std::string LowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return text;
}

void DatabaseManagerWindow::updateFilteredEntries() {
    const std::string term = LowerAscii(search_buffer_);
    const auto contains = [&term](const std::string& value) {
        return LowerAscii(value).find(term) != std::string::npos;
    };
    filtered_entries_ = database_->listEntries();
    filtered_entries_.erase(
        std::remove_if(filtered_entries_.begin(), filtered_entries_.end(),
                       [&](const auto& entry) {
                           return !contains(entry.title) && !contains(entry.username) &&
                                  !contains(entry.email) &&
                                  !contains(entry.unconfirmed_address) &&
                                  std::none_of(entry.origins.begin(), entry.origins.end(),
                                               contains);
                       }),
        filtered_entries_.end());
}

bool DatabaseManagerWindow::addNewEntry() {
    EncryptedDatabase::Entry entry;
    if (!readForm(entry, true)) {
        return false;
    }
    entry.created_at = std::to_string(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    entry.last_used = "Never";
    if (!database_->addEntry(entry)) {
        showError("Failed to save the entry");
        return false;
    }
    clearInputFields();
    updateFilteredEntries();
    selectEntry({entry.id, entry.title, entry.username, entry.email, {}, {}});
    showSuccess("Entry saved");
    return true;
}

void DatabaseManagerWindow::selectEntry(const EncryptedDatabase::EntrySummary& entry) {
    selected_id_ = entry.id;
    selected_title_ = entry.title + " (" + entry.username + ")";
    password_verified_ = false;
    reveal_password_ = false;
    SecureMemory::Cleanse(verification_password_);
}

bool DatabaseManagerWindow::copySecret(const std::string& secret) {
    if (!copied_password_.assign(secret)) {
        return false;
    }
    ImGui::SetClipboardText(copied_password_.get().c_str());
    clipboard_clear_time_ = std::chrono::steady_clock::now() + CLIPBOARD_CLEAR_DELAY;
    return true;
}

void DatabaseManagerWindow::expireCopiedPassword() {
    if (!copied_password_.empty() &&
        std::chrono::steady_clock::now() >= clipboard_clear_time_) {
        clearCopiedPassword();
    }
}

void DatabaseManagerWindow::clearCopiedPassword() {
    // Leave the clipboard alone if something else was copied in the meantime.
    if (!copied_password_.empty() && ImGui::GetCurrentContext() != nullptr) {
        const char* current = ImGui::GetClipboardText();
        if (current != nullptr && copied_password_.equals(current)) {
            ImGui::SetClipboardText("");
        }
    }
    copied_password_.clear();
}

void DatabaseManagerWindow::renderStatisticsPopup() {
    if (show_statistics_popup_) {
        ImGui::OpenPopup("Database Statistics");
        show_statistics_popup_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(Settings::DialogSize(480.0f, 0.0f).x, 0.0f),
                             ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Database Statistics", nullptr, ImGuiWindowFlags_NoResize)) {
        if (ImGui::IsWindowAppearing()) {
            statistics_ = database_->getStatistics();
        }
        for (const auto& [name, value] : statistics_) {
            ImGui::TextWrapped("%s: %s", name.c_str(), value.c_str());
        }
        ImGui::Separator();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DatabaseManagerWindow::beginEditEntry() {
    clearInputFields();
    EncryptedDatabase::Entry entry;
    if (!database_->getEntry(selected_id_, entry)) {
        showError("Failed to load the entry");
        return;
    }
    // An older address is offered for correction together with the exact ones.
    std::string addresses;
    for (const auto& origin : entry.origins) {
        addresses += origin + "\n";
    }
    addresses += entry.unconfirmed_address;

    // Refuse to edit values that do not fit, instead of truncating them on save.
    const auto load = [](auto& buffer, const std::string& value) {
        return value.size() < sizeof(buffer) &&
               std::snprintf(buffer, sizeof(buffer), "%s", value.c_str()) >= 0;
    };
    if (!load(new_title_, entry.title) || !load(new_username_, entry.username) ||
        !load(new_email_, entry.email) || !load(new_origins_, addresses) ||
        !load(new_notes_, entry.notes)) {
        clearInputFields();
        showError("This entry is too long to edit here");
        return;
    }
    error_message_.clear();
    show_edit_entry_popup_ = true;
}

bool DatabaseManagerWindow::editEntry() {
    // Start from the stored entry to keep the fields that are not edited.
    EncryptedDatabase::Entry entry;
    if (!database_->getEntry(selected_id_, entry)) {
        showError("Failed to load the entry");
        return false;
    }
    if (!readForm(entry, false)) {
        return false;
    }
    if (!database_->updateEntry(entry)) {
        showError("Failed to save changes. The existing entry was not modified.");
        return false;
    }
    clearInputFields();
    updateFilteredEntries();
    selectEntry({entry.id, entry.title, entry.username, entry.email, {}, {}});
    showSuccess("Entry updated");
    return true;
}

void DatabaseManagerWindow::deleteEntry() {
    if (database_->deleteEntry(selected_id_)) {
        showSuccess("Entry deleted");
        updateFilteredEntries();
        selected_id_.clear();
        selected_title_.clear();
    } else {
        showError("Failed to delete the entry");
    }
}

void DatabaseManagerWindow::clearInputFields() {
    memset(new_username_, 0, sizeof(new_username_));
    memset(new_email_, 0, sizeof(new_email_));
    memset(new_title_, 0, sizeof(new_title_));
    memset(new_origins_, 0, sizeof(new_origins_));
    SecureMemory::Cleanse(new_notes_);
    SecureMemory::Cleanse(new_password_);
    SecureMemory::Cleanse(confirm_password_);
}

bool DatabaseManagerWindow::readForm(EncryptedDatabase::Entry& entry, bool password_required) {
    if (new_username_[0] == '\0') {
        showError("Username cannot be empty");
        return false;
    }
    if (password_required && new_password_[0] == '\0') {
        showError("Password cannot be empty");
        return false;
    }
    if (strcmp(new_password_, confirm_password_) != 0) {
        showError("Passwords do not match");
        return false;
    }

    std::vector<std::string> origins;
    std::istringstream lines(new_origins_);
    for (std::string line; std::getline(lines, line);) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) {
            continue;
        }
        std::string origin;
        if (!WebOrigin::Normalize(line, origin)) {
            showError("Not an exact https address: " + line);
            return false;
        }
        if (std::find(origins.begin(), origins.end(), origin) == origins.end()) {
            origins.push_back(origin);
        }
    }

    entry.title = new_title_;
    if (entry.title.empty()) {
        entry.title = origins.empty() ? new_username_ : WebOrigin::DisplayHost(origins.front());
    }
    entry.username = new_username_;
    entry.email = new_email_;
    entry.origins = origins;
    entry.unconfirmed_address.clear();
    entry.notes = new_notes_;
    if (!EncryptedDatabase::isStorableField(entry.title) ||
        !EncryptedDatabase::isStorableField(entry.username) ||
        !EncryptedDatabase::isStorableField(entry.email) ||
        !EncryptedDatabase::isStorableText(entry.notes)) {
        showError("Fields cannot contain control characters");
        return false;
    }
    if (new_password_[0] != '\0') {
        SecureMemory::Cleanse(entry.password);
        entry.password = new_password_;
        entry.salt.clear();
        entry.encrypted_password.clear();
    }
    return true;
}

void DatabaseManagerWindow::showError(const std::string& message) {
    error_message_ = message;
    success_message_.clear();
    message_timer_ = 5.0f;
}

void DatabaseManagerWindow::showSuccess(const std::string& message) {
    success_message_ = message;
    error_message_.clear();
    message_timer_ = 3.0f;
}

void DatabaseManagerWindow::setVisible(bool show) {
    show_window_ = show;
    if (!show) {
        clearSensitiveUiState();
    }
}

void DatabaseManagerWindow::clearSensitiveUiState() {
    SecureMemory::Cleanse(new_password_);
    SecureMemory::Cleanse(confirm_password_);
    SecureMemory::Cleanse(verification_password_);
    clearBackupSensitiveState();
    csv_import_.Clear();
    cards_.Clear();
    password_verified_ = false;
    reveal_password_ = false;
}

void DatabaseManagerWindow::clearBackupSensitiveState() {
    SecureMemory::Cleanse(backup_password_);
    SecureMemory::Cleanse(backup_confirm_password_);
    show_backup_password_ = false;
    confirm_restore_ = false;
}
