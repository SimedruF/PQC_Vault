#ifndef DATABASE_MANAGER_WINDOW_H
#define DATABASE_MANAGER_WINDOW_H

#include "CardsDialog.h"
#include "CsvImportDialog.h"
#include "EncryptedDatabase.h"
#include <imgui.h>
#include <chrono>
#include <map>
#include <string>
#include <vector>
#include <memory>

// Vault window: lists, searches and edits entries, and handles database backups.
class DatabaseManagerWindow {
public:
    /**
     * @brief Constructor
     * @param database Pointer to the encrypted database
     */
    DatabaseManagerWindow(std::shared_ptr<EncryptedDatabase> database);
    
    /**
     * @brief Destructor
     */
    ~DatabaseManagerWindow();
    
    /**
     * @brief Render the database manager window
     */
    void render();
    
    /**
     * @brief Show/hide the window
     * @param show Whether to show the window
     */
    void setVisible(bool show);
    
    // Opens the payment cards, also while this window is hidden.
    void openCards() { cards_.Open(); }

    /**
     * @brief Check if window is visible
     * @return true if window is visible
     */
    bool isVisible() const { return show_window_; }

    // Removes a copied password or card number from the clipboard once its delay has passed. Also
    // called while the application is minimized and nothing is rendered.
    void expireCopiedPassword();
    void refresh() { updateFilteredEntries(); }

    // Actions owned by the main window. Returns and clears the pending request.
    enum class Request { None, ChangeMasterPassword, About };
    Request takeRequest() {
        const Request pending = request_;
        request_ = Request::None;
        return pending;
    }

private:
    std::shared_ptr<EncryptedDatabase> database_;
    bool show_window_;
    
    // UI State
    char search_buffer_[256];
    char new_username_[256];
    char new_email_[256];
    char new_title_[256];
    char new_origins_[4096];   // One address per line
    char new_notes_[4096];
    char new_password_[256];
    char confirm_password_[256];
    char verification_password_[256];
    char backup_path_[512];
    char backup_password_[256];
    char backup_confirm_password_[256];
    bool show_add_entry_popup_;
    bool show_edit_entry_popup_;
    bool show_delete_confirmation_;
    bool show_export_backup_popup_;
    bool show_import_backup_popup_;
    bool show_backup_password_;
    bool confirm_restore_;
    bool show_passwords_;
    
    std::string selected_id_;
    std::string selected_title_;
    Request request_ = Request::None;
    bool show_statistics_popup_ = false;
    std::map<std::string, std::string> statistics_;
    bool reveal_password_ = false;
    CsvImportDialog csv_import_;
    CardsDialog cards_;
    int generated_length_ = 20;
    bool generated_symbols_ = true;

    // Last password or card number copied to the clipboard; removed from it after a delay.
    SecureMemory::SecureString copied_password_;
    std::chrono::steady_clock::time_point clipboard_clear_time_;
    bool password_verified_;
    std::vector<EncryptedDatabase::EntrySummary> filtered_entries_;
    
    // Error handling
    std::string error_message_;
    std::string success_message_;
    float message_timer_;
    
    void renderEntryList();
    void renderToolbar();
    void renderSearchBar();
    void renderAddEntryPopup();
    void renderEditEntryPopup();
    void renderEntryForm(bool editing);
    bool generatePassword();
    void renderDeleteConfirmation();
    void renderBackupPopups();
    void renderStatisticsPopup();
    void renderEntryDetails();

    void updateFilteredEntries();
    void selectEntry(const EncryptedDatabase::EntrySummary& entry);
    // Return false and show the reason if nothing was written.
    bool addNewEntry();
    bool editEntry();
    void beginEditEntry();
    void deleteEntry();
    // Copies the form into entry, keeping the fields that the form does not show.
    bool readForm(EncryptedDatabase::Entry& entry, bool password_required);

    void clearInputFields();
    void clearSensitiveUiState();
    void clearBackupSensitiveState();
    bool copySecret(const std::string& secret);
    void clearCopiedPassword();
    
    /**
     * @brief Show error message
     * @param message Error message to show
     */
    void showError(const std::string& message);
    
    /**
     * @brief Show success message
     * @param message Success message to show
     */
    void showSuccess(const std::string& message);
};

#endif // DATABASE_MANAGER_WINDOW_H
