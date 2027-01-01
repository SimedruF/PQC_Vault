#pragma once
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <cstdint>
#include "ArchiveContent.h"
#include "SecureMemory.h"

class CryptoArchive {
public:
    using Compression = ArchiveContent::Compression;

    CryptoArchive(const std::string& username, const std::string& archiveName = "img");
    ~CryptoArchive();
    
    // Static method to find all archives for a given user
    static std::vector<std::string> FindUserArchives(const std::string& username);
    
    // Static method to create a new archive with a given name
    static bool CreateNewArchive(const std::string& username, const std::string& password, const std::string& archiveName);

    // Rename the encrypted archive file without decrypting or replacing data.
    static bool RenameArchive(const std::string& username,
                              const std::string& currentName,
                              const std::string& newName,
                              std::string* error = nullptr);
    
    // Initialize archive for user
    bool InitializeArchive(const std::string& password);
    
    // Load existing archive. After successful authentication a PQCENC02 or
    // PQCENC03 file is compressed and rewritten as PQCENC04 unless migrate is false; a failed migration keeps the
    // old file and does not fail the load.
    bool LoadArchive(const std::string& password, bool migrate = true);

    // Reload using the credential already retained by this archive instance.
    bool ReloadArchive();
    
    // Save archive to encrypted file
    bool SaveArchive();
    
    // Set archive name (changes the target file)
    void SetArchiveName(const std::string& archiveName);
    
    // Get current archive name
    std::string GetArchiveName() const;
    
    // Add file to archive. Progress may be watched and cancelled from another thread.
    bool AddFile(const std::string& filePath, const std::string& name = "",
                 ArchiveContent::Progress* progress = nullptr);

    // How files added from now on are compressed; kept inside the encrypted archive.
    Compression GetCompression() const;

    // Saves the setting and, with repackFiles, applies it to the files already stored.
    // On failure or cancellation both the disk and memory keep the previous state.
    bool SetCompression(Compression compression, bool repackFiles,
                        ArchiveContent::Progress* progress = nullptr);
    
    // Extract file from archive. An existing destination is kept unless overwrite
    // is set; destinationExists reports that this was the reason for the failure.
    bool ExtractFile(const std::string& name, const std::string& outputPath,
                     bool overwrite = false, bool* destinationExists = nullptr);
    
    // Remove file from archive
    bool RemoveFile(const std::string& name);
    
    // List all files in archive
    std::vector<FileEntry> GetFileList() const;
    
    // Get file data
    std::vector<uint8_t> GetFileData(const std::string& name) const;
    
    // Check if archive exists
    bool ArchiveExists() const;
    
    // Get archive statistics
    struct ArchiveStats {
        size_t totalFiles;
        size_t totalSize;   // Original size of the files
        size_t storedSize;  // Size after compression
        std::string lastModified;
    };
    ArchiveStats GetStats() const;
    
    // Change the password/encryption key for the archive
    bool ChangePassword(const std::string& oldPassword, const std::string& newPassword);

    // Build and validate a re-encrypted archive without changing memory or disk.
    bool PreparePasswordChange(const std::string& oldPassword,
                               const std::string& newPassword,
                               std::vector<uint8_t>& replacement) const;
    
    // Verify archive integrity
    bool VerifyIntegrity() const;
        // Extract file to memory
    // This function is used internally to read file data into memory
    // It can also be used externally if needed
    bool ExtractFileToMemory(const std::string& name, std::vector<uint8_t>& outData);
    
    // Diagnostic function to check archive state
    void DiagnoseArchive();
    
    // Reset and recreate archive 
    // This function can be used when the archive is corrupted
    bool ResetArchive(const std::string& password);
    bool ResetArchive();
    
    // Attempt to repair archive issues
    // This will scan for issues and try to fix them
    bool RepairArchive();

    // Utility functions
    std::string GetArchiveFilePath() const;

private:
    // User and archive identity
    std::string m_username;
    std::string m_archiveName;
    std::string m_archivePath;
    bool m_identityValid;
    std::string m_diskRevision;
    bool m_hasDiskRevision;
    
    // Security and state
    SecureMemory::SecureString m_password;
    bool m_isLoaded;
    
    // Archive content
    ArchiveContent::Contents m_contents;

    enum class StoredFormat { Current, Authenticated, Unauthenticated };

    // Decrypt archive data
    std::vector<uint8_t> DecryptArchiveData(const std::string& password,
                                            StoredFormat* format = nullptr,
                                            std::string* diskRevision = nullptr) const;
    
    bool ReadArchive(const std::string& password, bool& needsMigration);

    // Encrypt and atomically write the archive, optionally decrypting and
    // comparing the new container before it replaces the current file.
    bool PersistArchive(bool verifyBeforeWrite);

    static bool ParseContents(const std::vector<uint8_t>& plaintext, StoredFormat format,
                              ArchiveContent::Contents& contents);

    bool RepackAndSave(Compression compression, ArchiveContent::Progress* progress);

    bool BuildEncryptedArchive(const std::string& password,
                               std::vector<uint8_t>& output) const;
    
    // Calculate file hash
    std::string CalculateFileHash(const std::vector<uint8_t>& data) const;
    
    // Get timestamp
    std::string GetCurrentTimestamp() const;

    void ClearDecryptedData() noexcept;

};
