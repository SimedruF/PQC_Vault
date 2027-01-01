#ifndef ENCRYPTED_DATABASE_H
#define ENCRYPTED_DATABASE_H

#include <string>
#include <vector>
#include "SecureMemory.h"
#include "SimpleJson.h"
#include <map>
#include <optional>
#include <sstream>

/**
 * @brief Credential vault stored in one authenticated, encrypted file
 *
 * Uses scrypt for key derivation and AES-256-GCM for authenticated encryption.
 * Entries are identified by a random id, so the same username can be used on any
 * number of websites. The content is described in documentation/DATABASE_CONTENT_V5.md.
 */
class EncryptedDatabase {
public:
    // One login. All fields are encrypted with the rest of the database.
    struct Entry {
        std::string id;                         // 128 random bits as hex, set by addEntry()
        std::string title;
        std::string username;
        std::string email;
        std::vector<std::string> origins;       // Canonical https origins (see WebOrigin)
        std::string unconfirmed_address;        // Older free text that is not an exact address
        std::string notes;
        std::string password;
        std::string encrypted_password;         // SHA-256 verifier; older entries only
        std::string salt;
        std::string created_at;
        std::string last_used;

        Entry() = default;
        Entry(const Entry&) = default;
        Entry& operator=(const Entry&) = default;
        ~Entry() { SecureMemory::Cleanse(password); }

        // Older entries keep only a verifier, so their password cannot be shown.
        bool hasRecoverablePassword() const { return !password.empty(); }
    };

    // Everything needed for lists and searches, without passwords or notes.
    struct EntrySummary {
        std::string id;
        std::string title;
        std::string username;
        std::string email;
        std::vector<std::string> origins;
        std::string unconfirmed_address;
    };

    // A browser that may ask for logins. Only the hash of its token is known.
    struct Browser {
        std::string id;         // 128 random bits as hex, set by addBrowser()
        std::string name;       // Chosen by the browser; informative only
        std::string token_hash; // SHA-256 as 64 lowercase hex characters
        std::string created_at; // Unix seconds
    };
    static constexpr std::size_t MAX_BROWSERS = 16;

    /**
     * @brief Constructor
     * @param database_path Path to the encrypted database file
     * @param master_password Master password for database encryption
     */
    EncryptedDatabase(const std::string& database_path, const std::string& master_password);
    
    /**
     * @brief Destructor - ensures secure cleanup
     */
    ~EncryptedDatabase();

    /**
     * @brief Initialize the database (create if doesn't exist)
     * @return true if successful, false otherwise
     */
    bool initialize();

    // Erases the master password and the decrypted content. Every later request
    // fails, also through other owners of this object; unlocking needs a new one.
    void lock() noexcept;
    bool isUnlocked() const noexcept { return is_loaded_; }

    // Stores a new entry and returns its generated id in entry.id. Addresses are
    // normalized. On failure neither the file nor the memory changes.
    bool addEntry(Entry& entry);
    bool getEntry(const std::string& id, Entry& entry) const;
    // Replaces the entry with the same id.
    bool updateEntry(const Entry& entry);
    bool deleteEntry(const std::string& id);
    // Adds the entries without an id and replaces the others, in one write: either all
    // of them are saved or nothing changes.
    bool saveEntries(std::vector<Entry>& entries);

    // Sorted by title, then by username.
    std::vector<EntrySummary> listEntries() const;
    // Entries that hold exactly this origin. Never matches part of an address.
    std::vector<EntrySummary> findByOrigin(const std::string& address) const;

    // Approved browsers, oldest first. They are part of the vault, but not of its
    // backups: a restored backup must not bring back a revoked browser.
    std::vector<Browser> listBrowsers() const;
    bool addBrowser(Browser& browser);
    bool removeBrowser(const std::string& id);

    // Single-line text without control characters. Notes may also hold tabs and lines.
    static bool isStorableField(const std::string& value);
    static bool isStorableText(const std::string& value);

    // Compares with the stored password, or with the verifier of an older entry.
    bool verifyPassword(const std::string& id, const std::string& password) const;

    // Re-encrypt the complete database container under a new master password.
    bool changeMasterPassword(const std::string& old_password, const std::string& new_password);

    // Transaction support: prepare and authenticate the replacement without
    // changing either the current file or the retained in-memory password.
    bool prepareMasterPasswordChange(const std::string& old_password,
                                     const std::string& new_password,
                                     std::vector<uint8_t>& replacement) const;
    bool completeMasterPasswordChange(const std::string& new_password);
    const std::string& getDatabasePath() const noexcept { return database_path_; }

    /**
     * @brief Get database statistics
     * @return Map with database statistics
     */
    std::map<std::string, std::string> getStatistics() const;

    /**
     * @brief Export database to encrypted backup
     * @param backup_path Path for backup file
     * @param backup_password Password for backup encryption
     * @return true if successful, false otherwise
     */
    bool exportBackup(const std::string& backup_path, const std::string& backup_password);

    /**
     * @brief Import database from encrypted backup
     * @param backup_path Path to backup file
     * @param backup_password Password for backup decryption
     * @return true if successful, false otherwise
     */
    bool importBackup(const std::string& backup_path, const std::string& backup_password);

    // Generate a high-entropy printable key suitable as an offline backup key.
    bool generateRecoveryKey(std::string& recovery_key);

private:
    std::string database_path_;
    SecureMemory::SecureString master_password_;

    // In-memory database
    SimpleJSON database_json_;
    bool is_loaded_;
    bool is_modified_;
    bool needs_migration_ = false;

    /**
     * @brief Load database from encrypted file
     * @return true if successful, false otherwise
     */
    bool loadDatabase();

    /**
     * @brief Save database to encrypted file
     * @return true if successful, false otherwise
     */
    bool saveDatabase();

    // New values of records; a record without a value is deleted.
    using Changes = std::map<std::string, std::optional<std::string>>;
    // Applies the changes and saves the database. On failure the memory is restored.
    bool saveRecords(Changes changes);

    // Re-encrypt an authenticated older file as PQCDB005 with converted content. The
    // replacement is decrypted and compared before it atomically replaces the file.
    bool migrateDatabase();

};

#endif // ENCRYPTED_DATABASE_H
