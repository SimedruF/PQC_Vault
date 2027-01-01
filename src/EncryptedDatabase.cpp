#include "EncryptedDatabase.h"
#include "AtomicFile.h"
#include "FormatValidation.h"
#include "KdfParams.h"
#include "ScryptKdf.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <sstream>
#include <iomanip>
#include <ctime>
#include <chrono>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace {

// Identity of an authenticated container: the magic, version and KDF parameters
// always change together.
struct ContainerFormat {
    std::array<uint8_t, 8> magic;
    uint32_t version;
    KdfParams::Scrypt scrypt;
};

constexpr ContainerFormat DATABASE_V2 = {
    {'P', 'Q', 'C', 'D', 'B', '0', '0', '2'}, 2, KdfParams::SCRYPT_LEGACY};
constexpr ContainerFormat DATABASE_V3 = {
    {'P', 'Q', 'C', 'D', 'B', '0', '0', '3'}, 3, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat BACKUP_V1 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '1'}, 1, KdfParams::SCRYPT_LEGACY};
constexpr ContainerFormat BACKUP_V2 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '2'}, 2, KdfParams::SCRYPT_CURRENT};
// Marks authenticated payloads that use the escaped encoding. Older payloads
// start directly with '{'.
constexpr char DATABASE_PAYLOAD_PREFIX[] = "PQCDBJSON3\n";
constexpr char BACKUP_PAYLOAD_PREFIX[] = "PQCBKJSON2\n";
constexpr char LEGACY_DATABASE_HEADER[] = "PQCWALLET_DB_v1.0\n";
constexpr size_t SALT_SIZE = KdfParams::SALT_SIZE;
constexpr size_t NONCE_SIZE = 12;
constexpr size_t TAG_SIZE = 16;
constexpr size_t FIXED_HEADER_SIZE = 52;
constexpr uint64_t MAX_DATABASE_FILE_SIZE = 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t MAX_BACKUP_FILE_SIZE = 1024ULL * 1024ULL * 1024ULL;

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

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
    if (offset > input.size() || input.size() - offset < sizeof(value)) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < sizeof(value); ++i) {
        value = (value << 8U) | input[offset++];
    }
    return true;
}

bool ReadUint64(const std::vector<uint8_t>& input, size_t& offset, uint64_t& value) {
    if (offset > input.size() || input.size() - offset < sizeof(value)) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < sizeof(value); ++i) {
        value = (value << 8U) | input[offset++];
    }
    return true;
}

void Cleanse(std::vector<uint8_t>& data) {
    if (!data.empty()) {
        OPENSSL_cleanse(data.data(), data.size());
    }
}

bool HasMagic(const std::vector<uint8_t>& input, const ContainerFormat& format) {
    return input.size() >= format.magic.size() &&
           std::equal(format.magic.begin(), format.magic.end(), input.begin());
}

std::vector<uint8_t> BuildAuthenticatedHeader(const ContainerFormat& format,
                                              uint64_t ciphertextSize,
                                              const std::vector<uint8_t>& salt,
                                              const std::vector<uint8_t>& nonce) {
    std::vector<uint8_t> header;
    header.reserve(FIXED_HEADER_SIZE + salt.size() + nonce.size());
    header.insert(header.end(), format.magic.begin(), format.magic.end());
    AppendUint32(header, format.version);
    AppendUint32(header, KdfParams::SCRYPT_ID);
    AppendUint64(header, format.scrypt.n);
    AppendUint32(header, format.scrypt.r);
    AppendUint32(header, format.scrypt.p);
    AppendUint32(header, static_cast<uint32_t>(salt.size()));
    AppendUint32(header, static_cast<uint32_t>(nonce.size()));
    AppendUint32(header, static_cast<uint32_t>(TAG_SIZE));
    AppendUint64(header, ciphertextSize);
    header.insert(header.end(), salt.begin(), salt.end());
    header.insert(header.end(), nonce.begin(), nonce.end());
    return header;
}

bool EncryptAuthenticatedPayload(const ContainerFormat& format,
                                 const std::string& password,
                                 const std::string& plaintext,
                                 std::vector<uint8_t>& output) {
    if (plaintext.empty() || plaintext.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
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
    if (!ScryptKdf::DeriveKey(password, salt, format.scrypt, key)) {
        return false;
    }

    std::vector<uint8_t> header =
        BuildAuthenticatedHeader(format, plaintext.size(), salt, nonce);
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(nonce.size()), nullptr) != 1 ||
        EVP_EncryptInit_ex(context.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        Cleanse(key);
        return false;
    }

    int outputLength = 0;
    if (EVP_EncryptUpdate(context.get(), nullptr, &outputLength, header.data(),
                          static_cast<int>(header.size())) != 1) {
        Cleanse(key);
        return false;
    }

    std::vector<uint8_t> ciphertext(plaintext.size() + TAG_SIZE);
    int ciphertextLength = 0;
    if (EVP_EncryptUpdate(context.get(), ciphertext.data(), &outputLength,
                          reinterpret_cast<const uint8_t*>(plaintext.data()),
                          static_cast<int>(plaintext.size())) != 1) {
        Cleanse(key);
        return false;
    }
    ciphertextLength = outputLength;

    if (EVP_EncryptFinal_ex(context.get(), ciphertext.data() + ciphertextLength,
                            &outputLength) != 1) {
        Cleanse(key);
        return false;
    }
    ciphertextLength += outputLength;
    ciphertext.resize(static_cast<size_t>(ciphertextLength));

    std::vector<uint8_t> tag(TAG_SIZE);
    if (EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG,
                            static_cast<int>(tag.size()), tag.data()) != 1) {
        Cleanse(key);
        return false;
    }
    Cleanse(key);

    output = std::move(header);
    output.insert(output.end(), ciphertext.begin(), ciphertext.end());
    output.insert(output.end(), tag.begin(), tag.end());
    return true;
}

bool DecryptAuthenticatedPayload(const ContainerFormat& format,
                                 const std::string& password,
                                 const std::vector<uint8_t>& input,
                                 std::string& plaintext) {
    if (input.size() < FIXED_HEADER_SIZE + SALT_SIZE + NONCE_SIZE + TAG_SIZE ||
        !HasMagic(input, format)) {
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
    if (!ReadUint32(input, offset, version) || !ReadUint32(input, offset, kdf) ||
        !ReadUint64(input, offset, scrypt.n) || !ReadUint32(input, offset, scrypt.r) ||
        !ReadUint32(input, offset, scrypt.p) || !ReadUint32(input, offset, saltSize) ||
        !ReadUint32(input, offset, nonceSize) || !ReadUint32(input, offset, tagSize) ||
        !ReadUint64(input, offset, ciphertextSize)) {
        return false;
    }

    if (version != format.version || kdf != KdfParams::SCRYPT_ID ||
        scrypt != format.scrypt ||
        saltSize != SALT_SIZE || nonceSize != NONCE_SIZE || tagSize != TAG_SIZE ||
        ciphertextSize == 0 || ciphertextSize > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    const uint64_t variableSize = static_cast<uint64_t>(saltSize) + nonceSize +
                                  ciphertextSize + tagSize;
    if (variableSize > input.size() - offset ||
        offset + static_cast<size_t>(variableSize) != input.size()) {
        return false;
    }

    std::vector<uint8_t> salt(input.begin() + static_cast<std::ptrdiff_t>(offset),
                              input.begin() + static_cast<std::ptrdiff_t>(offset + saltSize));
    offset += saltSize;
    std::vector<uint8_t> nonce(input.begin() + static_cast<std::ptrdiff_t>(offset),
                               input.begin() + static_cast<std::ptrdiff_t>(offset + nonceSize));
    offset += nonceSize;
    const size_t headerSize = offset;
    std::vector<uint8_t> ciphertext(
        input.begin() + static_cast<std::ptrdiff_t>(offset),
        input.begin() + static_cast<std::ptrdiff_t>(offset + ciphertextSize));
    offset += static_cast<size_t>(ciphertextSize);
    std::vector<uint8_t> tag(input.begin() + static_cast<std::ptrdiff_t>(offset), input.end());

    std::vector<uint8_t> key;
    SecureMemory::ScopedCleanse keyGuard(key);
    if (!ScryptKdf::DeriveKey(password, salt, format.scrypt, key)) {
        return false;
    }

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!context ||
        EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(nonce.size()), nullptr) != 1 ||
        EVP_DecryptInit_ex(context.get(), nullptr, nullptr, key.data(), nonce.data()) != 1) {
        Cleanse(key);
        return false;
    }

    int outputLength = 0;
    if (EVP_DecryptUpdate(context.get(), nullptr, &outputLength, input.data(),
                          static_cast<int>(headerSize)) != 1) {
        Cleanse(key);
        return false;
    }

    std::vector<uint8_t> decrypted(ciphertext.size() + TAG_SIZE);
    SecureMemory::ScopedCleanse decryptedGuard(decrypted);
    int plaintextLength = 0;
    if (EVP_DecryptUpdate(context.get(), decrypted.data(), &outputLength,
                          ciphertext.data(), static_cast<int>(ciphertext.size())) != 1) {
        Cleanse(key);
        Cleanse(decrypted);
        return false;
    }
    plaintextLength = outputLength;

    if (EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG,
                            static_cast<int>(tag.size()), tag.data()) != 1 ||
        EVP_DecryptFinal_ex(context.get(), decrypted.data() + plaintextLength,
                            &outputLength) != 1) {
        Cleanse(key);
        Cleanse(decrypted);
        return false;
    }
    Cleanse(key);
    plaintextLength += outputLength;
    plaintext.assign(reinterpret_cast<const char*>(decrypted.data()),
                     static_cast<size_t>(plaintextLength));
    Cleanse(decrypted);
    return true;
}

bool EncryptDatabasePayload(const std::string& password,
                            const std::string& plaintext,
                            std::vector<uint8_t>& output) {
    return EncryptAuthenticatedPayload(DATABASE_V3, password, plaintext, output);
}

bool DecryptDatabasePayload(const std::string& password,
                            const std::vector<uint8_t>& input,
                            std::string& plaintext) {
    return FormatValidation::ValidateDatabaseFile(input.data(), input.size()) &&
           DecryptAuthenticatedPayload(HasMagic(input, DATABASE_V2) ? DATABASE_V2 : DATABASE_V3,
                                       password, input, plaintext);
}

bool EncryptBackupPayload(const std::string& password,
                          const std::string& plaintext,
                          std::vector<uint8_t>& output) {
    return EncryptAuthenticatedPayload(BACKUP_V2, password, plaintext, output);
}

bool DecryptBackupPayload(const std::string& password,
                          const std::vector<uint8_t>& input,
                          std::string& plaintext) {
    return FormatValidation::ValidateBackupFile(input.data(), input.size()) &&
           DecryptAuthenticatedPayload(HasMagic(input, BACKUP_V1) ? BACKUP_V1 : BACKUP_V2,
                                       password, input, plaintext);
}

bool ReadBackupFile(const std::filesystem::path& path, std::vector<uint8_t>& output) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) {
        return false;
    }
    const uintmax_t rawSize = std::filesystem::file_size(path, error);
    if (error || rawSize == 0 || rawSize > MAX_BACKUP_FILE_SIZE ||
        rawSize > static_cast<uintmax_t>(std::numeric_limits<size_t>::max()) ||
        rawSize > static_cast<uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    output.resize(static_cast<size_t>(rawSize));
    file.read(reinterpret_cast<char*>(output.data()),
              static_cast<std::streamsize>(output.size()));
    return file.good() ||
           (file.eof() && file.gcount() == static_cast<std::streamsize>(output.size()));
}

void CleanseJson(SimpleJSON& json) {
    for (auto& [key, value] : json.data) {
        (void)key;
        SecureMemory::Cleanse(value);
    }
    json.data.clear();
}

bool IsUserKey(const std::string& key) {
    return key.rfind("user_", 0) == 0 && key.size() > 5;
}

bool HasPrefix(const std::string& text, const char* prefix) {
    return text.rfind(prefix, 0) == 0;
}

bool ValidateDatabaseJson(const SimpleJSON& json) {
    if (!json.isMember("version") || json["version"] != "3.0" ||
        !json.isMember("created_at") || json["created_at"].empty() ||
        !json.isMember("algorithm") || json["algorithm"] != "scrypt/AES-256-GCM") {
        return false;
    }

    for (const auto& [key, value] : json.data) {
        if (key == "version" || key == "created_at" || key == "algorithm") {
            continue;
        }
        SimpleJSON record;
        const bool valid = IsUserKey(key) && record.parseEscaped(value) &&
            record["username"] == key.substr(5) && record.isMember("email") &&
            record.isMember("website") && record.isMember("created_at") &&
            record.isMember("last_login") &&
            (!record["password"].empty() ||
             (!record["encrypted_password"].empty() && !record["salt"].empty()));
        CleanseJson(record);
        if (!valid) {
            return false;
        }
    }
    return true;
}

std::string EncodeDatabase(const SimpleJSON& json) {
    std::string members = json.toEscapedString();
    std::string payload = DATABASE_PAYLOAD_PREFIX + members;
    SecureMemory::Cleanse(members);
    return payload;
}

// Older payloads are converted to escaped records in memory. lossless is false
// when re-encoding the parsed data does not reproduce the payload, which means
// that an unescaped character has damaged it.
bool DecodeDatabase(const std::string& payload, SimpleJSON& json,
                    bool& legacy, bool& lossless) {
    lossless = true;
    legacy = !HasPrefix(payload, DATABASE_PAYLOAD_PREFIX);
    if (!legacy) {
        std::string members = payload.substr(sizeof(DATABASE_PAYLOAD_PREFIX) - 1);
        bool valid = json.parseEscaped(members) && json["version"] == "3.0";
        SecureMemory::Cleanse(members);
        for (const auto& [key, value] : json.data) {
            SimpleJSON record;
            valid = valid && (!IsUserKey(key) || record.parseEscaped(value));
            CleanseJson(record);
        }
        if (!valid) {
            CleanseJson(json);
        }
        return valid;
    }

    if (!json.parseFromString(payload)) {
        return false;
    }
    std::string canonical = json.toJsonString();
    lossless = canonical == payload;
    SecureMemory::Cleanse(canonical);
    for (auto& [key, value] : json.data) {
        if (!IsUserKey(key)) {
            continue;
        }
        SimpleJSON record;
        const bool parsed = record.parseFromString(value);
        std::string recordText = record.toJsonString();
        lossless = lossless && parsed && recordText == value;
        SecureMemory::Cleanse(recordText);
        SecureMemory::Cleanse(value);
        value = record.toEscapedString();
        CleanseJson(record);
    }
    json["version"] = "3.0";
    json["algorithm"] = "scrypt/AES-256-GCM";
    return true;
}

} // namespace

EncryptedDatabase::EncryptedDatabase(const std::string& database_path, const std::string& master_password)
    : database_path_(database_path), is_loaded_(false), is_modified_(false) {
    master_password_.assign(master_password);
}

EncryptedDatabase::~EncryptedDatabase() {
    CleanseJson(database_json_);
    master_password_.clear();
}

bool EncryptedDatabase::initialize() {
    if (master_password_.empty()) {
        std::cerr << "[X] Database master password cannot be empty" << std::endl;
        return false;
    }

    const bool databaseExists = std::filesystem::exists(database_path_);
    if (databaseExists) {
        if (!loadDatabase()) {
            std::cerr << "[X] Existing database could not be authenticated; it was not modified"
                      << std::endl;
            return false;
        }

        if (is_modified_ && !saveDatabase()) {
            std::cerr << "[X] Failed to migrate legacy database" << std::endl;
            return false;
        }
        if (needs_migration_ && !migrateDatabase()) {
            // The authenticated older file is intact and stays usable; the
            // next save or the next login retries the migration.
            std::cerr << "[!] Database opened, but its migration failed"
                      << std::endl;
        }
    } else {
        std::cout << "[NEW] Creating encrypted database..." << std::endl;
        database_json_.data["version"] = "3.0";
        database_json_.data["created_at"] = std::to_string(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
        database_json_.data["algorithm"] = "scrypt/AES-256-GCM";
        is_loaded_ = true;
        is_modified_ = true;

        if (!saveDatabase()) {
            std::cerr << "[X] Failed to save new database" << std::endl;
            return false;
        }
    }

    std::cout << "[OK] Encrypted Database initialized successfully!" << std::endl;
    return true;
}

bool EncryptedDatabase::isStorableField(const std::string& value) {
    return std::none_of(value.begin(), value.end(), [](unsigned char c) {
        return c < 0x20 || c == 0x7f;
    });
}

bool EncryptedDatabase::addUser(const UserRecord& record) {
    if (!is_loaded_) {
        std::cerr << "[X] Database not loaded" << std::endl;
        return false;
    }
    if (record.username.empty() || !isStorableField(record.username) ||
        !isStorableField(record.email) || !isStorableField(record.website)) {
        std::cerr << "[X] Record contains an empty username or unsupported characters" << std::endl;
        return false;
    }
    
    std::cout << "[USER] Adding user: " << record.username << std::endl;
    
    // Check if user already exists
    std::string user_key = "user_" + record.username;
    if (database_json_.isMember(user_key)) {
        std::cerr << "[X] User already exists: " << record.username << std::endl;
        return false;
    }
    
    SimpleJSON user_data = record.toJson();
    const bool previousModifiedState = is_modified_;

    // Add to database
    database_json_.data[user_key] = user_data.toEscapedString();
    CleanseJson(user_data);
    
    is_modified_ = true;
    
    // Save database
    if (!saveDatabase()) {
        database_json_.data.erase(user_key);
        is_modified_ = previousModifiedState;
        std::cerr << "[X] Failed to save database after adding user" << std::endl;
        return false;
    }
    
    std::cout << "[OK] User added successfully: " << record.username << std::endl;
    return true;
}

bool EncryptedDatabase::getUser(const std::string& username, UserRecord& record) {
    if (!is_loaded_) {
        std::cerr << "[X] Database not loaded" << std::endl;
        return false;
    }
    
    std::string user_key = "user_" + username;
    if (!database_json_.isMember(user_key)) {
        return false;
    }
    
    SimpleJSON user_data;
    if (!user_data.parseEscaped(database_json_.data.at(user_key))) {
        return false;
    }
    
    SecureMemory::Cleanse(record.password);
    record = UserRecord::fromJson(user_data);
    CleanseJson(user_data);
    
    return true;
}

bool EncryptedDatabase::verifyCredentials(const std::string& username, const std::string& password) {
    UserRecord record;
    if (!getUser(username, record)) {
        return false;
    }
    
    if (record.hasRecoverablePassword()) {
        return password.size() == record.password.size() &&
               CRYPTO_memcmp(password.data(), record.password.data(), password.size()) == 0;
    }
    if (record.encrypted_password.empty()) {
        return false;
    }

    // Hash the provided password with the stored salt
    std::string computed_hash;
    if (!hashPassword(password, record.salt, computed_hash)) {
        return false;
    }
    
    const bool matches = computed_hash.size() == record.encrypted_password.size() &&
        CRYPTO_memcmp(computed_hash.data(), record.encrypted_password.data(),
                      computed_hash.size()) == 0;
    SecureMemory::Cleanse(computed_hash);
    return matches;
}

bool EncryptedDatabase::loadDatabase() {
    std::error_code sizeError;
    const uintmax_t rawSize = std::filesystem::file_size(database_path_, sizeError);
    if (sizeError || rawSize == 0 || rawSize > MAX_DATABASE_FILE_SIZE ||
        rawSize > static_cast<uintmax_t>(std::numeric_limits<size_t>::max()) ||
        rawSize > static_cast<uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
        std::cerr << "[X] Database file size is invalid" << std::endl;
        return false;
    }

    std::ifstream file(database_path_, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    std::vector<uint8_t> fileContent(static_cast<size_t>(rawSize));
    file.read(reinterpret_cast<char*>(fileContent.data()),
              static_cast<std::streamsize>(fileContent.size()));
    if (!file || file.gcount() != static_cast<std::streamsize>(fileContent.size())) {
        return false;
    }
    file.close();

    std::string jsonData;
    needs_migration_ = HasMagic(fileContent, DATABASE_V2);
    if (needs_migration_ || HasMagic(fileContent, DATABASE_V3)) {
        if (!DecryptDatabasePayload(master_password_.get(), fileContent, jsonData)) {
            std::cerr << "[X] Database authentication failed: wrong password or modified data"
                      << std::endl;
            return false;
        }
        is_modified_ = false;
    } else {
        const size_t legacyHeaderSize = sizeof(LEGACY_DATABASE_HEADER) - 1;
        if (fileContent.size() <= legacyHeaderSize ||
            !std::equal(std::begin(LEGACY_DATABASE_HEADER),
                        std::end(LEGACY_DATABASE_HEADER) - 1, fileContent.begin())) {
            std::cerr << "[X] Unknown database format" << std::endl;
            return false;
        }

        jsonData.assign(reinterpret_cast<const char*>(fileContent.data() + legacyHeaderSize),
                        fileContent.size() - legacyHeaderSize);
        is_modified_ = true;
        std::cout << "[MIGRATE] Loaded legacy plaintext database; converting to PQCDB003"
                  << std::endl;
    }

    bool legacyPayload = false;
    bool lossless = true;
    const bool decoded = DecodeDatabase(jsonData, database_json_, legacyPayload, lossless);
    SecureMemory::Cleanse(jsonData);
    if (!decoded) {
        std::cerr << "[X] Decrypted database payload is invalid" << std::endl;
        return false;
    }
    if (legacyPayload && !is_modified_) {
        needs_migration_ = true;
        // An older unescaped character hid some records. Rewriting the file would
        // lose them for good, so keep the encrypted original next to it.
        const std::string recoveryPath = database_path_ + ".recovery";
        if (!lossless && !std::filesystem::exists(recoveryPath)) {
            if (!AtomicFile::Write(recoveryPath, fileContent)) {
                CleanseJson(database_json_);
                std::cerr << "[X] Damaged database could not be preserved; not opening it"
                          << std::endl;
                return false;
            }
            std::cerr << "[!] Database contains damaged records; the original file was kept as "
                      << recoveryPath << std::endl;
        }
    }

    std::cout << "[OK] Database loaded successfully" << std::endl;
    is_loaded_ = true;
    return true;
}

bool EncryptedDatabase::saveDatabase() {
    if (!is_loaded_ || !is_modified_) {
        return true;
    }
    
    std::string jsonData = EncodeDatabase(database_json_);
    std::vector<uint8_t> encryptedData;
    if (!EncryptDatabasePayload(master_password_.get(), jsonData, encryptedData)) {
        OPENSSL_cleanse(jsonData.data(), jsonData.size());
        std::cerr << "[X] Failed to encrypt database" << std::endl;
        return false;
    }
    OPENSSL_cleanse(jsonData.data(), jsonData.size());

    if (!AtomicFile::Write(database_path_, encryptedData)) {
        std::cerr << "[X] Failed to atomically write encrypted database" << std::endl;
        return false;
    }

    is_modified_ = false;
    needs_migration_ = false;
    std::cout << "[OK] Database saved as PQCDB003 (scrypt + AES-256-GCM)" << std::endl;
    return true;
}

bool EncryptedDatabase::migrateDatabase() {
    std::vector<uint8_t> replacement;
    if (!prepareMasterPasswordChange(master_password_.get(), master_password_.get(),
                                     replacement) ||
        !AtomicFile::Write(database_path_, replacement)) {
        return false;
    }
    needs_migration_ = false;
    std::cout << "[MIGRATE] Database re-encrypted as PQCDB003" << std::endl;
    return true;
}

bool EncryptedDatabase::hashPassword(const std::string& password, const std::string& salt, std::string& hash) {
    // Kept for compatibility with existing credential records.
    std::string input = password + salt;
    std::array<uint8_t, 32> hashBuffer{};
    unsigned int hashLength = 0;
    if (EVP_Digest(input.data(), input.size(), hashBuffer.data(), &hashLength,
                   EVP_sha256(), nullptr) != 1 || hashLength != hashBuffer.size()) {
        OPENSSL_cleanse(input.data(), input.size());
        OPENSSL_cleanse(hashBuffer.data(), hashBuffer.size());
        return false;
    }
    OPENSSL_cleanse(input.data(), input.size());
    
    std::stringstream ss;
    for (uint8_t byte : hashBuffer) {
        ss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
    }
    hash = ss.str();
    OPENSSL_cleanse(hashBuffer.data(), hashBuffer.size());
    
    return true;
}

bool EncryptedDatabase::generateSalt(std::string& salt) {
    uint8_t salt_buffer[32];
    if (RAND_bytes(salt_buffer, sizeof(salt_buffer)) != 1) {
        OPENSSL_cleanse(salt_buffer, sizeof(salt_buffer));
        return false;
    }
    
    std::stringstream ss;
    for (int i = 0; i < 32; i++) {
        ss << std::hex << std::setw(2) << std::setfill('0') << (int)salt_buffer[i];
    }
    salt = ss.str();
    OPENSSL_cleanse(salt_buffer, sizeof(salt_buffer));
    
    return true;
}

bool EncryptedDatabase::generateRecoveryKey(std::string& recovery_key) {
    std::array<uint8_t, 32> randomBytes{};
    if (RAND_bytes(randomBytes.data(), static_cast<int>(randomBytes.size())) != 1) {
        SecureMemory::Cleanse(randomBytes.data(), randomBytes.size());
        return false;
    }

    static constexpr char HEX[] = "0123456789abcdef";
    recovery_key.assign("PQC-RK1-");
    recovery_key.reserve(72);
    for (const uint8_t value : randomBytes) {
        recovery_key.push_back(HEX[value >> 4U]);
        recovery_key.push_back(HEX[value & 0x0fU]);
    }
    SecureMemory::Cleanse(randomBytes.data(), randomBytes.size());
    return recovery_key.size() == 72;
}

std::vector<std::string> EncryptedDatabase::getAllUsernames() {
    std::vector<std::string> usernames;
    
    if (!is_loaded_) {
        return usernames;
    }
    
    // Get all user keys
    for (const auto& member : database_json_.getMemberNames()) {
        if (member.substr(0, 5) == "user_") {
            usernames.push_back(member.substr(5));
        }
    }
    
    return usernames;
}

std::map<std::string, std::string> EncryptedDatabase::getStatistics() {
    std::map<std::string, std::string> stats;
    
    std::size_t total = 0;
    std::size_t recoverable = 0;
    for (const auto& username : getAllUsernames()) {
        UserRecord record;
        if (getUser(username, record)) {
            ++total;
            recoverable += record.hasRecoverablePassword() ? 1 : 0;
        }
    }
    stats["Total Users"] = std::to_string(total);
    stats["Recoverable Passwords"] = std::to_string(recoverable);
    stats["Verify Only"] = std::to_string(total - recoverable);
    stats["Database Path"] = database_path_;
    stats["Encryption Algorithm"] = "scrypt/AES-256-GCM";
    stats["Status"] = is_loaded_ ? "Loaded" : "Not Loaded";
    stats["Modified"] = is_modified_ ? "Yes" : "No";
    
    return stats;
}

bool EncryptedDatabase::updateUser(const std::string& username, const UserRecord& record) {
    if (!is_loaded_) {
        std::cerr << "[X] Database not loaded" << std::endl;
        return false;
    }
    
    std::string user_key = "user_" + username;
    if (!database_json_.isMember(user_key)) {
        std::cerr << "[X] User not found: " << username << std::endl;
        return false;
    }
    
    if (record.username.empty() || !isStorableField(record.username) ||
        !isStorableField(record.email) || !isStorableField(record.website)) {
        std::cerr << "[X] Record contains an empty username or unsupported characters" << std::endl;
        return false;
    }

    const std::string new_key = "user_" + record.username;
    const bool renamed = new_key != user_key;
    if (renamed && database_json_.isMember(new_key)) {
        std::cerr << "[X] User already exists: " << record.username << std::endl;
        return false;
    }

    const std::string previousRecord = database_json_.data[user_key];
    const bool previousModifiedState = is_modified_;

    // Update user record
    SimpleJSON user_data = record.toJson();
    if (renamed) {
        database_json_.data.erase(user_key);
    }
    database_json_.data[new_key] = user_data.toEscapedString();
    CleanseJson(user_data);
    
    is_modified_ = true;
    
    // Save database
    if (!saveDatabase()) {
        if (renamed) {
            database_json_.data.erase(new_key);
        }
        database_json_.data[user_key] = previousRecord;
        is_modified_ = previousModifiedState;
        std::cerr << "[X] Failed to save database after updating user" << std::endl;
        return false;
    }
    
    std::cout << "[OK] User updated successfully: " << record.username << std::endl;
    return true;
}

bool EncryptedDatabase::deleteUser(const std::string& username) {
    if (!is_loaded_) {
        std::cerr << "[X] Database not loaded" << std::endl;
        return false;
    }
    
    std::string user_key = "user_" + username;
    if (!database_json_.isMember(user_key)) {
        std::cerr << "[X] User not found: " << username << std::endl;
        return false;
    }
    
    const bool previousModifiedState = is_modified_;
    auto removedRecord = database_json_.data.extract(user_key);
    
    is_modified_ = true;
    
    // Save database
    if (!saveDatabase()) {
        database_json_.data.insert(std::move(removedRecord));
        is_modified_ = previousModifiedState;
        std::cerr << "[X] Failed to save database after deleting user" << std::endl;
        return false;
    }
    
    std::cout << "[OK] User deleted successfully: " << username << std::endl;
    return true;
}

bool EncryptedDatabase::exportBackup(const std::string& backup_path, const std::string& backup_password) {
    if (!is_loaded_ || backup_path.empty() || backup_password.empty()) {
        return false;
    }

    std::error_code pathError;
    const auto databaseAbsolute =
        std::filesystem::absolute(database_path_, pathError).lexically_normal();
    if (pathError) {
        return false;
    }
    const auto backupAbsolute =
        std::filesystem::absolute(backup_path, pathError).lexically_normal();
    if (pathError || databaseAbsolute == backupAbsolute) {
        std::cerr << "[X] Backup path must differ from the live database path" << std::endl;
        return false;
    }

    SimpleJSON envelope;
    envelope["backup_version"] = "2";
    envelope["created_at"] = std::to_string(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    std::string databasePayload = EncodeDatabase(database_json_);
    envelope["database_payload"] = databasePayload;

    std::string envelopeMembers = envelope.toEscapedString();
    std::string plaintext = BACKUP_PAYLOAD_PREFIX + envelopeMembers;
    SecureMemory::Cleanse(envelopeMembers);
    SecureMemory::Cleanse(databasePayload);
    std::vector<uint8_t> encryptedBackup;
    std::string verifiedPlaintext;
    const bool prepared = EncryptBackupPayload(backup_password, plaintext, encryptedBackup) &&
                          DecryptBackupPayload(backup_password, encryptedBackup,
                                               verifiedPlaintext) &&
                          verifiedPlaintext == plaintext;
    SecureMemory::Cleanse(plaintext);
    SecureMemory::Cleanse(verifiedPlaintext);
    CleanseJson(envelope);
    if (!prepared || !AtomicFile::Write(backupAbsolute, encryptedBackup)) {
        std::cerr << "[X] Failed to create authenticated backup" << std::endl;
        return false;
    }

    std::cout << "[OK] Database backup exported as PQCBKP02: " << backupAbsolute
              << std::endl;
    return true;
}

bool EncryptedDatabase::importBackup(const std::string& backup_path, const std::string& backup_password) {
    if (!is_loaded_ || backup_path.empty() || backup_password.empty()) {
        return false;
    }

    std::error_code pathError;
    const auto databaseAbsolute =
        std::filesystem::absolute(database_path_, pathError).lexically_normal();
    if (pathError) {
        return false;
    }
    const auto backupAbsolute =
        std::filesystem::absolute(backup_path, pathError).lexically_normal();
    if (pathError || databaseAbsolute == backupAbsolute) {
        return false;
    }

    std::vector<uint8_t> encryptedBackup;
    std::string envelopeText;
    if (!ReadBackupFile(backupAbsolute, encryptedBackup) ||
        !DecryptBackupPayload(backup_password, encryptedBackup, envelopeText)) {
        SecureMemory::Cleanse(envelopeText);
        std::cerr << "[X] Backup authentication failed" << std::endl;
        return false;
    }

    SimpleJSON envelope;
    bool envelopeValid = false;
    if (HasPrefix(envelopeText, BACKUP_PAYLOAD_PREFIX)) {
        std::string members = envelopeText.substr(sizeof(BACKUP_PAYLOAD_PREFIX) - 1);
        envelopeValid = envelope.parseEscaped(members) && envelope["backup_version"] == "2";
        SecureMemory::Cleanse(members);
    } else {
        // Original unescaped envelope.
        envelopeValid = envelope.parseFromString(envelopeText) &&
                        envelope["backup_version"] == "1";
        std::string canonicalEnvelope = envelope.toJsonString();
        envelopeValid = envelopeValid && canonicalEnvelope == envelopeText;
        SecureMemory::Cleanse(canonicalEnvelope);
    }
    SecureMemory::Cleanse(envelopeText);
    std::string databasePayload = envelope["database_payload"];
    envelopeValid = envelopeValid && envelope.data.size() == 3 &&
                    !envelope["created_at"].empty() && !databasePayload.empty();
    CleanseJson(envelope);

    SimpleJSON importedDatabase;
    bool legacyPayload = false;
    bool lossless = true;
    if (!envelopeValid ||
        !DecodeDatabase(databasePayload, importedDatabase, legacyPayload, lossless) ||
        !lossless || !ValidateDatabaseJson(importedDatabase)) {
        SecureMemory::Cleanse(databasePayload);
        CleanseJson(importedDatabase);
        std::cerr << "[X] Authenticated backup contains an invalid database" << std::endl;
        return false;
    }

    // Re-encrypt under the current session master password and verify the exact
    // replacement before touching either disk or the current in-memory state.
    SecureMemory::Cleanse(databasePayload);
    databasePayload = EncodeDatabase(importedDatabase);
    std::vector<uint8_t> replacement;
    std::string verifiedPayload;
    const bool replacementValid =
        EncryptDatabasePayload(master_password_.get(), databasePayload, replacement) &&
        DecryptDatabasePayload(master_password_.get(), replacement, verifiedPayload) &&
        verifiedPayload == databasePayload;
    SecureMemory::Cleanse(databasePayload);
    SecureMemory::Cleanse(verifiedPayload);
    if (!replacementValid || !AtomicFile::Write(databaseAbsolute, replacement)) {
        CleanseJson(importedDatabase);
        std::cerr << "[X] Backup was valid, but database replacement failed" << std::endl;
        return false;
    }

    CleanseJson(database_json_);
    database_json_.data.swap(importedDatabase.data);
    CleanseJson(importedDatabase);
    is_modified_ = false;
    std::cout << "[OK] Database restored from authenticated backup" << std::endl;
    return true;
}

bool EncryptedDatabase::changePassword(const std::string& username, const std::string& old_password, const std::string& new_password) {
    // Verify old password first
    if (!verifyCredentials(username, old_password)) {
        return false;
    }
    
    // Get user record
    UserRecord record;
    if (!getUser(username, record)) {
        return false;
    }
    
    SecureMemory::Cleanse(record.password);
    record.password = new_password;
    record.salt.clear();
    record.encrypted_password.clear();
    
    // Save updated record
    return updateUser(username, record);
}

bool EncryptedDatabase::changeMasterPassword(const std::string& old_password,
                                             const std::string& new_password) {
    std::vector<uint8_t> replacement;
    if (!prepareMasterPasswordChange(old_password, new_password, replacement)) {
        return false;
    }

    if (!AtomicFile::Write(database_path_, replacement)) {
        return false;
    }
    return completeMasterPasswordChange(new_password);
}

bool EncryptedDatabase::prepareMasterPasswordChange(const std::string& old_password,
                                                    const std::string& new_password,
                                                    std::vector<uint8_t>& replacement) const {
    if (!is_loaded_ || new_password.empty() ||
        old_password.size() != master_password_.size() ||
        CRYPTO_memcmp(old_password.data(), master_password_.get().data(),
                      master_password_.size()) != 0) {
        return false;
    }

    std::string plaintext = EncodeDatabase(database_json_);
    std::string verifiedPlaintext;
    if (!EncryptDatabasePayload(new_password, plaintext, replacement) ||
        !DecryptDatabasePayload(new_password, replacement, verifiedPlaintext) ||
        verifiedPlaintext != plaintext) {
        SecureMemory::Cleanse(plaintext);
        SecureMemory::Cleanse(verifiedPlaintext);
        return false;
    }
    SecureMemory::Cleanse(plaintext);
    SecureMemory::Cleanse(verifiedPlaintext);
    return true;
}

bool EncryptedDatabase::completeMasterPasswordChange(const std::string& new_password) {
    if (!is_loaded_ || new_password.empty() || !master_password_.assign(new_password)) {
        return false;
    }
    is_modified_ = false;
    return true;
}

// UserRecord methods
SimpleJSON EncryptedDatabase::UserRecord::toJson() const {
    SimpleJSON json;
    json["username"] = username;
    json["email"] = email;
    json["website"] = website;
    if (!password.empty()) {
        json["password"] = password;
    }
    json["encrypted_password"] = encrypted_password;
    json["salt"] = salt;
    json["created_at"] = created_at;
    json["last_login"] = last_login;
    return json;
}

EncryptedDatabase::UserRecord EncryptedDatabase::UserRecord::fromJson(const SimpleJSON& json) {
    UserRecord record;
    record.username = json["username"];
    record.email = json["email"];
    record.website = json.isMember("website") ? json["website"] : "";
    record.password = json["password"];
    record.encrypted_password = json["encrypted_password"];
    record.salt = json["salt"];
    record.created_at = json["created_at"];
    record.last_login = json["last_login"];
    return record;
}
