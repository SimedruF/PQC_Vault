#include "EncryptedDatabase.h"
#include "AtomicFile.h"
#include "FormatValidation.h"
#include "KdfParams.h"
#include "ScryptKdf.h"
#include "WebOrigin.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <sstream>
#include <tuple>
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
constexpr ContainerFormat DATABASE_V4 = {
    {'P', 'Q', 'C', 'D', 'B', '0', '0', '4'}, 4, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat DATABASE_V5 = {
    {'P', 'Q', 'C', 'D', 'B', '0', '0', '5'}, 5, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat DATABASE_V6 = {
    {'P', 'Q', 'C', 'D', 'B', '0', '0', '6'}, 6, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat BACKUP_V1 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '1'}, 1, KdfParams::SCRYPT_LEGACY};
constexpr ContainerFormat BACKUP_V2 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '2'}, 2, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat BACKUP_V3 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '3'}, 3, KdfParams::SCRYPT_CURRENT};
constexpr ContainerFormat BACKUP_V4 = {
    {'P', 'Q', 'C', 'B', 'K', 'P', '0', '4'}, 4, KdfParams::SCRYPT_CURRENT};
// Content prefixes. Every container version holds only its own content version, except
// that PQCDB003 and PQCBKP02 may also hold the original unescaped text, which starts
// directly with '{'. Backups never hold approved browsers: PQCBKP03 holds content 4.0
// and PQCBKP04 holds content 6.0 without them.
struct ContentFormat {
    const char* prefix;
    const char* version;
    bool browsers;
    bool cards;
};
constexpr ContentFormat CONTENT_V4 = {"PQCDBJSON4\n", "4.0", false, false};
constexpr ContentFormat CONTENT_V5 = {"PQCDBJSON5\n", "5.0", true, false};
constexpr ContentFormat CONTENT_V6 = {"PQCDBJSON6\n", "6.0", true, true};
constexpr ContentFormat CONTENT_V6_BACKUP = {"PQCDBJSON6\n", "6.0", false, true};
constexpr char CONTENT_V3_PREFIX[] = "PQCDBJSON3\n";
constexpr char BACKUP_V4_PREFIX[] = "PQCBKJSON4\n";
constexpr char BACKUP_V3_PREFIX[] = "PQCBKJSON3\n";
constexpr char BACKUP_V2_PREFIX[] = "PQCBKJSON2\n";
constexpr char CONTENT_ALGORITHM[] = "scrypt/AES-256-GCM";
constexpr char ENTRY_KEY_PREFIX[] = "entry_";
constexpr char BROWSER_KEY_PREFIX[] = "browser_";
constexpr char CARD_KEY_PREFIX[] = "card_";
constexpr size_t MAX_BROWSER_NAME = 64;
constexpr size_t RECORD_ID_BYTES = 16;
constexpr size_t MAX_ORIGINS = 50;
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
    return EncryptAuthenticatedPayload(DATABASE_V6, password, plaintext, output);
}

bool DecryptDatabasePayload(const std::string& password,
                            const std::vector<uint8_t>& input,
                            std::string& plaintext) {
    return FormatValidation::ValidateDatabaseFile(input.data(), input.size()) &&
           DecryptAuthenticatedPayload(HasMagic(input, DATABASE_V2)   ? DATABASE_V2
                                       : HasMagic(input, DATABASE_V3) ? DATABASE_V3
                                       : HasMagic(input, DATABASE_V4) ? DATABASE_V4
                                       : HasMagic(input, DATABASE_V5) ? DATABASE_V5
                                                                      : DATABASE_V6,
                                       password, input, plaintext);
}

bool EncryptBackupPayload(const std::string& password,
                          const std::string& plaintext,
                          std::vector<uint8_t>& output) {
    return EncryptAuthenticatedPayload(BACKUP_V4, password, plaintext, output);
}

bool DecryptBackupPayload(const std::string& password,
                          const std::vector<uint8_t>& input,
                          std::string& plaintext) {
    return FormatValidation::ValidateBackupFile(input.data(), input.size()) &&
           DecryptAuthenticatedPayload(HasMagic(input, BACKUP_V1)   ? BACKUP_V1
                                       : HasMagic(input, BACKUP_V2) ? BACKUP_V2
                                       : HasMagic(input, BACKUP_V3) ? BACKUP_V3
                                                                    : BACKUP_V4,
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

bool HasPrefix(const std::string& text, const char* prefix) {
    return text.rfind(prefix, 0) == 0;
}

bool IsHeaderKey(const std::string& key) {
    return key == "version" || key == "created_at" || key == "algorithm";
}

bool IsHex(const std::string& text, size_t bytes) {
    return text.size() == bytes * 2 &&
           text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool IsRecordId(const std::string& id) {
    return IsHex(id, RECORD_ID_BYTES);
}

std::string EntryKey(const std::string& id) {
    return ENTRY_KEY_PREFIX + id;
}

std::string ToHex(const uint8_t* data, size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        text += digits[data[i] >> 4U];
        text += digits[data[i] & 0x0fU];
    }
    return text;
}

bool GenerateRecordId(std::string& id) {
    std::array<uint8_t, RECORD_ID_BYTES> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        return false;
    }
    id = ToHex(bytes.data(), bytes.size());
    return true;
}

// Origins never contain a line break, so one field holds the whole list.
std::string JoinOrigins(const std::vector<std::string>& origins) {
    std::string text;
    for (const auto& origin : origins) {
        text += (text.empty() ? "" : "\n") + origin;
    }
    return text;
}

std::vector<std::string> SplitOrigins(const std::string& text) {
    std::vector<std::string> origins;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        origins.push_back(line);
    }
    return origins;
}

// The returned text holds the password; the caller cleanses it.
std::string EncodeEntry(const EncryptedDatabase::Entry& entry) {
    SimpleJSON json;
    json["title"] = entry.title;
    json["username"] = entry.username;
    json["email"] = entry.email;
    json["origins"] = JoinOrigins(entry.origins);
    json["unconfirmed_address"] = entry.unconfirmed_address;
    json["notes"] = entry.notes;
    json["password"] = entry.password;
    json["encrypted_password"] = entry.encrypted_password;
    json["salt"] = entry.salt;
    json["created_at"] = entry.created_at;
    json["last_used"] = entry.last_used;
    std::string text = json.toEscapedString();
    CleanseJson(json);
    return text;
}

bool DecodeEntry(const std::string& id, const std::string& text,
                 EncryptedDatabase::Entry& entry) {
    constexpr const char* fields[] = {
        "title", "username", "email", "origins", "unconfirmed_address", "notes",
        "password", "encrypted_password", "salt", "created_at", "last_used"};
    SimpleJSON json;
    const bool valid = IsRecordId(id) && json.parseEscaped(text) &&
        json.data.size() == std::size(fields) &&
        std::all_of(std::begin(fields), std::end(fields),
                    [&json](const char* field) { return json.isMember(field); });
    if (valid) {
        SecureMemory::Cleanse(entry.password);
        entry.id = id;
        entry.title = json["title"];
        entry.username = json["username"];
        entry.email = json["email"];
        entry.origins = SplitOrigins(json["origins"]);
        entry.unconfirmed_address = json["unconfirmed_address"];
        entry.notes = json["notes"];
        entry.password = json["password"];
        entry.encrypted_password = json["encrypted_password"];
        entry.salt = json["salt"];
        entry.created_at = json["created_at"];
        entry.last_used = json["last_used"];
    }
    CleanseJson(json);
    return valid;
}

bool IsValidBrowser(const EncryptedDatabase::Browser& browser) {
    return IsRecordId(browser.id) && !browser.name.empty() &&
           browser.name.size() <= MAX_BROWSER_NAME &&
           EncryptedDatabase::isStorableField(browser.name) &&
           IsHex(browser.token_hash, 32) && !browser.created_at.empty() &&
           browser.created_at.size() <= 20 &&
           browser.created_at.find_first_not_of("0123456789") == std::string::npos;
}

std::string EncodeBrowser(const EncryptedDatabase::Browser& browser) {
    SimpleJSON json;
    json["name"] = browser.name;
    json["token_hash"] = browser.token_hash;
    json["created_at"] = browser.created_at;
    return json.toEscapedString();
}

bool DecodeBrowser(const std::string& id, const std::string& text,
                   EncryptedDatabase::Browser& browser) {
    SimpleJSON json;
    if (!json.parseEscaped(text) || json.data.size() != 3) {
        return false;
    }
    // A missing field reads as empty, which is not valid.
    browser = {id, json["name"], json["token_hash"], json["created_at"]};
    return IsValidBrowser(browser);
}

// The checks that hold for every stored card. The check digit is verified only when a
// card is entered, so that a later change of that rule cannot lock the database.
bool IsValidCard(const EncryptedDatabase::Card& card) {
    using Database = EncryptedDatabase;
    const auto digits = [](const std::string& text, size_t least, size_t most) {
        return text.size() >= least && text.size() <= most &&
               text.find_first_not_of("0123456789") == std::string::npos;
    };
    return IsRecordId(card.id) && !card.label.empty() && Database::isStorableField(card.label) &&
           Database::isStorableField(card.holder) && Database::isStorableText(card.notes) &&
           digits(card.number, 12, 19) && digits(card.exp_month, 2, 2) &&
           card.exp_month >= "01" && card.exp_month <= "12" && digits(card.exp_year, 4, 4) &&
           card.exp_year.compare(0, 2, "20") == 0 && digits(card.created_at, 1, 20);
}

// The returned text holds the card number; the caller cleanses it.
std::string EncodeCard(const EncryptedDatabase::Card& card) {
    SimpleJSON json;
    json["label"] = card.label;
    json["holder"] = card.holder;
    json["number"] = card.number;
    json["exp_month"] = card.exp_month;
    json["exp_year"] = card.exp_year;
    json["notes"] = card.notes;
    json["created_at"] = card.created_at;
    std::string text = json.toEscapedString();
    CleanseJson(json);
    return text;
}

bool DecodeCard(const std::string& id, const std::string& text, EncryptedDatabase::Card& card) {
    constexpr const char* fields[] = {"label", "holder", "number", "exp_month", "exp_year",
                                      "notes", "created_at"};
    SimpleJSON json;
    bool valid = json.parseEscaped(text) && json.data.size() == std::size(fields) &&
        std::all_of(std::begin(fields), std::end(fields),
                    [&json](const char* field) { return json.isMember(field); });
    if (valid) {
        SecureMemory::Cleanse(card.number);
        card.id = id;
        card.label = json["label"];
        card.holder = json["holder"];
        card.number = json["number"];
        card.exp_month = json["exp_month"];
        card.exp_year = json["exp_year"];
        card.notes = json["notes"];
        card.created_at = json["created_at"];
        valid = IsValidCard(card);
    }
    CleanseJson(json);
    return valid;
}

// Luhn checksum, which finds a mistyped digit.
bool HasValidCheckDigit(const std::string& number) {
    int sum = 0;
    bool twice = false;
    for (auto digit = number.rbegin(); digit != number.rend(); ++digit, twice = !twice) {
        const int value = (*digit - '0') * (twice ? 2 : 1);
        sum += value > 9 ? value - 9 : value;
    }
    return sum % 10 == 0;
}

std::string EncodeDatabase(const SimpleJSON& json) {
    std::string members = json.toEscapedString();
    std::string payload = CONTENT_V6.prefix + members;
    SecureMemory::Cleanse(members);
    return payload;
}

// Content for backups: everything except the approved browsers.
std::string EncodeBackupContent(const SimpleJSON& json) {
    SimpleJSON content;
    for (const auto& [key, value] : json.data) {
        if (!HasPrefix(key, BROWSER_KEY_PREFIX)) {
            content.data[key] = value;
        }
    }
    std::string members = content.toEscapedString();
    std::string payload = CONTENT_V6_BACKUP.prefix + members;
    SecureMemory::Cleanse(members);
    CleanseJson(content);
    return payload;
}

// Strict reader for content versions 4.0 to 6.0, which differ only by the kinds of
// records that they may hold. Addresses are not normalized again: a later change of the address rules
// must not lock the user out of the database.
bool DecodeDatabase(const std::string& payload, const ContentFormat& format,
                    SimpleJSON& json) {
    if (!HasPrefix(payload, format.prefix)) {
        return false;
    }
    std::string members = payload.substr(std::char_traits<char>::length(format.prefix));
    bool valid = json.parseEscaped(members) &&
                 json["version"] == format.version &&
                 json["algorithm"] == CONTENT_ALGORITHM && !json["created_at"].empty();
    SecureMemory::Cleanse(members);
    size_t browsers = 0;
    size_t cards = 0;
    for (const auto& [key, value] : json.data) {
        if (!valid || IsHeaderKey(key)) {
            continue;
        }
        if (format.browsers && HasPrefix(key, BROWSER_KEY_PREFIX)) {
            EncryptedDatabase::Browser browser;
            valid = ++browsers <= EncryptedDatabase::MAX_BROWSERS &&
                    DecodeBrowser(key.substr(sizeof(BROWSER_KEY_PREFIX) - 1), value, browser);
        } else if (format.cards && HasPrefix(key, CARD_KEY_PREFIX)) {
            EncryptedDatabase::Card card;
            valid = ++cards <= EncryptedDatabase::MAX_CARDS &&
                    DecodeCard(key.substr(sizeof(CARD_KEY_PREFIX) - 1), value, card);
        } else {
            EncryptedDatabase::Entry entry;
            valid = HasPrefix(key, ENTRY_KEY_PREFIX) &&
                    DecodeEntry(key.substr(sizeof(ENTRY_KEY_PREFIX) - 1), value, entry);
        }
    }
    if (valid) {
        json["version"] = CONTENT_V6.version;
    } else {
        CleanseJson(json);
    }
    return valid;
}

// Converts a record of content version 1.0 to 3.0, which was keyed by username.
bool ConvertOlderRecord(const std::string& username, const SimpleJSON& record,
                        EncryptedDatabase::Entry& entry) {
    if (!GenerateRecordId(entry.id)) {
        return false;
    }
    entry.username = username;
    entry.email = record["email"];
    entry.password = record["password"];
    entry.encrypted_password = record["encrypted_password"];
    entry.salt = record["salt"];
    entry.created_at = record["created_at"];
    entry.last_used = record["last_login"];

    const std::string& website = record["website"];
    std::string origin;
    if (WebOrigin::Normalize(website, origin)) {
        entry.origins.push_back(origin);
        entry.title = WebOrigin::DisplayHost(origin);
        // Only the origin is used for matching; keep a longer address readable.
        if (website != origin && website != origin + "/" && website != entry.title) {
            entry.notes = "Website: " + website;
        }
    } else {
        entry.unconfirmed_address = website;
        entry.title = website.empty() ? username : website;
    }
    return true;
}

// Reads content versions 1.0 to 3.0 and converts them in memory. lossless is
// false when the older text holds anything that the result does not represent, for
// example because an unescaped character has damaged it.
bool DecodeOlderDatabase(const std::string& payload, SimpleJSON& json, bool& lossless) {
    SimpleJSON older;
    const bool escaped = HasPrefix(payload, CONTENT_V3_PREFIX);
    bool valid = false;
    lossless = true;
    if (escaped) {
        std::string members = payload.substr(sizeof(CONTENT_V3_PREFIX) - 1);
        valid = older.parseEscaped(members) && older["version"] == "3.0";
        SecureMemory::Cleanse(members);
    } else if (HasPrefix(payload, "{")) {
        valid = older.parseFromString(payload);
        std::string canonical = older.toJsonString();
        lossless = canonical == payload;
        SecureMemory::Cleanse(canonical);
    }

    for (const auto& [key, value] : older.data) {
        if (!valid || IsHeaderKey(key)) {
            continue;
        }
        if (!HasPrefix(key, "user_") || key.size() <= 5) {
            lossless = false;
            continue;
        }
        const std::string username = key.substr(5);
        SimpleJSON record;
        if (escaped) {
            valid = record.parseEscaped(value);
        } else {
            const bool parsed = record.parseFromString(value);
            std::string recordText = record.toJsonString();
            lossless = lossless && parsed && recordText == value;
            SecureMemory::Cleanse(recordText);
        }
        for (const auto& [field, content] : record.data) {
            const bool known = field == "username" ? content == username
                : field == "email" || field == "website" || field == "password" ||
                  field == "encrypted_password" || field == "salt" ||
                  field == "created_at" || field == "last_login";
            lossless = lossless && known;
        }
        EncryptedDatabase::Entry entry;
        valid = valid && ConvertOlderRecord(username, record, entry);
        if (valid) {
            json.data[EntryKey(entry.id)] = EncodeEntry(entry);
        }
        CleanseJson(record);
    }

    json["version"] = CONTENT_V6.version;
    json["algorithm"] = CONTENT_ALGORITHM;
    json["created_at"] = older["created_at"].empty() ? "0" : older["created_at"];
    CleanseJson(older);
    if (!valid) {
        CleanseJson(json);
    }
    return valid;
}

// Checks the fields and brings the addresses to their canonical form.
bool NormalizeEntry(EncryptedDatabase::Entry& entry) {
    using Database = EncryptedDatabase;
    if (!IsRecordId(entry.id) || entry.title.empty() || entry.username.empty() ||
        entry.origins.size() > MAX_ORIGINS || !Database::isStorableField(entry.title) ||
        !Database::isStorableField(entry.username) || !Database::isStorableField(entry.email) ||
        !Database::isStorableField(entry.unconfirmed_address) ||
        !Database::isStorableText(entry.notes)) {
        std::cerr << "[X] Entry has an empty or invalid field" << std::endl;
        return false;
    }
    std::vector<std::string> origins;
    for (const auto& address : entry.origins) {
        std::string origin;
        if (!WebOrigin::Normalize(address, origin)) {
            std::cerr << "[X] Entry has an invalid website address" << std::endl;
            return false;
        }
        if (std::find(origins.begin(), origins.end(), origin) == origins.end()) {
            origins.push_back(origin);
        }
    }
    entry.origins = std::move(origins);
    return true;
}

} // namespace

EncryptedDatabase::EncryptedDatabase(const std::string& database_path, const std::string& master_password)
    : database_path_(database_path), is_loaded_(false), is_modified_(false) {
    master_password_.assign(master_password);
}

EncryptedDatabase::~EncryptedDatabase() {
    lock();
}

void EncryptedDatabase::lock() noexcept {
    is_loaded_ = false;
    is_modified_ = false;
    needs_migration_ = false;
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
        database_json_.data["version"] = CONTENT_V6.version;
        database_json_.data["created_at"] = std::to_string(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
        database_json_.data["algorithm"] = CONTENT_ALGORITHM;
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

bool EncryptedDatabase::isStorableText(const std::string& value) {
    return std::none_of(value.begin(), value.end(), [](unsigned char c) {
        return (c < 0x20 && c != '\n' && c != '\t') || c == 0x7f;
    });
}

// Exchanges the changes with the stored records, so that a second call undoes the first.
bool EncryptedDatabase::saveRecords(Changes changes) {
    const auto exchange = [this, &changes] {
        for (auto& [key, value] : changes) {
            const auto stored = database_json_.data.find(key);
            if (stored == database_json_.data.end()) {
                if (value) {
                    database_json_.data[key].swap(*value);
                    value.reset();
                }
            } else if (value) {
                stored->second.swap(*value);
            } else {
                value.emplace().swap(stored->second);
                database_json_.data.erase(stored);
            }
        }
    };
    const bool previousModifiedState = is_modified_;
    exchange();
    is_modified_ = true;
    const bool saved = saveDatabase();
    if (!saved) {
        exchange();
        is_modified_ = previousModifiedState;
        std::cerr << "[X] Failed to save the change" << std::endl;
    }
    for (auto& [key, value] : changes) {
        if (value) {
            SecureMemory::Cleanse(*value);
        }
    }
    return saved;
}

bool EncryptedDatabase::saveEntries(std::vector<Entry>& entries) {
    if (!is_loaded_) {
        return false;
    }
    Changes changes;
    std::vector<std::string> ids;
    bool valid = true;
    for (const auto& entry : entries) {
        Entry normalized = entry;
        valid = entry.id.empty() ? GenerateRecordId(normalized.id)
                                 : database_json_.isMember(EntryKey(entry.id));
        valid = valid && NormalizeEntry(normalized) &&
                (!entry.id.empty() || !database_json_.isMember(EntryKey(normalized.id))) &&
                changes.emplace(EntryKey(normalized.id), EncodeEntry(normalized)).second;
        if (!valid) {
            break;
        }
        ids.push_back(normalized.id);
    }
    if (!valid) {
        for (auto& [key, value] : changes) {
            SecureMemory::Cleanse(*value);
        }
        return false;
    }
    if (!saveRecords(std::move(changes))) {
        return false;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        entries[i].id = ids[i];
    }
    return true;
}

bool EncryptedDatabase::addEntry(Entry& entry) {
    std::vector<Entry> added{entry};
    added[0].id.clear();
    if (!saveEntries(added)) {
        return false;
    }
    entry.id = added[0].id;
    return true;
}

bool EncryptedDatabase::getEntry(const std::string& id, Entry& entry) const {
    const auto stored = database_json_.data.find(EntryKey(id));
    return is_loaded_ && stored != database_json_.data.end() &&
           DecodeEntry(id, stored->second, entry);
}

bool EncryptedDatabase::updateEntry(const Entry& entry) {
    std::vector<Entry> updated{entry};
    return !entry.id.empty() && saveEntries(updated);
}

bool EncryptedDatabase::deleteEntry(const std::string& id) {
    return is_loaded_ && database_json_.isMember(EntryKey(id)) &&
           saveRecords({{EntryKey(id), std::nullopt}});
}

const char* EncryptedDatabase::normalizeCard(Card& card) {
    std::string digits;
    digits.reserve(card.number.size()); // No copies left behind by growing
    std::copy_if(card.number.begin(), card.number.end(), std::back_inserter(digits),
                 [](char c) { return c != ' ' && c != '-'; });
    SecureMemory::Cleanse(card.number);
    card.number = digits;
    SecureMemory::Cleanse(digits);

    if (card.label.empty()) {
        return "Card name cannot be empty";
    }
    if (!isStorableField(card.label) || !isStorableField(card.holder) ||
        !isStorableText(card.notes)) {
        return "Fields cannot contain control characters";
    }
    if (card.number.size() < 12 || card.number.size() > 19 ||
        card.number.find_first_not_of("0123456789") != std::string::npos) {
        return "The card number must have 12 to 19 digits";
    }
    if (!HasValidCheckDigit(card.number)) {
        return "The card number is not valid; check its digits";
    }
    Card complete = card; // The id and the date are not typed by the user
    complete.id.assign(RECORD_ID_BYTES * 2, '0');
    complete.created_at = "0";
    return IsValidCard(complete) ? nullptr : "The expiry date must be a month and a year";
}

std::vector<EncryptedDatabase::CardSummary> EncryptedDatabase::listCards() const {
    std::vector<CardSummary> cards;
    for (auto record = database_json_.data.lower_bound(CARD_KEY_PREFIX);
         is_loaded_ && record != database_json_.data.end() &&
         HasPrefix(record->first, CARD_KEY_PREFIX); ++record) {
        Card card;
        if (DecodeCard(record->first.substr(sizeof(CARD_KEY_PREFIX) - 1), record->second, card)) {
            cards.push_back({card.id, card.label, card.number.substr(card.number.size() - 4),
                             card.exp_month, card.exp_year});
        }
    }
    std::sort(cards.begin(), cards.end(), [](const auto& left, const auto& right) {
        return std::tie(left.label, left.id) < std::tie(right.label, right.id);
    });
    return cards;
}

bool EncryptedDatabase::addCard(Card& card) {
    Card added = card;
    if (!is_loaded_ || listCards().size() >= MAX_CARDS || normalizeCard(added) != nullptr ||
        !GenerateRecordId(added.id) || database_json_.isMember(CARD_KEY_PREFIX + added.id) ||
        !IsValidCard(added) ||
        !saveRecords({{CARD_KEY_PREFIX + added.id, EncodeCard(added)}})) {
        return false;
    }
    card = added;
    return true;
}

bool EncryptedDatabase::getCard(const std::string& id, Card& card) const {
    const auto stored = database_json_.data.find(CARD_KEY_PREFIX + id);
    return is_loaded_ && stored != database_json_.data.end() &&
           DecodeCard(id, stored->second, card);
}

bool EncryptedDatabase::updateCard(const Card& card) {
    Card updated = card;
    return is_loaded_ && database_json_.isMember(CARD_KEY_PREFIX + card.id) &&
           normalizeCard(updated) == nullptr && IsValidCard(updated) &&
           saveRecords({{CARD_KEY_PREFIX + updated.id, EncodeCard(updated)}});
}

bool EncryptedDatabase::deleteCard(const std::string& id) {
    return is_loaded_ && database_json_.isMember(CARD_KEY_PREFIX + id) &&
           saveRecords({{CARD_KEY_PREFIX + id, std::nullopt}});
}

std::vector<EncryptedDatabase::Browser> EncryptedDatabase::listBrowsers() const {
    std::vector<Browser> browsers;
    for (auto record = database_json_.data.lower_bound(BROWSER_KEY_PREFIX);
         is_loaded_ && record != database_json_.data.end() &&
         HasPrefix(record->first, BROWSER_KEY_PREFIX); ++record) {
        Browser browser;
        if (DecodeBrowser(record->first.substr(sizeof(BROWSER_KEY_PREFIX) - 1),
                          record->second, browser)) {
            browsers.push_back(std::move(browser));
        }
    }
    std::sort(browsers.begin(), browsers.end(), [](const auto& left, const auto& right) {
        return std::tie(left.created_at, left.name, left.id) <
               std::tie(right.created_at, right.name, right.id);
    });
    return browsers;
}

bool EncryptedDatabase::addBrowser(Browser& browser) {
    Browser added = browser;
    if (!is_loaded_ || listBrowsers().size() >= MAX_BROWSERS || !GenerateRecordId(added.id) ||
        database_json_.isMember(BROWSER_KEY_PREFIX + added.id) || !IsValidBrowser(added)) {
        return false;
    }
    if (!saveRecords({{BROWSER_KEY_PREFIX + added.id, EncodeBrowser(added)}})) {
        return false;
    }
    browser.id = added.id;
    return true;
}

bool EncryptedDatabase::removeBrowser(const std::string& id) {
    return is_loaded_ && database_json_.isMember(BROWSER_KEY_PREFIX + id) &&
           saveRecords({{BROWSER_KEY_PREFIX + id, std::nullopt}});
}

std::vector<EncryptedDatabase::EntrySummary> EncryptedDatabase::listEntries() const {
    std::vector<EntrySummary> entries;
    for (const auto& [key, value] : database_json_.data) {
        Entry entry;
        if (is_loaded_ && HasPrefix(key, ENTRY_KEY_PREFIX) &&
            DecodeEntry(key.substr(sizeof(ENTRY_KEY_PREFIX) - 1), value, entry)) {
            entries.push_back({entry.id, entry.title, entry.username, entry.email,
                               entry.origins, entry.unconfirmed_address});
        }
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return std::tie(left.title, left.username, left.id) <
               std::tie(right.title, right.username, right.id);
    });
    return entries;
}

std::vector<EncryptedDatabase::EntrySummary> EncryptedDatabase::findByOrigin(
    const std::string& address) const {
    std::string origin;
    if (!WebOrigin::Normalize(address, origin)) {
        return {};
    }
    std::vector<EntrySummary> entries = listEntries();
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&origin](const auto& entry) {
                      return std::find(entry.origins.begin(), entry.origins.end(), origin) ==
                             entry.origins.end();
                  }),
                  entries.end());
    return entries;
}

bool EncryptedDatabase::verifyPassword(const std::string& id, const std::string& password) const {
    Entry entry;
    if (!getEntry(id, entry)) {
        return false;
    }
    if (entry.hasRecoverablePassword()) {
        return password.size() == entry.password.size() &&
               CRYPTO_memcmp(password.data(), entry.password.data(), password.size()) == 0;
    }
    if (entry.encrypted_password.empty()) {
        return false;
    }

    // Older entries hold SHA-256(password + salt) as hex.
    std::string input = password + entry.salt;
    std::array<uint8_t, 32> digest{};
    unsigned int length = 0;
    const bool hashed = EVP_Digest(input.data(), input.size(), digest.data(), &length,
                                   EVP_sha256(), nullptr) == 1 && length == digest.size();
    SecureMemory::Cleanse(input);
    const std::string computed = ToHex(digest.data(), digest.size());
    return hashed && computed.size() == entry.encrypted_password.size() &&
           CRYPTO_memcmp(computed.data(), entry.encrypted_password.data(), computed.size()) == 0;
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
    const bool current = HasMagic(fileContent, DATABASE_V6);
    // Versions whose content needs no conversion
    const ContentFormat* content = current                            ? &CONTENT_V6
                                   : HasMagic(fileContent, DATABASE_V5) ? &CONTENT_V5
                                   : HasMagic(fileContent, DATABASE_V4) ? &CONTENT_V4
                                                                        : nullptr;
    needs_migration_ = false;
    if (content != nullptr || HasMagic(fileContent, DATABASE_V3) ||
        HasMagic(fileContent, DATABASE_V2)) {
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
        std::cout << "[MIGRATE] Loaded legacy plaintext database; converting to PQCDB006"
                  << std::endl;
    }

    bool lossless = true;
    const bool decoded = content != nullptr
                                 ? DecodeDatabase(jsonData, *content, database_json_)
                                 : DecodeOlderDatabase(jsonData, database_json_, lossless);
    SecureMemory::Cleanse(jsonData);
    if (!decoded) {
        std::cerr << "[X] Decrypted database payload is invalid" << std::endl;
        return false;
    }
    if (!current && !is_modified_) {
        needs_migration_ = true;
        // The older content could not be converted completely, usually because an
        // unescaped character hid some records. Rewriting the file would lose them
        // for good, so keep the encrypted original next to it.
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
    std::cout << "[OK] Database saved as PQCDB006 (scrypt + AES-256-GCM)" << std::endl;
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
    std::cout << "[MIGRATE] Database re-encrypted as PQCDB006" << std::endl;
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

std::map<std::string, std::string> EncryptedDatabase::getStatistics() const {
    std::size_t total = 0;
    std::size_t recoverable = 0;
    std::size_t unconfirmed = 0;
    for (const auto& summary : listEntries()) {
        Entry entry;
        if (getEntry(summary.id, entry)) {
            ++total;
            recoverable += entry.hasRecoverablePassword() ? 1 : 0;
            unconfirmed += entry.unconfirmed_address.empty() ? 0 : 1;
        }
    }
    return {
        {"Total Entries", std::to_string(total)},
        {"Recoverable Passwords", std::to_string(recoverable)},
        {"Verify Only", std::to_string(total - recoverable)},
        {"Addresses to Confirm", std::to_string(unconfirmed)},
        {"Payment Cards", std::to_string(listCards().size())},
        {"Database Path", database_path_},
        {"Encryption Algorithm", CONTENT_ALGORITHM},
        {"Status", is_loaded_ ? "Loaded" : "Not Loaded"},
        {"Modified", is_modified_ ? "Yes" : "No"},
    };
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
    envelope["backup_version"] = "4";
    envelope["created_at"] = std::to_string(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    std::string databasePayload = EncodeBackupContent(database_json_);
    envelope["database_payload"] = databasePayload;

    std::string envelopeMembers = envelope.toEscapedString();
    std::string plaintext = BACKUP_V4_PREFIX + envelopeMembers;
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

    std::cout << "[OK] Database backup exported as PQCBKP04: " << backupAbsolute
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
    const bool current = HasMagic(encryptedBackup, BACKUP_V4);
    const bool previous = HasMagic(encryptedBackup, BACKUP_V3);
    if (current || previous || HasPrefix(envelopeText, BACKUP_V2_PREFIX)) {
        const char* prefix = current    ? BACKUP_V4_PREFIX
                             : previous ? BACKUP_V3_PREFIX
                                        : BACKUP_V2_PREFIX;
        std::string members = HasPrefix(envelopeText, prefix)
            ? envelopeText.substr(std::char_traits<char>::length(prefix)) : std::string();
        envelopeValid = envelope.parseEscaped(members) &&
                        envelope["backup_version"] == (current ? "4" : previous ? "3" : "2");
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
    bool lossless = true;
    if (!envelopeValid ||
        !(current || previous
              ? DecodeDatabase(databasePayload, current ? CONTENT_V6_BACKUP : CONTENT_V4,
                               importedDatabase)
              : DecodeOlderDatabase(databasePayload, importedDatabase, lossless)) ||
        !lossless) {
        SecureMemory::Cleanse(databasePayload);
        CleanseJson(importedDatabase);
        std::cerr << "[X] Authenticated backup contains an invalid database" << std::endl;
        return false;
    }

    // The browsers approved now stay approved. Backups made before cards existed cannot
    // hold any, so restoring one must not delete the cards saved since.
    for (const auto& [key, value] : database_json_.data) {
        if (HasPrefix(key, BROWSER_KEY_PREFIX) ||
            (!current && HasPrefix(key, CARD_KEY_PREFIX))) {
            importedDatabase.data[key] = value;
        }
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
