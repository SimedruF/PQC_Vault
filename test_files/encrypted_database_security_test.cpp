#include "EncryptedDatabase.h"
#include "AtomicFile.h"
#include "legacy_container_fixture.h"

#include <algorithm>
#include <array>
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

bool HasMagic(const std::filesystem::path& path, const std::string& expected) {
    const std::vector<uint8_t> data = ReadAll(path);
    return data.size() >= expected.size() &&
           std::equal(expected.begin(), expected.end(), data.begin());
}

bool TamperLastByte(const std::filesystem::path& path) {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!file) {
        return false;
    }

    file.seekg(-1, std::ios::end);
    char value = 0;
    file.read(&value, 1);
    if (!file) {
        return false;
    }

    value ^= 0x01;
    file.seekp(-1, std::ios::end);
    file.write(&value, 1);
    file.flush();
    return file.good();
}

EncryptedDatabase::UserRecord MakeRecord(const std::string& username) {
    EncryptedDatabase::UserRecord record;
    record.username = username;
    record.email = username + "@example.test";
    record.website = "https://example.test";
    record.encrypted_password = "test-password-verifier";
    record.salt = "test-salt";
    record.created_at = "100";
    record.last_login = "200";
    return record;
}

bool WriteLegacyDatabase(const std::filesystem::path& path,
                         const EncryptedDatabase::UserRecord& record) {
    SimpleJSON root;
    root["version"] = "1.0";
    root["created_at"] = "100";
    root["algorithm"] = "legacy-placeholder";
    root["user_" + record.username] = record.toJson().toJsonString();

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "PQCWALLET_DB_v1.0\n" << root.toJsonString();
    file.flush();
    return file.good();
}

} // namespace

int main() {
    namespace fs = std::filesystem;

    const fs::path originalPath = fs::current_path();
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path testRoot = fs::temp_directory_path() /
                              ("pqcwallet_database_security_" + std::to_string(suffix));
    bool success = true;

    try {
        fs::create_directories(testRoot);
        fs::current_path(testRoot);

        const std::string password = "database master password";
        const fs::path databasePath = testRoot / "vault.pqc";
        EncryptedDatabase database(databasePath.string(), password);
        success &= Expect(database.initialize(), "create encrypted database");
        success &= Expect(HasMagic(databasePath, "PQCDB003"), "write PQCDB003 header");

        const std::vector<uint8_t> emptyDatabaseEncryption = ReadAll(databasePath);
        const auto record = MakeRecord("alice");
        AtomicFile::Testing::FailNextWriteBeforeReplace();
        success &= Expect(!database.addUser(record), "simulate interrupted database update");
        success &= Expect(ReadAll(databasePath) == emptyDatabaseEncryption,
                          "interrupted update preserves encrypted database byte-for-byte");
        EncryptedDatabase::UserRecord absentRecord;
        success &= Expect(!database.getUser("alice", absentRecord),
                          "interrupted update restores the in-memory database state");

        success &= Expect(database.addUser(record), "add and persist credential record");
        const std::vector<uint8_t> populatedDatabaseEncryption = ReadAll(databasePath);
        success &= Expect(emptyDatabaseEncryption != populatedDatabaseEncryption,
                          "generate new salt and nonce on database save");

        EncryptedDatabase validReader(databasePath.string(), password);
        success &= Expect(validReader.initialize(), "open database with correct password");
        EncryptedDatabase::UserRecord loadedRecord;
        success &= Expect(validReader.getUser("alice", loadedRecord), "load encrypted record");
        success &= Expect(loadedRecord.email == record.email && loadedRecord.website == record.website,
                          "preserve record through encrypted round-trip");

        // Editing an existing record
        {
            const fs::path editPath = testRoot / "edit.pqc";
            EncryptedDatabase editable(editPath.string(), password);
            success &= Expect(editable.initialize() && editable.addUser(MakeRecord("bob")) &&
                              editable.addUser(MakeRecord("carol")), "prepare records for editing");

            auto edited = MakeRecord("bob");
            edited.email = "new@example.test";
            success &= Expect(editable.generateSalt(edited.salt) &&
                              editable.hashPassword("new secret", edited.salt,
                                                    edited.encrypted_password),
                              "hash replacement credential");
            success &= Expect(editable.updateUser("bob", edited), "update record");

            auto renamed = edited;
            renamed.username = "robert";
            const std::vector<uint8_t> beforeRename = ReadAll(editPath);
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!editable.updateUser("bob", renamed), "simulate interrupted rename");
            EncryptedDatabase::UserRecord found;
            success &= Expect(ReadAll(editPath) == beforeRename && editable.getUser("bob", found) &&
                              !editable.getUser("robert", found),
                              "interrupted rename keeps the original record");

            auto collision = edited;
            collision.username = "carol";
            success &= Expect(!editable.updateUser("bob", collision),
                              "refuse a rename that overwrites another record");
            auto unnamed = edited;
            unnamed.username.clear();
            success &= Expect(!editable.updateUser("bob", unnamed), "refuse an empty username");
            success &= Expect(!editable.updateUser("nobody", MakeRecord("nobody")),
                              "refuse to update a missing record");

            for (const std::string unsafe : {"a\nb", "a\x01", "a\x7f"}) {
                auto update = edited;
                update.email = unsafe;
                auto addition = MakeRecord("dave");
                addition.website = unsafe;
                auto badName = edited;
                badName.username = unsafe;
                success &= Expect(!editable.updateUser("bob", update) &&
                                  !editable.updateUser("bob", badName) &&
                                  !editable.addUser(addition),
                                  "refuse control characters");
            }
            success &= Expect(ReadAll(editPath) == beforeRename,
                              "refused edits do not modify the database file");
            success &= Expect(editable.updateUser("bob", renamed), "rename record");

            EncryptedDatabase reopened(editPath.string(), password);
            success &= Expect(reopened.initialize() && reopened.getAllUsernames().size() == 2,
                              "reopen edited database with all records");
            success &= Expect(!reopened.getUser("bob", found) && reopened.getUser("robert", found) &&
                              found.username == "robert" && found.email == "new@example.test" &&
                              found.created_at == "100" && found.last_login == "200",
                              "persist rename and keep unedited fields");
            success &= Expect(reopened.verifyCredentials("robert", "new secret") &&
                              !reopened.verifyCredentials("robert", "old secret"),
                              "persist replacement credential");
            success &= Expect(reopened.getUser("carol", found) &&
                              found.email == "carol@example.test", "keep other records unchanged");
        }

        // Escaped payload and recoverable passwords
        {
            const fs::path path = testRoot / "escaped.pqc";
            EncryptedDatabase writer(path.string(), password);
            success &= Expect(writer.initialize(), "create database for escaping");
            const std::vector<std::string> values = {
                "a\"b", "a{b", "a}b", "a\\", "\\\"", "{\"x\":\"y\"}", "a,b:c", "\xc8\x99i",
                "\\u0041", "'"};
            for (const auto& value : values) {
                auto special = MakeRecord("n" + value);
                special.email = value;
                special.website = value;
                special.password = value + "\n\t" + value;
                special.encrypted_password.clear();
                special.salt.clear();
                success &= Expect(writer.addUser(special), "store special characters");
            }
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(reader.initialize() &&
                              reader.getAllUsernames().size() == values.size(),
                              "special characters never hide other records");
            for (const auto& value : values) {
                EncryptedDatabase::UserRecord loaded;
                success &= Expect(reader.getUser("n" + value, loaded) && loaded.email == value &&
                                  loaded.website == value &&
                                  loaded.password == value + "\n\t" + value &&
                                  loaded.hasRecoverablePassword(),
                                  "round-trip special characters and password");
                success &= Expect(reader.verifyCredentials("n" + value, loaded.password) &&
                                  !reader.verifyCredentials("n" + value, "wrong") &&
                                  !reader.verifyCredentials("n" + value, ""),
                                  "verify a recoverable password");
            }
            success &= Expect(reader.getStatistics()["Recoverable Passwords"] == "10" &&
                              reader.getStatistics()["Verify Only"] == "0",
                              "count recoverable passwords");

            EncryptedDatabase::UserRecord empty = MakeRecord("verifier");
            empty.encrypted_password.clear();
            success &= Expect(reader.addUser(empty) && !reader.verifyCredentials("verifier", ""),
                              "a record without password never verifies");

            for (const std::string text :
                 {"", "{", "{}x", " {}", "{\"a\":\"b\"", "{\"a\":\"b\"}x", "{\"a\":\"b\",}",
                  "{\"b\":\"\",\"a\":\"\"}", "{\"a\":\"\",\"a\":\"\"}", "{\"a\":1}",
                  "{\"a\":\"\\n\"}", "{\"a\":\"\\u0041\"}", "{\"a\":\"\\u001F\"}",
                  "{\"a\":\"\\u00\"}", "{\"a\":\"\n\"}", "{\"a\":\"\\"}) {
                SimpleJSON strict;
                success &= Expect(!strict.parseEscaped(text) && strict.data.empty(),
                                  "strict parser rejects: " + text);
            }
        }

        const std::string newPassword = "new database master password";
        success &= Expect(validReader.changeMasterPassword(password, newPassword),
                          "re-encrypt database under new master password");
        EncryptedDatabase oldMasterReader(databasePath.string(), password);
        success &= Expect(!oldMasterReader.initialize(), "reject previous master password after rekey");
        EncryptedDatabase newMasterReader(databasePath.string(), newPassword);
        success &= Expect(newMasterReader.initialize(), "open database with new master password");
        EncryptedDatabase::UserRecord rekeyedRecord;
        success &= Expect(newMasterReader.getUser("alice", rekeyedRecord) &&
                          rekeyedRecord.email == record.email,
                          "preserve records during master-password rekey");

        const std::vector<uint8_t> beforeWrongPassword = ReadAll(databasePath);
        EncryptedDatabase wrongPasswordReader(databasePath.string(), "wrong password");
        success &= Expect(!wrongPasswordReader.initialize(), "reject incorrect master password");
        success &= Expect(ReadAll(databasePath) == beforeWrongPassword,
                          "do not overwrite database after wrong password");

        success &= Expect(TamperLastByte(databasePath), "modify database authentication tag");
        const std::vector<uint8_t> tamperedData = ReadAll(databasePath);
        EncryptedDatabase tamperedReader(databasePath.string(), newPassword);
        success &= Expect(!tamperedReader.initialize(), "reject modified database");
        success &= Expect(ReadAll(databasePath) == tamperedData,
                          "do not overwrite modified database");

        const fs::path legacyPath = testRoot / "legacy.pqc";
        const auto legacyRecord = MakeRecord("legacy");
        success &= Expect(WriteLegacyDatabase(legacyPath, legacyRecord),
                          "create legacy plaintext database fixture");
        EncryptedDatabase legacyReader(legacyPath.string(), password);
        success &= Expect(legacyReader.initialize(), "load and migrate legacy database");
        success &= Expect(HasMagic(legacyPath, "PQCDB003"),
                          "rewrite plaintext database as PQCDB003");
        EncryptedDatabase::UserRecord migratedRecord;
        success &= Expect(legacyReader.getUser("legacy", migratedRecord),
                          "retain legacy record during migration");
        success &= Expect(migratedRecord.email == legacyRecord.email,
                          "preserve legacy record contents");

        // Automatic PQCDB002 -> PQCDB003 migration
        const fs::path v2Path = testRoot / "v2.pqc";
        const auto v2Record = MakeRecord("erin");
        SimpleJSON v2Root;
        v2Root["version"] = "2.0";
        v2Root["created_at"] = "100";
        v2Root["algorithm"] = "scrypt/AES-256-GCM";
        v2Root["user_erin"] = v2Record.toJson().toJsonString();
        const std::string v2Json = v2Root.toJsonString();
        success &= Expect(LegacyFixture::WriteContainer(
                              v2Path, "PQCDB002", 2, password,
                              std::vector<uint8_t>(v2Json.begin(), v2Json.end())),
                          "create PQCDB002 fixture");
        const std::vector<uint8_t> v2Bytes = ReadAll(v2Path);
        EncryptedDatabase v2Wrong(v2Path.string(), "wrong password");
        success &= Expect(!v2Wrong.initialize() && ReadAll(v2Path) == v2Bytes,
                          "wrong password does not migrate PQCDB002");

        EncryptedDatabase::UserRecord v2Loaded;
        {
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            EncryptedDatabase interrupted(v2Path.string(), password);
            success &= Expect(interrupted.initialize() && interrupted.getUser("erin", v2Loaded) &&
                              ReadAll(v2Path) == v2Bytes,
                              "interrupted migration keeps PQCDB002 usable and unchanged");
        }
        EncryptedDatabase v2Migrated(v2Path.string(), password);
        success &= Expect(v2Migrated.initialize() && HasMagic(v2Path, "PQCDB003") &&
                          LegacyFixture::ScryptN(v2Path) == 131072,
                          "migrate PQCDB002 to PQCDB003 with the current scrypt cost");
        const std::vector<uint8_t> v3Bytes = ReadAll(v2Path);
        EncryptedDatabase v3Reader(v2Path.string(), password);
        success &= Expect(v3Reader.initialize() && v3Reader.getUser("erin", v2Loaded) &&
                          v2Loaded.email == v2Record.email && ReadAll(v2Path) == v3Bytes,
                          "migrated database keeps its records and is not rewritten again");

        success &= Expect(!v2Loaded.hasRecoverablePassword() &&
                          v2Loaded.encrypted_password == v2Record.encrypted_password &&
                          !fs::exists(v2Path.string() + ".recovery"),
                          "migrated record keeps its verifier and needs no recovery copy");

        // A '{' stored unescaped by older versions hides every record after it.
        SimpleJSON damagedRoot = v2Root;
        auto damagedRecord = MakeRecord("brace");
        damagedRecord.email = "a{b";
        damagedRoot["user_brace"] = damagedRecord.toJson().toJsonString();
        const std::string damagedJson = damagedRoot.toJsonString();
        const fs::path damagedPath = testRoot / "damaged.pqc";
        success &= Expect(LegacyFixture::WriteContainer(
                              damagedPath, "PQCDB002", 2, password,
                              std::vector<uint8_t>(damagedJson.begin(), damagedJson.end())),
                          "create damaged PQCDB002 fixture");
        const auto damagedBytes = ReadAll(damagedPath);
        {
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            EncryptedDatabase unpreserved(damagedPath.string(), password);
            success &= Expect(!unpreserved.initialize() && ReadAll(damagedPath) == damagedBytes,
                              "do not touch a damaged database that cannot be preserved");
        }
        EncryptedDatabase damaged(damagedPath.string(), password);
        success &= Expect(damaged.initialize() &&
                          ReadAll(damagedPath.string() + ".recovery") == damagedBytes,
                          "keep the encrypted original of a damaged database");

        auto tamperedV2 = v2Bytes;
        tamperedV2.back() ^= 0x01;
        success &= Expect(LegacyFixture::Write(v2Path, tamperedV2), "tamper PQCDB002");
        EncryptedDatabase v2Tampered(v2Path.string(), password);
        success &= Expect(!v2Tampered.initialize() && ReadAll(v2Path) == tamperedV2,
                          "modified PQCDB002 is rejected and not migrated");
    } catch (const std::exception& exception) {
        std::cerr << "FAILED with exception: " << exception.what() << std::endl;
        success = false;
    }

    fs::current_path(originalPath);
    std::error_code cleanupError;
    fs::remove_all(testRoot, cleanupError);
    if (cleanupError) {
        std::cerr << "Warning: could not remove test directory: " << cleanupError.message() << std::endl;
    }

    return success ? 0 : 1;
}
