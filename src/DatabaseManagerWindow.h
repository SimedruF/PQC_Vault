#ifndef DATABASE_MANAGER_WINDOW_H
#define DATABASE_MANAGER_WINDOW_H

#include "EncryptedDatabase.h"
#include <imgui.h>
#include <map>
#include <string>
#include <vector>
#include <memory>

/**
 * @brief GUI Window for managing the encrypted database
 * 
 * This window provides a user-friendly interface for:
 * - Adding new users/credentials
 * - Viewing existing users
 * - Editing user information
 * - Deleting users
 * - Searching/filtering users
 * - Database statistics
 */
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
    
    /**
     * @brief Check if window is visible
     * @return true if window is visible
     */
    bool isVisible() const { return show_window_; }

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
    char new_website_[256];
    char new_password_[256];
    char confirm_password_[256];
    char verification_password_[256];
    char backup_path_[512];
    char backup_password_[256];
    char backup_confirm_password_[256];
    bool show_add_user_popup_;
    bool show_edit_user_popup_;
    bool show_delete_confirmation_;
    bool show_export_backup_popup_;
    bool show_import_backup_popup_;
    bool show_backup_password_;
    bool confirm_restore_;
    bool show_passwords_;
    
    // Current user data
    std::string selected_username_;
    Request request_ = Request::None;
    bool show_statistics_popup_ = false;
    std::map<std::string, std::string> statistics_;
    bool reveal_password_ = false;

    // Last password copied to the clipboard; removed from it after a delay.
    SecureMemory::SecureString copied_password_;
    double clipboard_clear_time_ = 0.0;
    bool password_verified_;
    std::vector<std::string> filtered_usernames_;
    
    // Error handling
    std::string error_message_;
    std::string success_message_;
    float message_timer_;
    
    /**
     * @brief Render the main user list
     */
    void renderUserList();
    
    /**
     * @brief Render the toolbar with buttons
     */
    void renderToolbar();
    
    /**
     * @brief Render the search bar
     */
    void renderSearchBar();
    
    /**
     * @brief Render the add user popup
     */
    void renderAddUserPopup();
    
    /**
     * @brief Render the edit user popup
     */
    void renderEditUserPopup();
    
    /**
     * @brief Render the delete confirmation popup
     */
    void renderDeleteConfirmation();
    void renderBackupPopups();
    
    /**
     * @brief Render database statistics
     */
    void renderStatistics();
    
    /**
     * @brief Render user details panel
     */
    void renderUserDetails();
    
    /**
     * @brief Update filtered usernames based on search
     */
    void updateFilteredUsernames();
    
    /**
     * @brief Add a new user
     */
    bool addNewUser();
    
    /**
     * @brief Load the selected user into the form and open the edit dialog
     */
    void beginEditUser();

    /**
     * @brief Save the edit dialog for the selected user
     * @return true if the changes were written to the database
     */
    bool editUser();
    
    /**
     * @brief Delete selected user
     */
    void deleteUser();
    
    /**
     * @brief Clear all input fields
     */
    void clearInputFields();
    void clearSensitiveUiState();
    void selectUser(const std::string& username);
    void renderStatisticsPopup();
    void copyPassword(const std::string& password);
    void clearCopiedPassword();
    void clearBackupSensitiveState();
    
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
    
    /**
     * @brief Validate user input
     * @param password_required false when an empty password keeps the current one
     * @return true if input is valid
     */
    bool validateInput(bool password_required);
    
    /**
     * @brief Generate random password
     * @param length Length of password to generate
     * @return Generated password
     */
    std::string generateRandomPassword(int length = 16);
};

#endif // DATABASE_MANAGER_WINDOW_H
