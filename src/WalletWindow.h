#pragma once
#include <string>
#include <memory>
#include <unordered_map>
#include "ArchiveWindow.h"
#include "AutoLock.h"
#include "FontManager.h"
#include "Settings.h"
#include "EncryptedDatabase.h"
#include "DatabaseManagerWindow.h"
#include "SecureMemory.h"

class WalletWindow {
public:
    WalletWindow();
    ~WalletWindow();
    
    void Draw(unsigned int dockspaceId);
    void SetUserInfo(const std::string& username, const std::string& password);
    void SetFontManager(FontManager* fontManager);
    bool ShouldClose() const { return shouldClose; }
    // True if the session ended through RequestLock() rather than a logout.
    bool IsLocked() const { return locked; }
    // Erases every secret of the session and returns to the login screen.
    void RequestLock();
    void SetSecondsUntilLock(double seconds) { secondsUntilLock = seconds; }
    // Work that must continue while the application is minimized.
    void UpdateInBackground();

    // The open vault, or null while it is locked.
    EncryptedDatabase* GetDatabase() const { return encryptedDatabase.get(); }
    // Show changes that were made outside the vault window.
    void RefreshVault();
    void SetBrowserStatus(const std::string& status) { browserStatus = status; }
    
private:
    std::string currentUser;
    SecureMemory::SecureString userPassword;
    bool shouldClose;
    bool locked = false;
    double secondsUntilLock = 0.0;
    std::string browserStatus;
    bool showSettings;
    bool showArchive;
    bool showCreateArchiveDialog;
    bool showRenameArchiveDialog;
    bool showFontSettings;
    bool showChangePasswordDialog;
    bool showDatabaseManager;
    bool showAbout = false;
    bool focusChangePassword = false;
    bool showPasswordChanged = false;
    
    // Change password dialog state
    char oldPasswordBuffer[256];
    char newPasswordBuffer[256];
    char confirmPasswordBuffer[256];
    bool showOldPassword;
    bool showNewPassword;
    std::string changePasswordError;
    
    // Font management
    FontManager* m_fontManager;
    int selectedFontIndex;
    float fontSizeSlider;
    
    // Settings UI state
    bool tempEnableNotifications;
    bool tempEnableAutoBackup;
    int tempBackupRetentionDays;
    bool tempEnableLogging;
    bool tempEnableBrowser = false;
    bool tempConfirmBrowserPasswords = false;
    std::string browserRevokeError;
    int tempAutoLockMinutes = AutoLock::DEFAULT_MINUTES;
    int tempThemeIndex;
    
    // User's archives list
    std::vector<std::string> userArchives;
    int selectedArchiveIndex;
    std::unordered_map<std::string, float> archiveCardHoverAnimation;
    
    // New archive creation
    char newArchiveNameBuffer[256];

    // Archive rename dialog
    char renameArchiveNameBuffer[256];
    std::string archiveBeingRenamed;
    std::string renameArchiveError;
    
    // Archive management
    std::unique_ptr<ArchiveWindow> archiveWindow;
    
    // Database management
    std::shared_ptr<EncryptedDatabase> encryptedDatabase;
    std::unique_ptr<DatabaseManagerWindow> databaseManagerWindow;
    
    // Load the list of user archives
    void LoadUserArchives();
    void OpenSelectedArchive();
    void CreateNewArchive();
    void ShowCreateArchiveDialog();
    void BeginRenameArchive(const std::string& archiveName);
    void ShowRenameArchiveDialog();
    
    void HandleShortcuts();
    void OpenArchiveWindow();
    void OpenSettings();
    void OpenChangePassword();
    void DrawAbout();
    void DrawSidebar();
    void DrawMainContent();
    void DrawSettings();
    void DrawApprovedBrowsers();
    void DrawFontSettings();
    void ShowChangePasswordDialog();
    void LoadSettingsToUI();
    void ClearSensitiveSession();
    void RequestLogout();
};
