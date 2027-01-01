#ifndef ENCRYPTED_DATABASE_H
#define ENCRYPTED_DATABASE_H

#include <string>
#include <vector>
#include "SecureMemory.h"
#include "SimpleJson.h"
#include <map>
#include <sstream>

/**
 * @brief Encrypted Database for storing user credentials using Post-Quantum Cryptography
 * 
 * This class provides a secure encrypted database for storing user information including:
 * - Usernames
 * - Email addresses  
 * - Encrypted passwords
 * - User metadata
 * 
 * Uses scrypt for key derivation and AES-256-GCM for authenticated encryption.
 */
class EncryptedDatabase {
public:
    /**
     * @brief Structure representing a user record
     */
    struct UserRecord {
        std::string username;
        std::string email;
        std::string website;
        std::string password;            // Recoverable password, protected by the container
        std::string encrypted_password;  // SHA-256 verifier; older records only
        std::string salt;
        std::string created_at;
        std::string last_login;
        std::map<std::string, std::string> metadata;

        UserRecord() = default;
        UserRecord(const UserRecord&) = default;
        UserRecord& operator=(const UserRecord&) = default;
        ~UserRecord() { SecureMemory::Cleanse(password); }

        // Older records keep only a verifier, so their password cannot be shown.
        bool hasRecoverablePassword() const { return !password.empty(); }
        
        // Convert to/from JSON
        SimpleJSON toJson() const;
        static UserRecord fromJson(const SimpleJSON& json);
    };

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

    /**
     * @brief Add a new user record
     * @param record User record to add
     * @return true if successful, false otherwise
     */
    bool addUser(const UserRecord& record);

    /**
     * @brief Check whether a single-line text field can be stored
     *
     * Values are escaped, so any printable text is accepted. Control characters
     * are refused because they are never valid in these fields.
     */
    static bool isStorableField(const std::string& value);

    /**
     * @brief Get a user record by username
     * @param username Username to search for
     * @param record Output parameter for the found record
     * @return true if found, false otherwise
     */
    bool getUser(const std::string& username, UserRecord& record);

    /**
     * @brief Update an existing user record
     *
     * A different record.username renames the record. The rename is refused if
     * the new name is already used, so another record is never overwritten.
     * @param username Current username of the record
     * @param record New record data
     * @return true if successful, false otherwise
     */
    bool updateUser(const std::string& username, const UserRecord& record);

    /**
     * @brief Delete a user record
     * @param username Username to delete
     * @return true if successful, false otherwise
     */
    bool deleteUser(const std::string& username);

    /**
     * @brief Get all usernames
     * @return Vector of all usernames
     */
    std::vector<std::string> getAllUsernames();

    /**
     * @brief Verify user credentials
     * @param username Username to verify
     * @param password Password to verify
     * @return true if credentials are valid, false otherwise
     */
    bool verifyCredentials(const std::string& username, const std::string& password);

    /**
     * @brief Change user password
     * @param username Username
     * @param old_password Current password
     * @param new_password New password
     * @return true if successful, false otherwise
     */
    bool changePassword(const std::string& username, const std::string& old_password, const std::string& new_password);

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
    std::map<std::string, std::string> getStatistics();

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

    /**
     * @brief Hash password using SHA-256 (public for UI usage)
     * @param password Password to hash
     * @param salt Salt for hashing
     * @param hash Output hash
     * @return true if successful, false otherwise
     */
    bool hashPassword(const std::string& password, const std::string& salt, std::string& hash);

    /**
     * @brief Generate random salt (public for UI usage)
     * @param salt Output salt
     * @return true if successful, false otherwise
     */
    bool generateSalt(std::string& salt);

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

    // Re-encrypt an authenticated older file as PQCDB003 with escaped records. The
    // replacement is decrypted and compared before it atomically replaces the file.
    bool migrateDatabase();

};

#endif // ENCRYPTED_DATABASE_H
