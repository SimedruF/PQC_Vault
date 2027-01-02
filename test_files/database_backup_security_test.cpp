#include "AtomicFile.h"
#include "EncryptedDatabase.h"
#include "legacy_container_fixture.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

bool Expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
    }
    return condition;
}

std::vector<uint8_t> ReadAll(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

bool WriteAll(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
    return file.good();
}

bool ContainsText(const std::vector<uint8_t>& data, const std::string& text) {
    return std::search(data.begin(), data.end(), text.begin(), text.end()) != data.end();
}

EncryptedDatabase::Entry MakeEntry(const std::string& username) {
    EncryptedDatabase::Entry entry;
    entry.title = "Site of " + username;
    entry.username = username;
    entry.email = username + "@backup.test";
    entry.origins = {"https://" + username + ".backup.test"};
    entry.password = "password-of-" + username;
    entry.created_at = "100";
    entry.last_used = "200";
    return entry;
}

SimpleJSON ToJson(const LegacyFixture::Fields& fields) {
    SimpleJSON json;
    json.data = fields;
    return json;
}

} // namespace

int main() {
    namespace fs = std::filesystem;

    const fs::path originalPath = fs::current_path();
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path testRoot = fs::temp_directory_path() /
                              ("pqcwallet_backup_security_" + std::to_string(suffix));
    bool success = true;

    try {
        fs::create_directories(testRoot);
        fs::current_path(testRoot);

        const fs::path databasePath = testRoot / "vault.pqc";
        const fs::path backupPath = testRoot / "vault-backup.pqcbak";
        const std::string masterPassword = "current database master password";

        EncryptedDatabase database(databasePath.string(), masterPassword);
        success &= Expect(database.initialize(), "create source database");
        auto alice = MakeEntry("alice");
        auto bob = MakeEntry("bob");
        success &= Expect(database.addEntry(alice), "add source record");

        std::string recoveryKey;
        success &= Expect(database.generateRecoveryKey(recoveryKey) &&
                          recoveryKey.rfind("PQC-RK1-", 0) == 0 &&
                          recoveryKey.size() == 72,
                          "generate printable 256-bit recovery key");
        success &= Expect(database.exportBackup(backupPath.string(), recoveryKey),
                          "export authenticated backup");
        const std::vector<uint8_t> validBackup = ReadAll(backupPath);
        success &= Expect(validBackup.size() > 8 &&
                          std::string(validBackup.begin(), validBackup.begin() + 8) == "PQCBKP04",
                          "write PQCBKP04 magic and versioned container");
        success &= Expect(!ContainsText(validBackup, alice.email) &&
                          !ContainsText(validBackup, alice.password),
                          "backup does not expose database fields in plaintext");

        AtomicFile::Testing::FailNextWriteBeforeReplace();
        success &= Expect(!database.exportBackup(backupPath.string(), recoveryKey),
                          "simulate interrupted backup export");
        success &= Expect(ReadAll(backupPath) == validBackup,
                          "interrupted export preserves previous backup byte-for-byte");
        success &= Expect(!database.exportBackup(databasePath.string(), recoveryKey),
                          "refuse to overwrite live database with a backup");

        success &= Expect(database.addEntry(bob), "change live database after backup");
        const std::vector<uint8_t> databaseBeforeFailures = ReadAll(databasePath);

        success &= Expect(!database.importBackup(backupPath.string(), "wrong recovery key"),
                          "reject wrong backup password");
        success &= Expect(ReadAll(databasePath) == databaseBeforeFailures,
                          "wrong password does not modify live database");

        std::vector<uint8_t> tamperedBackup = validBackup;
        tamperedBackup.back() ^= 0x01;
        const fs::path tamperedPath = testRoot / "tampered.pqcbak";
        success &= Expect(WriteAll(tamperedPath, tamperedBackup), "write tampered fixture");
        success &= Expect(!database.importBackup(tamperedPath.string(), recoveryKey),
                          "reject modified authentication tag");
        success &= Expect(ReadAll(databasePath) == databaseBeforeFailures,
                          "tampered backup does not modify live database");

        const fs::path truncatedPath = testRoot / "truncated.pqcbak";
        std::vector<uint8_t> truncated(validBackup.begin(), validBackup.begin() + 20);
        success &= Expect(WriteAll(truncatedPath, truncated), "write truncated fixture");
        success &= Expect(!database.importBackup(truncatedPath.string(), recoveryKey),
                          "reject truncated backup");
        success &= Expect(ReadAll(databasePath) == databaseBeforeFailures,
                          "truncated backup does not modify live database");

        AtomicFile::Testing::FailNextWriteBeforeReplace();
        success &= Expect(!database.importBackup(backupPath.string(), recoveryKey),
                          "simulate interruption during authenticated import");
        success &= Expect(ReadAll(databasePath) == databaseBeforeFailures,
                          "interrupted import preserves live database byte-for-byte");
        EncryptedDatabase::Entry bobBeforeRestore;
        success &= Expect(database.getEntry(bob.id, bobBeforeRestore),
                          "failed imports preserve in-memory database state");

        success &= Expect(database.importBackup(backupPath.string(), recoveryKey),
                          "restore valid authenticated backup");
        EncryptedDatabase::Entry restoredAlice;
        EncryptedDatabase::Entry removedBob;
        success &= Expect(database.getEntry(alice.id, restoredAlice) &&
                          restoredAlice.email == alice.email,
                          "restore backed-up record in live database owner");
        success &= Expect(!database.getEntry(bob.id, removedBob),
                          "replace records that were not present in backup");

        EncryptedDatabase reopened(databasePath.string(), masterPassword);
        success &= Expect(reopened.initialize(),
                          "restored database remains encrypted with current master password");
        EncryptedDatabase::Entry reopenedAlice;
        success &= Expect(reopened.getEntry(alice.id, reopenedAlice) &&
                          reopenedAlice.origins == alice.origins,
                          "restored database survives encrypted round-trip");

        auto special = MakeEntry("special");
        special.password = "p\"{\\}";
        success &= Expect(reopened.addEntry(special) &&
                          reopened.exportBackup(backupPath.string(), recoveryKey) &&
                          reopened.deleteEntry(special.id) &&
                          reopened.importBackup(backupPath.string(), recoveryKey) &&
                          reopened.getEntry(special.id, reopenedAlice) &&
                          reopenedAlice.password == special.password,
                          "backup keeps recoverable passwords with special characters");

        // Older backups must stay restorable: PQCBKP01 and both contents of PQCBKP02.
        const auto record = LegacyFixture::OlderRecord("bob", "https://bob.backup.test");
        const auto restoresBob = [&]() {
            const auto found = reopened.findByOrigin("https://bob.backup.test");
            EncryptedDatabase::Entry entry;
            return reopened.listEntries().size() == 1 && found.size() == 1 &&
                   reopened.getEntry(found[0].id, entry) && entry.email == "bob@example.test" &&
                   entry.encrypted_password == "verifier-bob" && entry.salt == "salt-bob";
        };
        for (const bool escaped : {false, true}) {
            const auto encode = [escaped](const SimpleJSON& json) {
                return escaped ? json.toEscapedString() : json.toJsonString();
            };
            SimpleJSON root;
            root["version"] = escaped ? "3.0" : "2.0";
            root["created_at"] = "100";
            root["algorithm"] = "scrypt/AES-256-GCM";
            root["user_bob"] = encode(ToJson(record));
            SimpleJSON envelope;
            envelope["backup_version"] = escaped ? "2" : "1";
            envelope["created_at"] = "100";
            envelope["database_payload"] = (escaped ? "PQCDBJSON3\n" : "") + encode(root);
            const std::string text = (escaped ? "PQCBKJSON2\n" : "") + encode(envelope);
            for (const bool firstContainer : {true, false}) {
                if (firstContainer && escaped) continue;
                const fs::path path = testRoot / "older.pqcbak";
                success &= Expect(LegacyFixture::WriteContainer(
                                      path, firstContainer ? "PQCBKP01" : "PQCBKP02",
                                      firstContainer ? 1 : 2, recoveryKey,
                                      LegacyFixture::Bytes(text),
                                      firstContainer ? 32768 : 131072),
                                  "create older backup fixture");
                const auto backupBytes = ReadAll(path);
                const auto liveBytes = ReadAll(databasePath);
                success &= Expect(!reopened.importBackup(path.string(), "wrong recovery key") &&
                                  ReadAll(databasePath) == liveBytes,
                                  "reject wrong password of an older backup");
                success &= Expect(reopened.importBackup(path.string(), recoveryKey) &&
                                  restoresBob(), "restore an older backup");
                success &= Expect(ReadAll(path) == backupBytes &&
                                  LegacyFixture::Magic(databasePath) == "PQCDB006",
                                  "restore writes the current format and keeps the backup file");
            }
        }

        // A current container never accepts older content.
        const fs::path mixedPath = testRoot / "mixed.pqcbak";
        const auto liveBytes = ReadAll(databasePath);
        success &= Expect(LegacyFixture::WriteContainer(
                              mixedPath, "PQCBKP04", 4, recoveryKey,
                              LegacyFixture::Bytes("PQCBKJSON2\n{}"), 131072) &&
                          !reopened.importBackup(mixedPath.string(), recoveryKey) &&
                          ReadAll(databasePath) == liveBytes && restoresBob(),
                          "reject older content in a current backup");

        // Cards: part of new backups, and kept when an older backup cannot hold them
        EncryptedDatabase::Card card;
        card.label = "Card";
        card.number = "4242424242424242"; // Published test number
        card.exp_month = "08";
        card.exp_year = "2031";
        card.created_at = "100";
        const fs::path cardPath = testRoot / "cards.pqcbak";
        success &= Expect(reopened.addCard(card) &&
                          reopened.exportBackup(cardPath.string(), recoveryKey) &&
                          !ContainsText(ReadAll(cardPath), card.number),
                          "export a card without exposing its number");
        EncryptedDatabase::Card restored;
        success &= Expect(reopened.deleteCard(card.id) &&
                          reopened.importBackup(cardPath.string(), recoveryKey) &&
                          reopened.getCard(card.id, restored) && restored.number == card.number,
                          "restore a card");
        const auto writePrevious = [&](const SimpleJSON& root, const std::string& container,
                                       const std::string& content) {
            SimpleJSON envelope;
            envelope["backup_version"] = container;
            envelope["created_at"] = "100";
            envelope["database_payload"] =
                "PQCDBJSON" + content + "\n" + root.toEscapedString();
            return LegacyFixture::WriteContainer(
                mixedPath, "PQCBKP0" + container, static_cast<std::uint32_t>(container[0] - '0'),
                recoveryKey, LegacyFixture::Bytes("PQCBKJSON" + container + "\n" +
                                                  envelope.toEscapedString()), 131072);
        };
        SimpleJSON root;
        root["version"] = "4.0";
        root["created_at"] = "100";
        root["algorithm"] = "scrypt/AES-256-GCM";
        success &= Expect(writePrevious(root, "3", "4") &&
                          reopened.importBackup(mixedPath.string(), recoveryKey) &&
                          reopened.listEntries().empty() && reopened.listCards().size() == 1,
                          "restoring PQCBKP03 keeps the cards saved since");
        root["version"] = "6.0";
        success &= Expect(writePrevious(root, "3", "6") &&
                          !reopened.importBackup(mixedPath.string(), recoveryKey) &&
                          reopened.listCards().size() == 1, "PQCBKP03 cannot hold content 6.0");
        success &= Expect(writePrevious(root, "4", "6") &&
                          reopened.importBackup(mixedPath.string(), recoveryKey) &&
                          reopened.listCards().empty(), "a new backup replaces the cards");
        SimpleJSON browser;
        browser["name"] = "n";
        browser["token_hash"] = std::string(64, 'a');
        browser["created_at"] = "1";
        root["browser_" + std::string(32, 'a')] = browser.toEscapedString();
        success &= Expect(writePrevious(root, "4", "6") &&
                          !reopened.importBackup(mixedPath.string(), recoveryKey) &&
                          reopened.listBrowsers().empty(), "a backup cannot approve a browser");
    } catch (const std::exception& error) {
        std::cerr << "FAILED with exception: " << error.what() << std::endl;
        success = false;
    }

    fs::current_path(originalPath);
    std::error_code cleanupError;
    fs::remove_all(testRoot, cleanupError);
    return success ? 0 : 1;
}
