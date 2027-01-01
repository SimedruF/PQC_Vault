#include "CryptoArchive.h"
#include "AtomicFile.h"
#include "FormatValidation.h"
#include "KdfParams.h"
#include "PathSecurity.h"
#include "ScryptKdf.h"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <cstring>
#include <cerrno>
#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <thread>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Identity of an authenticated archive: the magic, version and KDF parameters
// always change together.
struct ArchiveFormat {
    std::array<uint8_t, 8> magic;
    uint32_t version;
    KdfParams::Scrypt scrypt;
};

constexpr ArchiveFormat ARCHIVE_V2 = {
    {'P', 'Q', 'C', 'E', 'N', 'C', '0', '2'}, 2, KdfParams::SCRYPT_LEGACY};
constexpr ArchiveFormat ARCHIVE_V3 = {
    {'P', 'Q', 'C', 'E', 'N', 'C', '0', '3'}, 3, KdfParams::SCRYPT_CURRENT};
constexpr ArchiveFormat ARCHIVE_V4 = {
    {'P', 'Q', 'C', 'E', 'N', 'C', '0', '4'}, 4, KdfParams::SCRYPT_CURRENT};
constexpr std::array<uint8_t, 8> LEGACY_ARCHIVE_MAGIC = {'P', 'Q', 'C', 'E', 'N', 'C', '0', '1'};
constexpr size_t KEY_SIZE = KdfParams::KEY_SIZE;
constexpr size_t SALT_SIZE = KdfParams::SALT_SIZE;
constexpr size_t NONCE_SIZE = 12;
constexpr size_t TAG_SIZE = 16;
constexpr size_t SECURE_FIXED_HEADER_SIZE = 52;
constexpr uint64_t MAX_ARCHIVE_CONTAINER_SIZE = 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t MAX_ARCHIVE_ENTRY_SIZE = ArchiveContent::MAX_FILE_SIZE;
constexpr auto ARCHIVE_LOCK_TIMEOUT = std::chrono::seconds(5);

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

class ScopedArchiveLock {
public:
    explicit ScopedArchiveLock(const std::filesystem::path& archivePath) {
        if (archivePath.empty()) {
            return;
        }
        lockPath_ = archivePath;
        lockPath_ += ".lock";
        const auto deadline = std::chrono::steady_clock::now() + ARCHIVE_LOCK_TIMEOUT;
#ifdef _WIN32
        do {
            handle_ = CreateFileW(lockPath_.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                  nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED,
                                  nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) {
                acquired_ = true;
                LARGE_INTEGER size{};
                if (!GetFileSizeEx(handle_, &size) ||
                    (size.QuadPart == 0 && !WriteMarkerWindows())) {
                    acquired_ = false;
                }
                break;
            }
            if (GetLastError() != ERROR_SHARING_VIOLATION &&
                GetLastError() != ERROR_LOCK_VIOLATION) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
#else
        descriptor_ = open(lockPath_.c_str(), O_RDWR | O_CREAT
#ifdef O_CLOEXEC
                           | O_CLOEXEC
#endif
#ifdef O_NOFOLLOW
                           | O_NOFOLLOW
#endif
                           , S_IRUSR | S_IWUSR);
        if (descriptor_ < 0) {
            return;
        }
        (void)fchmod(descriptor_, S_IRUSR | S_IWUSR);
        do {
            if (flock(descriptor_, LOCK_EX | LOCK_NB) == 0) {
                acquired_ = true;
                struct stat status{};
                if (fstat(descriptor_, &status) != 0 ||
                    (status.st_size == 0 && !WriteMarkerPosix())) {
                    acquired_ = false;
                }
                break;
            }
            if (errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
#endif
    }

    ScopedArchiveLock(const ScopedArchiveLock&) = delete;
    ScopedArchiveLock& operator=(const ScopedArchiveLock&) = delete;

    ~ScopedArchiveLock() {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
#else
        if (descriptor_ >= 0) {
            if (acquired_) {
                (void)flock(descriptor_, LOCK_UN);
            }
            close(descriptor_);
        }
#endif
    }

    bool acquired() const noexcept { return acquired_; }

private:
    static constexpr const char* LOCK_MARKER = "PQCLOCK1";
#ifdef _WIN32
    bool WriteMarkerWindows() {
        DWORD written = 0;
        LARGE_INTEGER start{};
        return SetFilePointerEx(handle_, start, nullptr, FILE_BEGIN) &&
               WriteFile(handle_, LOCK_MARKER, 8, &written, nullptr) && written == 8 &&
               FlushFileBuffers(handle_);
    }
#else
    bool WriteMarkerPosix() {
        size_t offset = 0;
        while (offset < 8) {
            const ssize_t written = pwrite(descriptor_, LOCK_MARKER + offset,
                                           8 - offset,
                                           static_cast<off_t>(offset));
            if (written > 0) {
                offset += static_cast<size_t>(written);
            } else if (written < 0 && errno == EINTR) {
                continue;
            } else {
                return false;
            }
        }
        return fsync(descriptor_) == 0;
    }
#endif

    std::filesystem::path lockPath_;
    bool acquired_ = false;
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int descriptor_ = -1;
#endif
};

bool FileRevision(const std::filesystem::path& path, bool& exists,
                  std::string& revision) {
    exists = false;
    revision.clear();
    std::error_code fileError;
    if (!std::filesystem::exists(path, fileError)) {
        return !fileError;
    }
    if (fileError || !std::filesystem::is_regular_file(path, fileError) || fileError) {
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> digest(
        EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!digest || EVP_DigestInit_ex(digest.get(), EVP_sha256(), nullptr) != 1) {
        return false;
    }

    std::array<char, 64 * 1024> buffer{};
    while (file) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = file.gcount();
        if (count > 0 &&
            EVP_DigestUpdate(digest.get(), buffer.data(), static_cast<size_t>(count)) != 1) {
            return false;
        }
    }
    if (!file.eof()) {
        return false;
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> hash{};
    unsigned int hashSize = 0;
    if (EVP_DigestFinal_ex(digest.get(), hash.data(), &hashSize) != 1) {
        return false;
    }
    std::ostringstream encoded;
    for (unsigned int i = 0; i < hashSize; ++i) {
        encoded << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<unsigned int>(hash[i]);
    }
    revision = encoded.str();
    exists = true;
    return true;
}

void AppendUint32(std::vector<uint8_t>& output, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        output.push_back(static_cast<uint8_t>((value >> shift) & 0xffU));
    }
}

void AppendUint64(std::vector<uint8_t>& output, uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        output.push_back(static_cast<uint8_t>((value >> shift) & 0xffU));
    }
}

bool ReadUint32(const std::vector<uint8_t>& input, size_t& offset, uint32_t& value) {
    if (offset > input.size() || input.size() - offset < sizeof(uint32_t)) {
        return false;
    }

    value = 0;
    for (size_t i = 0; i < sizeof(uint32_t); ++i) {
        value = (value << 8U) | input[offset++];
    }
    return true;
}

bool ReadUint64(const std::vector<uint8_t>& input, size_t& offset, uint64_t& value) {
    if (offset > input.size() || input.size() - offset < sizeof(uint64_t)) {
        return false;
    }

    value = 0;
    for (size_t i = 0; i < sizeof(uint64_t); ++i) {
        value = (value << 8U) | input[offset++];
    }
    return true;
}

void Cleanse(std::vector<uint8_t>& data) {
    if (!data.empty()) {
        OPENSSL_cleanse(data.data(), data.size());
    }
}

std::string FormatFileModificationTime(const std::filesystem::path& path) {
    std::error_code error;
    const auto fileTime = std::filesystem::last_write_time(path, error);
    if (error) {
        return "Unavailable";
    }

    const auto systemTime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        fileTime - std::filesystem::file_time_type::clock::now() +
        std::chrono::system_clock::now());
    const std::time_t value = std::chrono::system_clock::to_time_t(systemTime);
    std::tm localTime{};
#ifdef _WIN32
    if (localtime_s(&localTime, &value) != 0) {
        return "Unavailable";
    }
#else
    if (localtime_r(&value, &localTime) == nullptr) {
        return "Unavailable";
    }
#endif

    std::ostringstream formatted;
    formatted << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S");
    return formatted.str();
}

bool HasMagic(const std::vector<uint8_t>& input, const ArchiveFormat& format) {
    return input.size() >= format.magic.size() &&
           std::equal(format.magic.begin(), format.magic.end(), input.begin());
}

std::vector<uint8_t> DeriveLegacyKey(const std::string& password) {
    std::vector<uint8_t> key(KEY_SIZE);
    unsigned int digestLength = 0;
    if (EVP_Digest(password.data(), password.size(), key.data(), &digestLength,
                   EVP_sha256(), nullptr) != 1 || digestLength != KEY_SIZE) {
        Cleanse(key);
        return {};
    }
    return key;
}

bool EncryptAesGcm(const std::vector<uint8_t>& plaintext,
                   const std::vector<uint8_t>& key,
                   const std::vector<uint8_t>& nonce,
                   const std::vector<uint8_t>& aad,
                   std::vector<uint8_t>& ciphertext,
                   std::vector<uint8_t>& tag) {
    if (key.size() != KEY_SIZE || nonce.size() != NONCE_SIZE ||
        plaintext.size() > static_cast<size_t>(std::numeric_limits<int>::max()) ||
        aad.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(nonce.size()), nullptr) != 1 ||
        EVP_EncryptInit_ex(context.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        return false;
    }

    int outputLength = 0;
    if (!aad.empty() &&
        EVP_EncryptUpdate(context.get(), nullptr, &outputLength, aad.data(),
                          static_cast<int>(aad.size())) != 1) {
        return false;
    }

    ciphertext.assign(plaintext.size() + TAG_SIZE, 0);
    int ciphertextLength = 0;
    if (EVP_EncryptUpdate(context.get(), ciphertext.data(), &outputLength,
                          plaintext.data(), static_cast<int>(plaintext.size())) != 1) {
        return false;
    }
    ciphertextLength = outputLength;

    if (EVP_EncryptFinal_ex(context.get(), ciphertext.data() + ciphertextLength,
                            &outputLength) != 1) {
        return false;
    }
    ciphertextLength += outputLength;
    ciphertext.resize(static_cast<size_t>(ciphertextLength));

    tag.assign(TAG_SIZE, 0);
    return EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG,
                               static_cast<int>(tag.size()), tag.data()) == 1;
}

bool DecryptAesGcm(const std::vector<uint8_t>& ciphertext,
                   const std::vector<uint8_t>& key,
                   const std::vector<uint8_t>& nonce,
                   const std::vector<uint8_t>& aad,
                   const std::vector<uint8_t>& tag,
                   std::vector<uint8_t>& plaintext) {
    if (key.size() != KEY_SIZE || nonce.size() != NONCE_SIZE || tag.size() != TAG_SIZE ||
        ciphertext.size() > static_cast<size_t>(std::numeric_limits<int>::max()) ||
        aad.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context ||
        EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(nonce.size()), nullptr) != 1 ||
        EVP_DecryptInit_ex(context.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        return false;
    }

    int outputLength = 0;
    if (!aad.empty() &&
        EVP_DecryptUpdate(context.get(), nullptr, &outputLength, aad.data(),
                          static_cast<int>(aad.size())) != 1) {
        return false;
    }

    plaintext.assign(ciphertext.size() + TAG_SIZE, 0);
    int plaintextLength = 0;
    if (EVP_DecryptUpdate(context.get(), plaintext.data(), &outputLength,
                          ciphertext.data(), static_cast<int>(ciphertext.size())) != 1) {
        Cleanse(plaintext);
        plaintext.clear();
        return false;
    }
    plaintextLength = outputLength;

    std::vector<uint8_t> mutableTag = tag;
    if (EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG,
                            static_cast<int>(mutableTag.size()), mutableTag.data()) != 1 ||
        EVP_DecryptFinal_ex(context.get(), plaintext.data() + plaintextLength,
                            &outputLength) != 1) {
        Cleanse(mutableTag);
        Cleanse(plaintext);
        plaintext.clear();
        return false;
    }

    Cleanse(mutableTag);
    plaintextLength += outputLength;
    plaintext.resize(static_cast<size_t>(plaintextLength));
    return true;
}

std::vector<uint8_t> BuildSecureHeader(uint64_t ciphertextSize,
                                       const std::vector<uint8_t>& salt,
                                       const std::vector<uint8_t>& nonce) {
    std::vector<uint8_t> header;
    header.reserve(SECURE_FIXED_HEADER_SIZE + salt.size() + nonce.size());
    header.insert(header.end(), ARCHIVE_V4.magic.begin(), ARCHIVE_V4.magic.end());
    AppendUint32(header, ARCHIVE_V4.version);
    AppendUint32(header, KdfParams::SCRYPT_ID);
    AppendUint64(header, ARCHIVE_V4.scrypt.n);
    AppendUint32(header, ARCHIVE_V4.scrypt.r);
    AppendUint32(header, ARCHIVE_V4.scrypt.p);
    AppendUint32(header, static_cast<uint32_t>(salt.size()));
    AppendUint32(header, static_cast<uint32_t>(nonce.size()));
    AppendUint32(header, static_cast<uint32_t>(TAG_SIZE));
    AppendUint64(header, ciphertextSize);
    header.insert(header.end(), salt.begin(), salt.end());
    header.insert(header.end(), nonce.begin(), nonce.end());
    return header;
}

bool DecryptSecureArchiveBytes(const std::vector<uint8_t>& archiveData,
                               const std::string& password,
                               std::vector<uint8_t>& plaintext) {
    const ArchiveFormat& format = HasMagic(archiveData, ARCHIVE_V2) ? ARCHIVE_V2
        : HasMagic(archiveData, ARCHIVE_V3) ? ARCHIVE_V3 : ARCHIVE_V4;
    if (password.empty() ||
        archiveData.size() < SECURE_FIXED_HEADER_SIZE + SALT_SIZE + NONCE_SIZE + TAG_SIZE ||
        !HasMagic(archiveData, format)) {
        return false;
    }

    size_t offset = format.magic.size();
    uint32_t version = 0;
    uint32_t kdf = 0;
    KdfParams::Scrypt scrypt{};
    uint32_t saltSize = 0;
    uint32_t nonceSize = 0;
    uint32_t tagSize = 0;
    uint64_t ciphertextSize = 0;
    if (!ReadUint32(archiveData, offset, version) ||
        !ReadUint32(archiveData, offset, kdf) ||
        !ReadUint64(archiveData, offset, scrypt.n) ||
        !ReadUint32(archiveData, offset, scrypt.r) ||
        !ReadUint32(archiveData, offset, scrypt.p) ||
        !ReadUint32(archiveData, offset, saltSize) ||
        !ReadUint32(archiveData, offset, nonceSize) ||
        !ReadUint32(archiveData, offset, tagSize) ||
        !ReadUint64(archiveData, offset, ciphertextSize)) {
        return false;
    }

    if (version != format.version || kdf != KdfParams::SCRYPT_ID ||
        scrypt != format.scrypt ||
        saltSize != SALT_SIZE || nonceSize != NONCE_SIZE || tagSize != TAG_SIZE ||
        ciphertextSize == 0 ||
        ciphertextSize > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    const uint64_t variableSize = static_cast<uint64_t>(saltSize) + nonceSize +
                                  ciphertextSize + tagSize;
    if (variableSize > archiveData.size() - offset ||
        offset + static_cast<size_t>(variableSize) != archiveData.size()) {
        return false;
    }

    std::vector<uint8_t> salt(archiveData.begin() + static_cast<std::ptrdiff_t>(offset),
                              archiveData.begin() + static_cast<std::ptrdiff_t>(offset + saltSize));
    offset += saltSize;
    std::vector<uint8_t> nonce(archiveData.begin() + static_cast<std::ptrdiff_t>(offset),
                               archiveData.begin() + static_cast<std::ptrdiff_t>(offset + nonceSize));
    offset += nonceSize;
    const size_t headerSize = offset;
    std::vector<uint8_t> ciphertext(
        archiveData.begin() + static_cast<std::ptrdiff_t>(offset),
        archiveData.begin() + static_cast<std::ptrdiff_t>(offset + ciphertextSize));
    offset += static_cast<size_t>(ciphertextSize);
    std::vector<uint8_t> tag(archiveData.begin() + static_cast<std::ptrdiff_t>(offset),
                             archiveData.end());
    std::vector<uint8_t> header(archiveData.begin(),
                                archiveData.begin() + static_cast<std::ptrdiff_t>(headerSize));

    std::vector<uint8_t> key;
    SecureMemory::ScopedCleanse keyGuard(key);
    if (!ScryptKdf::DeriveKey(password, salt, format.scrypt, key)) {
        return false;
    }
    const bool authenticated =
        DecryptAesGcm(ciphertext, key, nonce, header, tag, plaintext);
    Cleanse(key);
    return authenticated;
}

} // namespace

CryptoArchive::CryptoArchive(const std::string& username, const std::string& archiveName) 
    : m_username(username), m_archiveName(archiveName), m_identityValid(false),
      m_hasDiskRevision(false), m_isLoaded(false) {
    m_archivePath = GetArchiveFilePath();
    m_identityValid = !m_archivePath.empty();
    // Ensure the archives directory exists
    if (m_identityValid) {
        std::filesystem::create_directories("archives");
    }
}

CryptoArchive::~CryptoArchive() {
    ClearDecryptedData();
    m_password.clear();
}

bool CryptoArchive::InitializeArchive(const std::string& password) {
    if (!m_identityValid || password.empty()) {
        std::cerr << "Cannot initialize an archive with an empty password" << std::endl;
        return false;
    }

    if (ArchiveExists()) {
        std::cout << "Archive already exists for user: " << m_username << std::endl;
        return LoadArchive(password);
    }
    
    // Initialize empty archive
    ClearDecryptedData();
    m_contents.compression = Compression::Fast;
    m_isLoaded = true;
    if (!m_password.assign(password)) {
        m_isLoaded = false;
        return false;
    }
    
    std::cout << "Initialized new archive for user: " << m_username << std::endl;
    const bool saved = SaveArchive();
    if (!saved) {
        ClearDecryptedData();
        m_password.clear();
        m_isLoaded = false;
    }
    return saved;
}

bool CryptoArchive::LoadArchive(const std::string& password, bool migrate) {
    bool needsMigration = false;
    if (!ReadArchive(password, needsMigration)) {
        return false;
    }
    // ReadArchive has released the archive lock, which PersistArchive takes again.
    if (migrate && needsMigration) {
        if (RepackAndSave(m_contents.compression, nullptr)) {
            std::cout << "Migrated archive to PQCENC04" << std::endl;
        } else {
            // The authenticated old file is intact and the next load retries.
            std::cerr << "Warning: archive loaded, but its migration to PQCENC04 failed"
                      << std::endl;
        }
    }
    return true;
}

bool CryptoArchive::ReadArchive(const std::string& password, bool& needsMigration) {
    std::cout << "\n---------- LOAD ARCHIVE ----------" << std::endl;
    std::cout << "Loading archive for user: " << m_username << std::endl;
    std::cout << "Archive path: " << m_archivePath << std::endl;
    
    if (!m_identityValid) {
        return false;
    }
    ScopedArchiveLock archiveLock(m_archivePath);
    if (!archiveLock.acquired()) {
        std::cerr << "Could not acquire archive lock" << std::endl;
        return false;
    }
    if (!ArchiveExists()) {
        std::cout << "Archive does not exist for user: " << m_username << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }
    
    // Verifică dimensiunea fișierului arhivei
    auto fileSize = std::filesystem::file_size(m_archivePath);
    std::cout << "Archive file size: " << fileSize << " bytes" << std::endl;
    
    if (fileSize < 16) { // Minimum size for header + data size
        std::cout << "Archive file is too small to be valid (" << fileSize << " bytes)" << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }
    
    try {
        std::cout << "Decrypting archive data..." << std::endl;
        std::string loadedRevision;
        StoredFormat format = StoredFormat::Current;
        std::vector<uint8_t> decryptedData =
            DecryptArchiveData(password, &format, &loadedRevision);
        SecureMemory::ScopedCleanse decryptedDataGuard(decryptedData);
        if (decryptedData.empty()) {
            std::cout << "Failed to decrypt archive for user: " << m_username << std::endl;
            std::cout << "---------------------------------\n" << std::endl;
            return false;
        }
        
        std::cout << "Decrypted data size: " << decryptedData.size() << " bytes" << std::endl;
        
        // Resetează starea arhivei înainte de a încerca deserializarea
        ClearDecryptedData();
        m_isLoaded = false;
        
        std::cout << "Deserializing archive data..." << std::endl;
        if (!ParseContents(decryptedData, format, m_contents)) {
            std::cout << "Failed to deserialize archive for user: " << m_username << std::endl;
            std::cout << "---------------------------------\n" << std::endl;
            return false;
        }

        if (!m_password.assign(password)) {
            ClearDecryptedData();
            return false;
        }
        
        // PQCENC01 has no authentication, so it is rewritten only by an explicit save.
        needsMigration = format == StoredFormat::Authenticated;

        // Setăm arhiva ca încărcată
        m_diskRevision = std::move(loadedRevision);
        m_hasDiskRevision = true;
        m_isLoaded = true;
        std::cout << "Successfully loaded archive for user: " << m_username << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return true;
    } catch (const std::exception& e) {
        std::cout << "Error loading archive: " << e.what() << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }
}

bool CryptoArchive::SaveArchive() {
    return PersistArchive(false);
}

bool CryptoArchive::PersistArchive(bool verifyBeforeWrite) {
    if (!m_identityValid || !m_isLoaded) {
        std::cerr << "Cannot save an archive that is not loaded" << std::endl;
        return false;
    }

    try {
        ScopedArchiveLock archiveLock(m_archivePath);
        if (!archiveLock.acquired()) {
            std::cerr << "Could not acquire archive lock" << std::endl;
            return false;
        }

        bool diskExists = false;
        std::string currentRevision;
        if (!FileRevision(m_archivePath, diskExists, currentRevision) ||
            (m_hasDiskRevision && (!diskExists || currentRevision != m_diskRevision)) ||
            (!m_hasDiskRevision && diskExists)) {
            std::cerr << "Archive changed on disk; reload before saving" << std::endl;
            return false;
        }

        std::vector<uint8_t> encryptedArchive;
        if (!BuildEncryptedArchive(m_password.get(), encryptedArchive)) {
            return false;
        }
        if (verifyBeforeWrite) {
            std::vector<uint8_t> expected;
            SecureMemory::ScopedCleanse expectedGuard(expected);
            if (!ArchiveContent::Encode(m_contents, expected)) {
                return false;
            }
            std::vector<uint8_t> verified;
            SecureMemory::ScopedCleanse verifiedGuard(verified);
            if (!DecryptSecureArchiveBytes(encryptedArchive, m_password.get(), verified) ||
                verified != expected) {
                std::cerr << "Re-encrypted archive failed verification" << std::endl;
                return false;
            }
        }
        const std::string newRevision = CalculateFileHash(encryptedArchive);
        if (newRevision.empty()) {
            return false;
        }
        if (!AtomicFile::Write(m_archivePath, encryptedArchive)) {
            std::cerr << "Failed to atomically write archive: " << m_archivePath << std::endl;
            return false;
        }

        m_diskRevision = newRevision;
        m_hasDiskRevision = true;

        std::cout << "Archive saved as PQCENC04 (scrypt + AES-256-GCM): "
                  << m_archivePath << std::endl;
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Error saving archive: " << e.what() << std::endl;
        return false;
    }
}

bool CryptoArchive::BuildEncryptedArchive(const std::string& password,
                                          std::vector<uint8_t>& output) const {
    if (password.empty()) {
        std::cerr << "Cannot encrypt an archive without a password" << std::endl;
        return false;
    }
    std::vector<uint8_t> serializedData;
    SecureMemory::ScopedCleanse serializedDataGuard(serializedData);
    if (!ArchiveContent::Encode(m_contents, serializedData)) {
        std::cerr << "Cannot save archive: too many files, or more than 1 GiB in total"
                  << std::endl;
        return false;
    }

    std::vector<uint8_t> salt(SALT_SIZE);
    std::vector<uint8_t> nonce(NONCE_SIZE);
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1 ||
        RAND_bytes(nonce.data(), static_cast<int>(nonce.size())) != 1) {
        return false;
    }

    std::vector<uint8_t> key;
    SecureMemory::ScopedCleanse keyGuard(key);
    if (!ScryptKdf::DeriveKey(password, salt, ARCHIVE_V4.scrypt, key)) {
        return false;
    }

    std::vector<uint8_t> header = BuildSecureHeader(serializedData.size(), salt, nonce);
    std::vector<uint8_t> ciphertext;
    std::vector<uint8_t> tag;
    const bool encrypted = EncryptAesGcm(serializedData, key, nonce, header, ciphertext, tag);
    Cleanse(key);
    Cleanse(serializedData);
    if (!encrypted || ciphertext.empty() || tag.size() != TAG_SIZE) {
        return false;
    }

    output.clear();
    output.reserve(header.size() + ciphertext.size() + tag.size());
    output.insert(output.end(), header.begin(), header.end());
    output.insert(output.end(), ciphertext.begin(), ciphertext.end());
    output.insert(output.end(), tag.begin(), tag.end());
    return true;
}

bool CryptoArchive::AddFile(const std::string& filePath, const std::string& name,
                            ArchiveContent::Progress* progress) {
    std::cout << "---------- CRYPTO ARCHIVE ADD FILE ----------" << std::endl;
    std::cout << "AddFile called with path: '" << filePath << "'" << std::endl;
    std::cout << "Display name: '" << name << "'" << std::endl;
    std::cout << "Archive loaded state: " << (m_isLoaded ? "Yes" : "No") << std::endl;
    
    const std::string entryName =
        name.empty() ? std::filesystem::path(filePath).filename().string() : name;
    std::string validationError;
    if (!m_identityValid || !m_isLoaded ||
        !PathSecurity::ValidateStoredFilename(entryName, &validationError)) {
        std::cout << "Invalid archive filename: " << validationError << std::endl;
        std::cout << "Archive not loaded, returning false" << std::endl;
        std::cout << "-------------------------------------------" << std::endl;
        return false;
    }
    
    // Print diagnostics about the archive state before adding
    std::cout << "Current archive state:" << std::endl;
    std::cout << "Files in archive: " << m_contents.files.size() << std::endl;
    
    try {
        for (const auto& existing : m_contents.files) {
            if (existing.first != entryName &&
                PathSecurity::NamesCollide(existing.first, entryName)) {
                std::cout << "A file with an equivalent name already exists" << std::endl;
                return false;
            }
        }

        // Check if file exists before trying to open it
        if (!std::filesystem::exists(filePath)) {
            std::cout << "File doesn't exist: " << filePath << std::endl;
            std::cout << "-------------------------------------------" << std::endl;
            return false;
        }
        
        // Check if file is readable
        if (!std::filesystem::is_regular_file(filePath)) {
            std::cout << "Path is not a regular file: " << filePath << std::endl;
            std::cout << "-------------------------------------------" << std::endl;
            return false;
        }
        
        std::error_code sizeError;
        const uintmax_t rawFileSize = std::filesystem::file_size(filePath, sizeError);
        if (sizeError || rawFileSize > MAX_ARCHIVE_ENTRY_SIZE ||
            rawFileSize > static_cast<uintmax_t>(std::numeric_limits<size_t>::max()) ||
            rawFileSize > static_cast<uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
            std::cout << "File exceeds the maximum archive entry size" << std::endl;
            return false;
        }

        // Read file data
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open()) {
            std::cout << "Failed to open file: " << filePath << std::endl;
            std::cout << "Error state: " << strerror(errno) << std::endl;
            std::cout << "-------------------------------------------" << std::endl;
            return false;
        }
        
        std::cout << "File opened successfully" << std::endl;
        
        const size_t fileSize = static_cast<size_t>(rawFileSize);
        
        std::cout << "File size: " << fileSize << " bytes" << std::endl;
        
        // Read file content
        std::vector<uint8_t> fileData(fileSize);
        SecureMemory::ScopedCleanse fileDataGuard(fileData);
        if (fileSize > 0) {
            file.read(reinterpret_cast<char*>(fileData.data()),
                      static_cast<std::streamsize>(fileSize));
        }
        if (!file || file.gcount() != static_cast<std::streamsize>(fileSize)) {
            std::cout << "Failed to read entire file. Only read " << file.gcount() << " bytes" << std::endl;
            file.close();
            std::cout << "-------------------------------------------" << std::endl;
            return false;
        }
        file.close();
        
        std::cout << "File read successfully" << std::endl;
        
        // Create file entry
        FileEntry entry;
        entry.name = entryName;
        entry.path = filePath;
        entry.timestamp = GetCurrentTimestamp();
        entry.hash = CalculateFileHash(fileData);
        if (progress != nullptr) {
            progress->total += fileSize;
        }
        if (!ArchiveContent::Pack(fileData, m_contents.compression, entry, progress)) {
            std::cout << "Adding the file was cancelled" << std::endl;
            return false;
        }
        std::cout << "Entry created with name: " << entry.name << std::endl;
        
        // Keep a replaced entry until the new archive has been committed so a
        // failed write can restore the exact in-memory state as well.
        auto previousEntry = m_contents.files.extract(entryName);
        m_contents.files[entryName] = std::move(entry);
        
        std::cout << "Added file to archive: " << entryName << " (" << fileSize << " bytes)" << std::endl;
        std::cout << "Files in archive after adding: " << m_contents.files.size() << std::endl;
        
        // Verify addition was successful
        auto verifyIt = m_contents.files.find(entryName);
        if (verifyIt != m_contents.files.end()) {
            std::cout << "Verified: File '" << entryName << "' exists in archive" << std::endl;
            std::cout << "Stored data size: " << verifyIt->second.data.size() << " bytes" << std::endl;
        } else {
            std::cout << "WARNING: Failed to verify file was added properly!" << std::endl;
        }
        
        // Save the archive to ensure the file is persisted
        std::cout << "Saving archive after adding file..." << std::endl;
        bool saveResult = SaveArchive();
        if (!saveResult) {
            std::cout << "WARNING: Failed to save archive after adding file!" << std::endl;
            auto failedEntry = m_contents.files.extract(entryName);
            if (!failedEntry.empty()) {
                SecureMemory::Cleanse(failedEntry.mapped().data);
            }
            if (!previousEntry.empty()) {
                m_contents.files.insert(std::move(previousEntry));
            }
        } else if (!previousEntry.empty()) {
            SecureMemory::Cleanse(previousEntry.mapped().data);
        }
        
        std::cout << "-------------------------------------------" << std::endl;
        return saveResult;
    } catch (const std::exception& e) {
        std::cout << "Error adding file to archive: " << e.what() << std::endl;
        std::cout << "-------------------------------------------" << std::endl;
        return false;
    }
}

bool CryptoArchive::ExtractFile(const std::string& name, const std::string& outputPath,
                                bool overwrite, bool* destinationExists) {
    if (destinationExists != nullptr) {
        *destinationExists = false;
    }
    std::cout << "\n---------- EXTRACT FILE ----------" << std::endl;
    std::cout << "Extracting file: '" << name << "' to path: '" << outputPath << "'" << std::endl;
    
    if (!m_identityValid || !m_isLoaded ||
        !PathSecurity::ValidateStoredFilename(name) || outputPath.empty()) {
        std::cout << "Archive not loaded!" << std::endl;
        std::cout << "----------------------------------\n" << std::endl;
        return false;
    }
    
    // Diagnosticarea completă a arhivei pentru a vedea starea sa
    DiagnoseArchive();
    
    std::cout << "Searching for file '" << name << "' in archive..." << std::endl;
    std::cout << "Number of files in archive: " << m_contents.files.size() << std::endl;
    
    // Debugging - list all files in archive
    std::cout << "Files in archive:" << std::endl;
    for (const auto& file : m_contents.files) {
        std::cout << "  - '" << file.first << "' (size: " << file.second.data.size() << " bytes)" << std::endl;
    }
    
    // Căutare explicită, caz-insensitivă pentru mai multă reziliență
    const FileEntry* foundEntry = nullptr;
    // Prima încercare - potrivire exactă
    auto it = m_contents.files.find(name);
    if (it != m_contents.files.end()) {
        foundEntry = &(it->second);
        std::cout << "File found with exact match: '" << name << "'" << std::endl;
    } else {
        // A doua încercare - verifică toate cheile, poate există diferențe de majuscule/minuscule
        for (const auto& file : m_contents.files) {
            if (PathSecurity::NamesCollide(file.first, name)) {
                foundEntry = &(file.second);
                std::cout << "File found with case-insensitive match. Requested: '" << name 
                          << "', Found: '" << file.first << "'" << std::endl;
                break;
            }
        }
    }
    
    if (!foundEntry) {
        std::cout << "File not found in archive: '" << name << "'" << std::endl;
        std::cout << "----------------------------------\n" << std::endl;
        return false;
    }
    
    try {
        std::filesystem::path finalPath;
        std::string validationError;
        if (!PathSecurity::ResolveExtractionPath(outputPath, foundEntry->name,
                                                 finalPath, &validationError)) {
            std::cout << "Unsafe extraction path: " << validationError << std::endl;
            return false;
        }
        if (!overwrite && std::filesystem::exists(std::filesystem::symlink_status(finalPath))) {
            std::cout << "Destination already exists; not replacing it" << std::endl;
            if (destinationExists != nullptr) {
                *destinationExists = true;
            }
            return false;
        }
        
        // Create parent directories if they don't exist
        std::filesystem::path parentPath = finalPath.parent_path();
        if (!parentPath.empty()) {
            std::cout << "Creating parent directories: " << parentPath << std::endl;
            try {
                std::filesystem::create_directories(parentPath);
            } catch (const std::exception& e) {
                std::cout << "Failed to create directories: " << e.what() << std::endl;
            }
        }
        
        std::vector<uint8_t> original;
        SecureMemory::ScopedCleanse originalGuard(original);
        if (!ArchiveContent::Unpack(*foundEntry, original)) {
            std::cout << "ERROR: The stored file could not be decompressed" << std::endl;
            return false;
        }
        std::cout << "Writing " << original.size() << " bytes to file..." << std::endl;
        if (!AtomicFile::Write(finalPath, original)) {
            std::cout << "ERROR: Failed to atomically write extracted file!" << std::endl;
            std::cout << "----------------------------------\n" << std::endl;
            return false;
        }
        
        // Verify the file was written successfully
        if (std::filesystem::exists(finalPath)) {
            auto fileSize = std::filesystem::file_size(finalPath);
            std::cout << "File successfully written. Size on disk: " << fileSize << " bytes" << std::endl;
            if (fileSize != original.size()) {
                std::cout << "WARNING: File size mismatch between disk (" << fileSize << ") and memory (" 
                          << original.size() << ")!" << std::endl;
            }
        } else {
            std::cout << "WARNING: File doesn't exist after writing!" << std::endl;
        }
        
        std::cout << "Extracted file: '" << name << "' to '" << finalPath << "'" << std::endl;
        std::cout << "----------------------------------\n" << std::endl;
        return true;
    } catch (const std::exception& e) {
        std::cout << "Error extracting file: " << e.what() << std::endl;
        std::cout << "----------------------------------\n" << std::endl;
        return false;
    }
}

bool CryptoArchive::ExtractFileToMemory(const std::string& name, std::vector<uint8_t>& outData) {
    std::cout << "\n---------- EXTRACT FILE TO MEMORY ----------" << std::endl;
    std::cout << "ExtractFileToMemory called for file: '" << name << "'" << std::endl;
    
    if (!m_identityValid || !m_isLoaded ||
        !PathSecurity::ValidateStoredFilename(name)) {
        std::cerr << "Archive not loaded!" << std::endl;
        std::cout << "------------------------------------------\n" << std::endl;
        return false;
    }
    
    // Ensure outData is empty initially
    outData.clear();
    
    // Diagnosticarea completă a arhivei pentru a vedea starea sa
    DiagnoseArchive();
    
    // Detailed debug information
    std::cout << "Looking for file: '" << name << "'" << std::endl;
    
    // Căutare explicită, caz-insensitivă pentru mai multă reziliență
    const FileEntry* foundEntry = nullptr;
    // Prima încercare - potrivire exactă
    auto it = m_contents.files.find(name);
    if (it != m_contents.files.end()) {
        foundEntry = &(it->second);
        std::cout << "File found with exact match: '" << name << "'" << std::endl;
    } else {
        // A doua încercare - verifică toate cheile, poate există diferențe de majuscule/minuscule
        for (const auto& file : m_contents.files) {
            if (PathSecurity::NamesCollide(file.first, name)) {
                foundEntry = &(file.second);
                std::cout << "File found with case-insensitive match. Requested: '" << name 
                          << "', Found: '" << file.first << "'" << std::endl;
                break;
            }
        }
    }
    
    if (!foundEntry) {
        std::cerr << "File not found: '" << name << "'" << std::endl;
        
        // Print all file names to help debug
        std::cout << "Available files in archive:" << std::endl;
        for (const auto& file : m_contents.files) {
            std::cout << "  - '" << file.first << "' (size: " << file.second.data.size() << " bytes)" << std::endl;
        }
        
        std::cout << "------------------------------------------\n" << std::endl;
        return false;
    }
    
    try {
        if (!ArchiveContent::Unpack(*foundEntry, outData)) {
            std::cerr << "The stored file could not be decompressed" << std::endl;
            return false;
        }
        
        std::cout << "Data copied to output buffer, size: " << outData.size() << " bytes" << std::endl;
        
        std::cout << "------------------------------------------\n" << std::endl;
        return true;
    } catch (const std::exception& e) {
        std::cerr << "Exception during data copy: " << e.what() << std::endl;
        std::cout << "------------------------------------------\n" << std::endl;
        return false;
    }
}

bool CryptoArchive::RemoveFile(const std::string& name) {
    if (!m_identityValid || !m_isLoaded ||
        !PathSecurity::ValidateStoredFilename(name)) {
        return false;
    }
    
    auto it = m_contents.files.find(name);
    if (it == m_contents.files.end()) {
        return false;
    }
    
    auto removedEntry = m_contents.files.extract(it);
    if (!SaveArchive()) {
        m_contents.files.insert(std::move(removedEntry));
        std::cerr << "Failed to persist removal; archive state was restored" << std::endl;
        return false;
    }

    SecureMemory::Cleanse(removedEntry.mapped().data);
    std::cout << "Removed file from archive: " << name << std::endl;
    return true;
}

std::vector<FileEntry> CryptoArchive::GetFileList() const {
    std::vector<FileEntry> fileList;
    for (const auto& pair : m_contents.files) {
        FileEntry metadata;
        metadata.name = pair.second.name;
        metadata.path = pair.second.path;
        metadata.size = pair.second.size;
        metadata.timestamp = pair.second.timestamp;
        metadata.hash = pair.second.hash;
        metadata.method = pair.second.method;
        fileList.push_back(std::move(metadata));
    }
    return fileList;
}

std::vector<uint8_t> CryptoArchive::GetFileData(const std::string& name) const {
    if (!m_isLoaded) {
        return {};
    }
    
    auto it = m_contents.files.find(name);
    if (it == m_contents.files.end()) {
        return {};
    }
    
    std::vector<uint8_t> original;
    (void)ArchiveContent::Unpack(it->second, original);
    return original;
}

bool CryptoArchive::ArchiveExists() const {
    return m_identityValid && std::filesystem::is_regular_file(m_archivePath);
}

CryptoArchive::ArchiveStats CryptoArchive::GetStats() const {
    ArchiveStats stats{};
    stats.totalFiles = m_contents.files.size();
    stats.totalSize = 0;
    stats.lastModified = m_identityValid
        ? FormatFileModificationTime(m_archivePath)
        : "Unavailable";
    
    for (const auto& pair : m_contents.files) {
        stats.totalSize += pair.second.size;
        stats.storedSize += pair.second.data.size();
    }
    
    return stats;
}

bool CryptoArchive::VerifyIntegrity() const {
    if (!m_isLoaded) {
        return false;
    }
    
    for (const auto& pair : m_contents.files) {
        const FileEntry& entry = pair.second;
        std::vector<uint8_t> original;
        SecureMemory::ScopedCleanse originalGuard(original);
        if (!ArchiveContent::Unpack(entry, original) ||
            CalculateFileHash(original) != entry.hash) {
            std::cout << "Integrity check failed for file: " << entry.name << std::endl;
            return false;
        }
    }
    
    return true;
}

std::vector<uint8_t> CryptoArchive::DecryptArchiveData(const std::string& password,
                                                       StoredFormat* format,
                                                       std::string* diskRevision) const {
    if (diskRevision) {
        diskRevision->clear();
    }

    if (password.empty()) {
        std::cerr << "Archive password cannot be empty" << std::endl;
        return {};
    }

    try {
        std::ifstream file(m_archivePath, std::ios::binary);
        if (!file.is_open()) {
            std::cerr << "Could not open archive for reading" << std::endl;
            return {};
        }

        file.seekg(0, std::ios::end);
        const std::streamoff endPosition = file.tellg();
        if (endPosition <= 0 ||
            static_cast<uint64_t>(endPosition) > MAX_ARCHIVE_CONTAINER_SIZE) {
            std::cerr << "Archive is empty or unreadable" << std::endl;
            return {};
        }
        file.seekg(0, std::ios::beg);

        const size_t fileSize = static_cast<size_t>(endPosition);
        std::vector<uint8_t> archiveData(fileSize);
        file.read(reinterpret_cast<char*>(archiveData.data()),
                  static_cast<std::streamsize>(archiveData.size()));
        if (!file || file.gcount() != static_cast<std::streamsize>(archiveData.size())) {
            std::cerr << "Failed to read complete archive" << std::endl;
            return {};
        }
        file.close();

        if (!FormatValidation::ValidateArchiveFile(archiveData.data(), archiveData.size())) {
            std::cerr << "Invalid or unsupported archive container" << std::endl;
            return {};
        }

        if (diskRevision) {
            *diskRevision = CalculateFileHash(archiveData);
            if (diskRevision->empty()) {
                return {};
            }
        }

        const bool current = HasMagic(archiveData, ARCHIVE_V4);
        if (current || HasMagic(archiveData, ARCHIVE_V3) || HasMagic(archiveData, ARCHIVE_V2)) {
            std::vector<uint8_t> plaintext;
            if (!DecryptSecureArchiveBytes(archiveData, password, plaintext)) {
                std::cerr << "Archive authentication failed: wrong password or modified data" << std::endl;
                return {};
            }
            if (format != nullptr) {
                *format = current ? StoredFormat::Current : StoredFormat::Authenticated;
            }
            return plaintext;
        }

        if (archiveData.size() >= LEGACY_ARCHIVE_MAGIC.size() &&
            std::equal(LEGACY_ARCHIVE_MAGIC.begin(), LEGACY_ARCHIVE_MAGIC.end(),
                       archiveData.begin())) {
            if (archiveData.size() < 16) {
                return {};
            }

            uint64_t dataSize = 0;
            std::memcpy(&dataSize, archiveData.data() + LEGACY_ARCHIVE_MAGIC.size(),
                        sizeof(dataSize));
            if (dataSize == 0 || dataSize != archiveData.size() - 16) {
                std::cerr << "Invalid legacy archive size" << std::endl;
                return {};
            }

            std::vector<uint8_t> key = DeriveLegacyKey(password);
            SecureMemory::ScopedCleanse keyGuard(key);
            if (key.empty()) {
                return {};
            }

            std::vector<uint8_t> plaintext(static_cast<size_t>(dataSize));
            for (size_t i = 0; i < plaintext.size(); ++i) {
                plaintext[i] = archiveData[16 + i] ^ key[i % key.size()];
            }
            Cleanse(key);
            if (format != nullptr) {
                *format = StoredFormat::Unauthenticated;
            }
            std::cout << "Loaded legacy PQCENC01 archive; the next save will migrate it to PQCENC04"
                      << std::endl;
            return plaintext;
        }

        std::cerr << "Unknown archive format; refusing to treat it as plaintext" << std::endl;
        return {};
    } catch (const std::exception& e) {
        std::cerr << "Error during decryption: " << e.what() << std::endl;
        return {};
    }
}

bool CryptoArchive::ParseContents(const std::vector<uint8_t>& plaintext, StoredFormat format,
                                  ArchiveContent::Contents& contents) {
    return format == StoredFormat::Current
        ? ArchiveContent::Decode(plaintext, contents)
        : ArchiveContent::DecodeLegacy(plaintext, contents);
}

bool CryptoArchive::RepackAndSave(Compression compression, ArchiveContent::Progress* progress) {
    ArchiveContent::Contents previous;
    previous.compression = compression;
    if (!ArchiveContent::Repack(m_contents.files, compression, previous.files, progress)) {
        return false;
    }
    const auto swapContents = [&] {
        std::swap(m_contents.compression, previous.compression);
        m_contents.files.swap(previous.files);
    };
    swapContents();
    const bool saved = PersistArchive(true);
    if (!saved) {
        swapContents();
    }
    ArchiveContent::Cleanse(previous.files);
    return saved;
}

CryptoArchive::Compression CryptoArchive::GetCompression() const {
    return m_contents.compression;
}

bool CryptoArchive::SetCompression(Compression compression, bool repackFiles,
                                   ArchiveContent::Progress* progress) {
    if (!m_identityValid || !m_isLoaded) {
        return false;
    }
    try {
        if (repackFiles) {
            return RepackAndSave(compression, progress);
        }
        const Compression previous = m_contents.compression;
        m_contents.compression = compression;
        if (!SaveArchive()) {
            m_contents.compression = previous;
            return false;
        }
        return true;
    } catch (const std::exception& error) {
        std::cerr << "Could not change the compression: " << error.what() << std::endl;
        return false;
    }
}

std::string CryptoArchive::CalculateFileHash(const std::vector<uint8_t>& data) const {
    std::array<unsigned char, 32> hash{};
    unsigned int hashLength = 0;
    if (EVP_Digest(data.data(), data.size(), hash.data(), &hashLength,
                   EVP_sha256(), nullptr) != 1 || hashLength != hash.size()) {
        return {};
    }
    
    std::stringstream ss;
    for (size_t i = 0; i < hash.size(); i++) {
        ss << std::hex << std::setw(2) << std::setfill('0') << (int)hash[i];
    }
    return ss.str();
}

std::string CryptoArchive::GetCurrentTimestamp() const {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    
    std::stringstream ss;
    ss << std::put_time(std::localtime(&time_t), "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

std::string CryptoArchive::GetArchiveFilePath() const {
    std::filesystem::path path;
    return PathSecurity::ArchiveFilePath(m_username, m_archiveName, path)
        ? path.string() : std::string{};
}

void CryptoArchive::DiagnoseArchive() {
    std::cout << "\n========== ARCHIVE DIAGNOSTIC ==========\n" << std::endl;
    
    // Archive state
    std::cout << "Username: " << m_username << std::endl;
    std::cout << "Archive path: " << m_archivePath << std::endl;
    std::cout << "Archive loaded: " << (m_isLoaded ? "Yes" : "No") << std::endl;
    std::cout << "Archive exists on disk: " << (std::filesystem::exists(m_archivePath) ? "Yes" : "No") << std::endl;
    
    // Check if file member variable is properly initialized
    std::cout << "m_contents.files valid: " << (m_contents.files.empty() ? "Empty" : "Has entries") << std::endl;
    std::cout << "m_contents.files.size(): " << m_contents.files.size() << std::endl;
    
    if (std::filesystem::exists(m_archivePath)) {
        try {
            auto fileSize = std::filesystem::file_size(m_archivePath);
            std::cout << "Archive file size: " << fileSize << " bytes" << std::endl;
        } catch (const std::exception& e) {
            std::cout << "Error getting archive file size: " << e.what() << std::endl;
        }
    }
    
    // Files in memory
    std::cout << "\nFiles in memory: " << m_contents.files.size() << std::endl;
    int count = 0;
    for (const auto& pair : m_contents.files) {
        const FileEntry& entry = pair.second;
        std::cout << "\n[" << count++ << "] File: " << entry.name << std::endl;
        std::cout << "  Size: " << entry.size << " bytes" << std::endl;
        std::cout << "  Data vector size: " << entry.data.size() << " bytes" << std::endl;
        std::cout << "  Timestamp: " << entry.timestamp << std::endl;
        std::cout << "  Hash: " << entry.hash << std::endl;
        
    }
    
    std::cout << "\n=========================================\n" << std::endl;
}

bool CryptoArchive::ResetArchive(const std::string& password) {
    std::cout << "\n---------- RESET ARCHIVE ----------" << std::endl;
    std::cout << "Resetting archive for user: " << m_username << std::endl;
    
    if (password.empty()) {
        return false;
    }

    // Keep the current in-memory state until the empty replacement has been
    // durably committed. SaveArchive itself performs the atomic replacement.
    std::map<std::string, FileEntry> previousFiles;
    previousFiles.swap(m_contents.files);
    SecureMemory::SecureString previousPassword(m_password.get());
    const bool previousLoadedState = m_isLoaded;

    m_contents.files.clear();
    m_isLoaded = true;
    if (!m_password.assign(password)) {
        m_password.assign(previousPassword.get());
        m_contents.files.swap(previousFiles);
        m_isLoaded = previousLoadedState;
        return false;
    }

    std::cout << "Creating new empty archive atomically..." << std::endl;
    const bool success = SaveArchive();
    if (!success) {
        m_password.assign(previousPassword.get());
        m_contents.files.swap(previousFiles);
        m_isLoaded = previousLoadedState;
    } else {
        for (auto& [name, entry] : previousFiles) {
            (void)name;
            SecureMemory::Cleanse(entry.data);
        }
        previousFiles.clear();
    }
    
    if (success) {
        std::cout << "Archive successfully reset and reinitialized!" << std::endl;
    } else {
        std::cout << "Failed to reset and reinitialize archive!" << std::endl;
    }
    
    std::cout << "---------------------------------\n" << std::endl;
    return success;
}

bool CryptoArchive::ResetArchive() {
    if (m_password.empty()) {
        return false;
    }
    return ResetArchive(m_password.get());
}

bool CryptoArchive::RepairArchive() {
    std::cout << "\n---------- REPAIR ARCHIVE ----------" << std::endl;
    std::cout << "Attempting to repair archive for user: " << m_username << std::endl;
    
    if (!m_isLoaded) {
        std::cout << "Cannot repair - archive not loaded!" << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }
    
    struct MetadataUndo {
        std::string key;
        size_t size;
        std::string hash;
    };
    int issuesFixed = 0;
    bool unreadable = false;
    std::vector<MetadataUndo> metadataUndo;
    std::vector<std::string> keysToRemove;
    std::vector<std::map<std::string, FileEntry>::node_type> removedEntries;
    
    std::cout << "Scanning for issues in " << m_contents.files.size() << " files..." << std::endl;
    
    // First pass - identify issues
    for (auto& pair : m_contents.files) {
        const std::string& name = pair.first;
        FileEntry& entry = pair.second;
        bool hasIssues = false;
        
        if (!PathSecurity::ValidateStoredFilename(name) || entry.name != name) {
            std::cout << "ERROR: Found file with invalid name - marking for removal" << std::endl;
            keysToRemove.push_back(name);
            continue;
        }

        const size_t previousSize = entry.size;
        const std::string previousHash = entry.hash;
        
        // Check size/data mismatch
        if (entry.method == FileEntry::Method::Stored && entry.size != entry.data.size()) {
            std::cout << "ISSUE: File '" << name << "' has size mismatch. "
                      << "Reported: " << entry.size << ", Actual: " << entry.data.size() << " bytes" << std::endl;
            // Fix the size to match the actual data
            entry.size = entry.data.size();
            hasIssues = true;
            issuesFixed++;
        }
        
        // Check for valid hash
        std::vector<uint8_t> original;
        SecureMemory::ScopedCleanse originalGuard(original);
        if (!ArchiveContent::Unpack(entry, original)) {
            std::cout << "ERROR: File '" << name << "' cannot be decompressed" << std::endl;
            unreadable = true;
            continue;
        }
        std::string calculatedHash = CalculateFileHash(original);
        if (calculatedHash != entry.hash) {
            std::cout << "ISSUE: File '" << name << "' has invalid hash" << std::endl;
            entry.hash = calculatedHash;
            hasIssues = true;
            issuesFixed++;
        }
        
        if (hasIssues) {
            metadataUndo.push_back({name, previousSize, previousHash});
            std::cout << "Fixed issues with file: '" << name << "'" << std::endl;
        }
    }
    
    // Remove problematic files
    for (const auto& key : keysToRemove) {
        auto invalidEntry = m_contents.files.extract(key);
        if (!invalidEntry.empty()) {
            removedEntries.push_back(std::move(invalidEntry));
        }
        std::cout << "Removed invalid file entry with key: '" << key << "'" << std::endl;
        issuesFixed++;
    }
    
    // Save the repaired archive
    if (issuesFixed > 0) {
        std::cout << "Fixed " << issuesFixed << " issues. Saving repaired archive..." << std::endl;
        if (SaveArchive()) {
            for (auto& removed : removedEntries) {
                SecureMemory::Cleanse(removed.mapped().data);
            }
            std::cout << "Archive repair saved" << std::endl;
            std::cout << "---------------------------------\n" << std::endl;
            return !unreadable;
        } else {
            std::cout << "Failed to save repaired archive!" << std::endl;
            for (const auto& undo : metadataUndo) {
                auto entry = m_contents.files.find(undo.key);
                if (entry != m_contents.files.end()) {
                    entry->second.size = undo.size;
                    entry->second.hash = undo.hash;
                }
            }
            for (auto& removed : removedEntries) {
                m_contents.files.insert(std::move(removed));
            }
            std::cout << "Repair rollback restored the previous in-memory state" << std::endl;
            std::cout << "---------------------------------\n" << std::endl;
            return false;
        }
    } else {
        std::cout << "Nothing to repair in the archive." << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return !unreadable;
    }
}

std::vector<std::string> CryptoArchive::FindUserArchives(const std::string& username) {
    std::cout << "\n---------- FIND USER ARCHIVES ----------" << std::endl;
    std::vector<std::string> archives;
    if (!PathSecurity::ValidateUsername(username)) {
        return archives;
    }
    std::string archivesDir = "archives";
    std::string userPrefix = username + "_";
    
    std::cout << "Looking for archives for user: " << username << std::endl;
    std::cout << "User prefix: " << userPrefix << std::endl;
    std::cout << "Archives directory exists: " << (std::filesystem::exists(archivesDir) ? "Yes" : "No") << std::endl;
    
    // Ensure the archives directory exists
    if (!std::filesystem::exists(archivesDir)) {
        std::cout << "Archives directory does not exist!" << std::endl;
        std::cout << "--------------------------------------\n" << std::endl;
        return archives; // Return empty list if directory doesn't exist
    }
    
    // Iterate through the directory and find all archives that match the username prefix
    std::cout << "Files in archives directory:" << std::endl;
    for (const auto& entry : std::filesystem::directory_iterator(archivesDir)) {
        if (entry.is_regular_file() && !entry.is_symlink()) {
            std::string filename = entry.path().filename().string();
            std::cout << " - " << filename;
            
            // Check if the file starts with the username prefix
            if (filename.size() > userPrefix.size() + 4 &&
                filename.compare(0, userPrefix.size(), userPrefix) == 0 &&
                entry.path().extension() == ".enc") {
                // Extract archive name from filename (remove username_ prefix and .enc extension)
                std::string archiveName = filename.substr(userPrefix.length());
                std::cout << " (matches user prefix)";
                
                archiveName.resize(archiveName.size() - 4);
                std::cout << ", extracted name: " << archiveName;

                const bool collision = std::any_of(
                    archives.begin(), archives.end(), [&](const std::string& existing) {
                        return PathSecurity::NamesCollide(existing, archiveName);
                    });
                if (PathSecurity::ValidateArchiveName(archiveName) && !collision) {
                    archives.push_back(archiveName);
                    std::cout << ", added to list" << std::endl;
                } else {
                    std::cout << ", rejected unsafe or colliding name" << std::endl;
                }
            } else {
                std::cout << " (no match)" << std::endl;
            }
        } else {
            std::cout << " (not a regular file)" << std::endl;
        }
    }
    
    std::cout << "Found " << archives.size() << " archives for user " << username << std::endl;
    for (size_t i = 0; i < archives.size(); i++) {
        std::cout << " [" << i << "] " << archives[i] << std::endl;
    }
    std::cout << "--------------------------------------\n" << std::endl;
    return archives;
}

void CryptoArchive::SetArchiveName(const std::string& archiveName) {
    if (!PathSecurity::ValidateArchiveName(archiveName)) {
        return;
    }
    const std::string previousName = m_archiveName;
    const std::string previousRevision = m_diskRevision;
    const bool previousHasRevision = m_hasDiskRevision;
    m_archiveName = archiveName;
    m_archivePath = GetArchiveFilePath();
    m_identityValid = !m_archivePath.empty();
    if (!m_identityValid) {
        m_archiveName = previousName;
        m_archivePath = GetArchiveFilePath();
        m_identityValid = !m_archivePath.empty();
        m_diskRevision = previousRevision;
        m_hasDiskRevision = previousHasRevision;
    } else {
        m_diskRevision.clear();
        m_hasDiskRevision = false;
    }
}

std::string CryptoArchive::GetArchiveName() const {
    return m_archiveName;
}

bool CryptoArchive::CreateNewArchive(const std::string& username, const std::string& password, const std::string& archiveName) {
    if (!PathSecurity::ValidateUsername(username) ||
        !PathSecurity::ValidateArchiveName(archiveName)) {
        return false;
    }
    for (const auto& existing : FindUserArchives(username)) {
        if (PathSecurity::NamesCollide(existing, archiveName)) {
            return false;
        }
    }
    // Verifică dacă există deja o arhivă cu acest nume
    CryptoArchive archive(username, archiveName);
    
    // Dacă arhiva există, returnăm false
    if (archive.ArchiveExists()) {
        return false;
    }
    
    // Inițializăm și salvăm noua arhivă
    return archive.InitializeArchive(password);
}

bool CryptoArchive::RenameArchive(const std::string& username,
                                  const std::string& currentName,
                                  const std::string& newName,
                                  std::string* error) {
    const auto fail = [error](const std::string& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };

    std::string validationError;
    if (!PathSecurity::ValidateUsername(username, &validationError) ||
        !PathSecurity::ValidateArchiveName(currentName, &validationError) ||
        !PathSecurity::ValidateArchiveName(newName, &validationError)) {
        return fail(validationError);
    }
    if (currentName == newName) {
        return fail("Enter a different archive name.");
    }

    for (const auto& existing : FindUserArchives(username)) {
        if (PathSecurity::NamesCollide(existing, newName)) {
            return fail("An archive with this name already exists.");
        }
    }

    std::filesystem::path sourcePath;
    std::filesystem::path destinationPath;
    if (!PathSecurity::ArchiveFilePath(username, currentName, sourcePath, &validationError) ||
        !PathSecurity::ArchiveFilePath(username, newName, destinationPath, &validationError)) {
        return fail(validationError.empty() ? "Could not resolve the archive path."
                                            : validationError);
    }

    std::error_code fileError;
    if (!std::filesystem::is_regular_file(sourcePath, fileError) || fileError) {
        return fail("The source archive does not exist or is not a regular file.");
    }
    if (!AtomicFile::RenameNoReplace(sourcePath, destinationPath)) {
        return fail("The archive could not be renamed without replacing another file.");
    }

    if (error != nullptr) {
        error->clear();
    }
    return true;
}

bool CryptoArchive::ChangePassword(const std::string& oldPassword, const std::string& newPassword) {
    std::cout << "\n---------- CHANGE PASSWORD ----------" << std::endl;
    
    if (!m_isLoaded) {
        std::cout << "Cannot change password - archive not loaded!" << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }

    if (newPassword.empty()) {
        std::cout << "New password cannot be empty" << std::endl;
        return false;
    }
    
    // First verify the old password by attempting to decrypt the archive
    std::vector<uint8_t> decryptedData = DecryptArchiveData(oldPassword);
    SecureMemory::ScopedCleanse decryptedDataGuard(decryptedData);
    if (decryptedData.empty()) {
        std::cout << "Invalid old password!" << std::endl;
        std::cout << "---------------------------------\n" << std::endl;
        return false;
    }
    
    // Old password is correct, update the stored password.
    // Keep the current value until the new encrypted file is written successfully.
    SecureMemory::SecureString previousPassword(m_password.get());
    if (!m_password.assign(newPassword)) {
        return false;
    }
    const bool saveResult = SaveArchive();
    if (!saveResult) {
        m_password.assign(previousPassword.get());
        std::cout << "Password change failed; previous password remains active" << std::endl;
    } else {
        std::cout << "Password changed successfully" << std::endl;
    }
    
    std::cout << "---------------------------------\n" << std::endl;
    return saveResult;
}

bool CryptoArchive::PreparePasswordChange(const std::string& oldPassword,
                                          const std::string& newPassword,
                                          std::vector<uint8_t>& replacement) const {
    if (!m_isLoaded || oldPassword.empty() || newPassword.empty() ||
        !m_password.equals(oldPassword)) {
        return false;
    }

    // The file on disk may be older than the current format, so contents are compared
    // in their current encoding.
    StoredFormat format = StoredFormat::Current;
    std::vector<uint8_t> plaintext = DecryptArchiveData(oldPassword, &format);
    SecureMemory::ScopedCleanse plaintextGuard(plaintext);
    ArchiveContent::Contents onDisk;
    std::vector<uint8_t> diskContents;
    SecureMemory::ScopedCleanse diskGuard(diskContents);
    std::vector<uint8_t> expected;
    SecureMemory::ScopedCleanse expectedGuard(expected);
    const bool unchanged = !plaintext.empty() && ParseContents(plaintext, format, onDisk) &&
                           ArchiveContent::Encode(onDisk, diskContents) &&
                           ArchiveContent::Encode(m_contents, expected) &&
                           diskContents == expected;
    ArchiveContent::Cleanse(onDisk.files);
    if (!unchanged || !BuildEncryptedArchive(newPassword, replacement)) {
        return false;
    }

    std::vector<uint8_t> verified;
    SecureMemory::ScopedCleanse verifiedGuard(verified);
    return DecryptSecureArchiveBytes(replacement, newPassword, verified) && verified == expected;
}

bool CryptoArchive::ReloadArchive() {
    if (m_password.empty()) {
        return false;
    }
    return LoadArchive(m_password.get());
}

void CryptoArchive::ClearDecryptedData() noexcept {
    ArchiveContent::Cleanse(m_contents.files);
    m_contents.files.clear();
}
