#include "EncryptedDatabase.h"
#include "AtomicFile.h"
#include "WebOrigin.h"
#include "legacy_container_fixture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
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

EncryptedDatabase::Entry MakeEntry(const std::string& username) {
    EncryptedDatabase::Entry entry;
    entry.title = "Example";
    entry.username = username;
    entry.email = username + "@example.test";
    entry.origins = {"https://example.test"};
    entry.password = "password-" + username;
    entry.created_at = "100";
    entry.last_used = "200";
    return entry;
}

SimpleJSON ToJson(const LegacyFixture::Fields& fields) {
    SimpleJSON json;
    json.data = fields;
    return json;
}

// Root object of content versions 1.0 to 3.0.
SimpleJSON OlderRoot(const std::string& version) {
    SimpleJSON root;
    root["version"] = version;
    root["created_at"] = "100";
    root["algorithm"] = "scrypt/AES-256-GCM";
    return root;
}

bool TestWebOrigin() {
    bool success = true;
    const std::pair<const char*, const char*> accepted[] = {
        {"https://example.test", "https://example.test"},
        {"  HTTPS://Example.TEST/login?next=/a#b ", "https://example.test"},
        {"example.test", "https://example.test"},
        {"example.test/login", "https://example.test"},
        {"https://example.test:443/", "https://example.test"},
        {"https://example.test:8443", "https://example.test:8443"},
        {"example.test:8443", "https://example.test:8443"},
        {"https://localhost", "https://localhost"},
        {"https://192.0.2.1/x", "https://192.0.2.1"},
        {"https://[2001:DB8::1]/", "https://[2001:db8::1]"},
        {"https://m\xc3\xbcnchen.test", "https://xn--mnchen-3ya.test"},
        // Cyrillic letter that looks like "a" must not equal the Latin address.
        {"https://ex\xd0\xb0mple.test", "https://xn--exmple-4nf.test"},
    };
    for (const auto& [text, expected] : accepted) {
        std::string origin;
        std::string again;
        success &= Expect(WebOrigin::Normalize(text, origin) && origin == expected,
                          std::string("normalize ") + text + " -> " + origin);
        success &= Expect(WebOrigin::Normalize(origin, again) && again == origin,
                          std::string("normalizing twice changes nothing: ") + text);
    }
    for (const std::string text :
         {"", "   ", "http://example.test", "ftp://example.test", "javascript:alert(1)",
          "data:text/html,x", "https://", "https:///x", "example", "My bank", "localhost",
          "user@example.test", "https://bank.test@evil.test", "https://bank.test:x@evil.test/",
          "https://bank.test\\@evil.test", "https:\\\\example.test", "https://exa mple.test",
          "https://example.test\nhttps://evil.test", "https://example.test:99999", "1234",
          "https://1234", "https://0x7f.1", "127.1", "https://a<b.test", "https://%00.test",
          "file:///etc/passwd", "//example.test", "https:example.test"}) {
        std::string origin = "unchanged";
        success &= Expect(!WebOrigin::Normalize(text, origin) && origin.empty(),
                          "refuse address: " + text + " -> " + origin);
    }
    success &= Expect(!([] { std::string o; return WebOrigin::Normalize(
                          "https://" + std::string(3000, 'a') + ".test", o); })(),
                      "refuse an oversized address");
    return success;
}

} // namespace

int main() {
    namespace fs = std::filesystem;

    const fs::path originalPath = fs::current_path();
    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path testRoot = fs::temp_directory_path() /
                              ("pqcwallet_database_security_" + std::to_string(suffix));
    bool success = TestWebOrigin();

    try {
        fs::create_directories(testRoot);
        fs::current_path(testRoot);

        const std::string password = "database master password";
        const fs::path databasePath = testRoot / "vault.pqc";
        EncryptedDatabase database(databasePath.string(), password);
        success &= Expect(database.initialize(), "create encrypted database");
        success &= Expect(HasMagic(databasePath, "PQCDB004"), "write PQCDB004 header");

        const std::vector<uint8_t> emptyDatabaseEncryption = ReadAll(databasePath);
        auto alice = MakeEntry("alice");
        AtomicFile::Testing::FailNextWriteBeforeReplace();
        success &= Expect(!database.addEntry(alice) && alice.id.empty() &&
                          database.listEntries().empty(), "simulate interrupted database update");
        success &= Expect(ReadAll(databasePath) == emptyDatabaseEncryption,
                          "interrupted update preserves encrypted database byte-for-byte");

        success &= Expect(database.addEntry(alice) && alice.id.size() == 32,
                          "add and persist an entry");
        success &= Expect(emptyDatabaseEncryption != ReadAll(databasePath),
                          "generate new salt and nonce on database save");

        EncryptedDatabase validReader(databasePath.string(), password);
        success &= Expect(validReader.initialize(), "open database with correct password");
        EncryptedDatabase::Entry loaded;
        success &= Expect(validReader.getEntry(alice.id, loaded) && loaded.id == alice.id &&
                          loaded.title == alice.title && loaded.username == alice.username &&
                          loaded.email == alice.email && loaded.origins == alice.origins &&
                          loaded.password == alice.password && loaded.created_at == "100" &&
                          loaded.last_used == "200",
                          "preserve entry through encrypted round-trip");

        // The same username on many websites, and several accounts on one website
        {
            const fs::path path = testRoot / "sites.pqc";
            const std::string newPassword = "another master password";
            EncryptedDatabase writer(path.string(), password);
            success &= Expect(writer.initialize(), "create database for websites");
            std::set<std::string> ids;
            for (int i = 0; i < 10; ++i) {
                auto entry = MakeEntry("me@mail.test");
                entry.origins = {"site" + std::to_string(i) + ".test/login"};
                entry.password = "secret-" + std::to_string(i);
                success &= Expect(writer.addEntry(entry), "add the same username again");
                ids.insert(entry.id);
            }
            auto second = MakeEntry("other@mail.test");
            second.origins = {"https://site3.test", "https://SITE3.test/x", "https://www.site3.test"};
            success &= Expect(writer.addEntry(second), "add a second account on one website");
            success &= Expect(ids.size() == 10 && ids.count(second.id) == 0,
                              "every entry has its own id");

            const fs::path backup = testRoot / "sites.pqcbak";
            success &= Expect(writer.changeMasterPassword(password, newPassword) &&
                              writer.exportBackup(backup.string(), "backup password"),
                              "rekey and back up the websites");
            for (const bool restore : {false, true}) {
                EncryptedDatabase reader(path.string(), newPassword);
                success &= Expect(reader.initialize(), "reopen the websites");
                if (restore) {
                    success &= Expect(reader.deleteEntry(second.id) &&
                                      reader.importBackup(backup.string(), "backup password"),
                                      "restore the websites");
                }
                success &= Expect(reader.listEntries().size() == 11, "keep every entry");
                for (int i = 0; i < 10; ++i) {
                    const auto found =
                        reader.findByOrigin("https://site" + std::to_string(i) + ".test");
                    EncryptedDatabase::Entry entry;
                    success &= Expect(found.size() == (i == 3 ? 2U : 1U) &&
                                      reader.getEntry(found[0].id, entry) &&
                                      entry.username == "me@mail.test" &&
                                      entry.password == "secret-" + std::to_string(i),
                                      "find the password of each website");
                }
                success &= Expect(reader.getEntry(second.id, loaded) &&
                                  loaded.origins == std::vector<std::string>{
                                      "https://site3.test", "https://www.site3.test"},
                                  "normalize addresses and drop duplicates");
                for (const std::string other :
                     {"https://site3.test.evil.test", "https://evil.test/https://site3.test",
                      "https://site3.test@evil.test", "https://a.site3.test", "https://ite3.test",
                      "https://site3.test:8443", "http://site3.test", "https://site33.test",
                      "https://s\xd1\x96te3.test", "site3", "test", ""}) {
                    success &= Expect(reader.findByOrigin(other).empty(),
                                      "no entry for a different address: " + other);
                }
            }
        }

        // Editing an existing entry
        {
            const fs::path editPath = testRoot / "edit.pqc";
            EncryptedDatabase editable(editPath.string(), password);
            auto bob = MakeEntry("bob");
            auto carol = MakeEntry("carol");
            success &= Expect(editable.initialize() && editable.addEntry(bob) &&
                              editable.addEntry(carol), "prepare entries for editing");
            const std::vector<uint8_t> beforeEdit = ReadAll(editPath);

            auto edited = bob;
            edited.username = "carol";
            edited.password = "new secret";
            edited.notes = "line 1\n\tline 2";
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!editable.updateEntry(edited) && ReadAll(editPath) == beforeEdit &&
                              editable.getEntry(bob.id, loaded) && loaded.username == "bob",
                              "interrupted edit keeps the original entry");
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!editable.deleteEntry(bob.id) && ReadAll(editPath) == beforeEdit &&
                              editable.getEntry(bob.id, loaded),
                              "interrupted delete keeps the entry");

            auto missing = MakeEntry("nobody");
            success &= Expect(!editable.updateEntry(missing), "refuse an entry without id");
            missing.id = std::string(32, 'a');
            success &= Expect(!editable.updateEntry(missing) && !editable.deleteEntry(missing.id) &&
                              !editable.getEntry(missing.id, loaded) &&
                              !editable.getEntry("../" + bob.id, loaded),
                              "refuse an unknown entry");

            const auto refused = [&](auto change) {
                auto update = bob;
                auto addition = MakeEntry("dave");
                change(update);
                change(addition);
                return !editable.updateEntry(update) && !editable.addEntry(addition);
            };
            for (const std::string unsafe : {"a\nb", "a\x01", "a\x7f"}) {
                success &= Expect(refused([&](auto& e) { e.username = unsafe; }) &&
                                  refused([&](auto& e) { e.title = unsafe; }) &&
                                  refused([&](auto& e) { e.email = unsafe; }) &&
                                  refused([&](auto& e) { e.origins = {unsafe}; }),
                                  "refuse control characters");
            }
            success &= Expect(refused([](auto& e) { e.username.clear(); }) &&
                              refused([](auto& e) { e.title.clear(); }) &&
                              refused([](auto& e) { e.notes = "a\x01"; }) &&
                              refused([](auto& e) { e.origins = {"http://example.test"}; }) &&
                              refused([](auto& e) { e.origins.assign(51, "https://a.test"); }),
                              "refuse invalid fields");
            success &= Expect(ReadAll(editPath) == beforeEdit,
                              "refused edits do not modify the database file");
            success &= Expect(editable.updateEntry(edited), "two entries may share a username");

            EncryptedDatabase reopened(editPath.string(), password);
            success &= Expect(reopened.initialize() && reopened.listEntries().size() == 2 &&
                              reopened.getEntry(bob.id, loaded) && loaded.username == "carol" &&
                              loaded.notes == edited.notes && loaded.created_at == "100",
                              "persist the edit and keep unedited fields");
            success &= Expect(reopened.verifyPassword(bob.id, "new secret") &&
                              !reopened.verifyPassword(bob.id, "password-bob") &&
                              reopened.verifyPassword(carol.id, "password-carol"),
                              "change only the edited password");
            success &= Expect(reopened.deleteEntry(bob.id) && !reopened.getEntry(bob.id, loaded) &&
                              reopened.getEntry(carol.id, loaded), "delete only one entry");
        }

        // Escaped payload and recoverable passwords
        {
            const fs::path path = testRoot / "escaped.pqc";
            EncryptedDatabase writer(path.string(), password);
            success &= Expect(writer.initialize(), "create database for escaping");
            const std::vector<std::string> values = {
                "a\"b", "a{b", "a}b", "a\\", "\\\"", "{\"x\":\"y\"}", "a,b:c", "\xc8\x99i",
                "\\u0041", "'"};
            std::vector<std::string> ids;
            for (const auto& value : values) {
                auto special = MakeEntry("n" + value);
                special.title = value;
                special.email = value;
                special.notes = value + "\n" + value;
                special.password = value + "\n\t" + value;
                success &= Expect(writer.addEntry(special), "store special characters");
                ids.push_back(special.id);
            }
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(reader.initialize() && reader.listEntries().size() == values.size(),
                              "special characters never hide other entries");
            for (std::size_t i = 0; i < values.size(); ++i) {
                const auto& value = values[i];
                success &= Expect(reader.getEntry(ids[i], loaded) &&
                                  loaded.username == "n" + value && loaded.title == value &&
                                  loaded.email == value && loaded.notes == value + "\n" + value &&
                                  loaded.password == value + "\n\t" + value,
                                  "round-trip special characters and password");
                success &= Expect(reader.verifyPassword(ids[i], loaded.password) &&
                                  !reader.verifyPassword(ids[i], "wrong") &&
                                  !reader.verifyPassword(ids[i], ""),
                                  "verify a recoverable password");
            }
            success &= Expect(reader.getStatistics()["Recoverable Passwords"] == "10" &&
                              reader.getStatistics()["Verify Only"] == "0",
                              "count recoverable passwords");
            auto empty = MakeEntry("none");
            empty.password.clear();
            success &= Expect(reader.addEntry(empty) && !reader.verifyPassword(empty.id, ""),
                              "an entry without password never verifies");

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
                success &= Expect(newMasterReader.getEntry(alice.id, loaded) &&
                          loaded.password == alice.password,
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

        // Automatic migration from every older content and container version
        struct Older {
            const char* magic;
            uint32_t version;
            uint64_t n;
            bool escaped;
        };
        const Older olderFormats[] = {{"PQCDB002", 2, 32768, false},
                                      {"PQCDB003", 3, 131072, false},
                                      {"PQCDB003", 3, 131072, true}};
        const auto finds = [](const EncryptedDatabase& source, const std::string& username) {
            for (const auto& summary : source.listEntries()) {
                EncryptedDatabase::Entry entry;
                if (summary.username == username && source.getEntry(summary.id, entry)) {
                    return entry;
                }
            }
            return EncryptedDatabase::Entry();
        };
        for (const auto& format : olderFormats) {
            const std::string name = std::string(format.magic) + (format.escaped ? " 3.0" : " 2.0");
            const auto encode = [&format](const SimpleJSON& json) {
                return format.escaped ? json.toEscapedString() : json.toJsonString();
            };
            SimpleJSON root = OlderRoot(format.escaped ? "3.0" : "2.0");
            const std::pair<const char*, const char*> websites[] = {
                {"exact", "https://Example.test"}, {"path", "https://example.test/login"},
                {"bare", "example.test"}, {"insecure", "http://example.test"},
                {"words", "My bank"}, {"none", ""}};
            for (const auto& [username, website] : websites) {
                root["user_" + std::string(username)] =
                    encode(ToJson(LegacyFixture::OlderRecord(username, website)));
            }
            if (format.escaped) {
                auto recoverable = LegacyFixture::OlderRecord("recoverable", "a.test");
                recoverable["password"] = "p\"{\\}";
                root["user_recoverable"] = encode(ToJson(recoverable));
            }
            const fs::path path = testRoot / "older.pqc";
            const std::string text = (format.escaped ? "PQCDBJSON3\n" : "") + encode(root);
            success &= Expect(LegacyFixture::WriteContainer(path, format.magic, format.version,
                                                            password, LegacyFixture::Bytes(text),
                                                            format.n), "create " + name);
            const std::vector<uint8_t> olderBytes = ReadAll(path);
            EncryptedDatabase wrong(path.string(), "wrong password");
            success &= Expect(!wrong.initialize() && ReadAll(path) == olderBytes,
                              "wrong password does not migrate " + name);
            {
                AtomicFile::Testing::FailNextWriteBeforeReplace();
                EncryptedDatabase interrupted(path.string(), password);
                success &= Expect(interrupted.initialize() && ReadAll(path) == olderBytes &&
                                  finds(interrupted, "exact").email == "exact@example.test",
                                  "interrupted migration keeps the file usable: " + name);
            }
            EncryptedDatabase migrated(path.string(), password);
            success &= Expect(migrated.initialize() && HasMagic(path, "PQCDB004") &&
                              LegacyFixture::ScryptN(path) == 131072 &&
                              !fs::exists(path.string() + ".recovery"), "migrate " + name);
            const std::vector<uint8_t> migratedBytes = ReadAll(path);
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(reader.initialize() && ReadAll(path) == migratedBytes,
                              "a migrated file is not rewritten again: " + name);
            success &= Expect(reader.listEntries().size() == root.data.size() - 3 &&
                              reader.findByOrigin("https://example.test").size() == 3,
                              "keep every record and convert exact addresses: " + name);

            const auto exact = finds(reader, "exact");
            success &= Expect(exact.id == finds(migrated, "exact").id &&
                              exact.title == "example.test" && exact.notes.empty() == false &&
                              exact.encrypted_password == "verifier-exact" &&
                              exact.salt == "salt-exact" && exact.created_at == "100" &&
                              exact.last_used == "200" && !exact.hasRecoverablePassword(),
                              "keep the fields of an older record: " + name);
            success &= Expect(finds(reader, "path").notes == "Website: https://example.test/login" &&
                              finds(reader, "bare").notes.empty(),
                              "keep the path of an older address: " + name);
            for (const auto& [username, website] :
                 {std::pair<const char*, const char*>{"insecure", "http://example.test"},
                  {"words", "My bank"}}) {
                const auto entry = finds(reader, username);
                success &= Expect(entry.origins.empty() && entry.title == website &&
                                  entry.unconfirmed_address == website,
                                  "an unclear address needs confirmation: " + name);
            }
            success &= Expect(finds(reader, "none").title == "none" &&
                              reader.getStatistics()["Addresses to Confirm"] == "2",
                              "count the addresses to confirm: " + name);
            if (format.escaped) {
                success &= Expect(finds(reader, "recoverable").password == "p\"{\\}",
                                  "keep a recoverable password");
            }

            auto tampered = olderBytes;
            tampered.back() ^= 0x01;
            success &= Expect(LegacyFixture::Write(path, tampered), "tamper " + name);
            EncryptedDatabase tamperedOlder(path.string(), password);
            success &= Expect(!tamperedOlder.initialize() && ReadAll(path) == tampered,
                              "modified file is rejected and not migrated: " + name);
        }

        // SHA-256("secret" + "salt"), computed independently
        {
            auto verifier = LegacyFixture::OlderRecord("verifier", "a.test");
            verifier["salt"] = "salt";
            verifier["encrypted_password"] =
                "f84fa2149dbb62ed4e0cf1f550d2949b33a6513d3a7707e08502511c79ccb0ee";
            SimpleJSON root = OlderRoot("1.0");
            root["user_verifier"] = ToJson(verifier).toJsonString();
            const fs::path path = testRoot / "plaintext.pqc";
            success &= Expect(LegacyFixture::Write(path, LegacyFixture::Bytes(
                                  "PQCWALLET_DB_v1.0\n" + root.toJsonString())),
                              "create legacy plaintext database fixture");
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(reader.initialize() && HasMagic(path, "PQCDB004") &&
                              reader.listEntries().size() == 1,
                              "rewrite plaintext database as PQCDB004");
            const std::string id = finds(reader, "verifier").id;
            success &= Expect(reader.verifyPassword(id, "secret") &&
                              !reader.verifyPassword(id, "Secret"),
                              "verify an older password");
        }

        // A '{' stored unescaped by older versions hides every record after it.
        SimpleJSON damagedRoot = OlderRoot("2.0");
        auto damagedRecord = LegacyFixture::OlderRecord("brace", "https://example.test");
        damagedRecord["email"] = "a{b";
        damagedRoot["user_brace"] = ToJson(damagedRecord).toJsonString();
        damagedRoot["user_erin"] =
            ToJson(LegacyFixture::OlderRecord("erin", "https://example.test")).toJsonString();
        const fs::path damagedPath = testRoot / "damaged.pqc";
        success &= Expect(LegacyFixture::WriteContainer(
                              damagedPath, "PQCDB002", 2, password,
                              LegacyFixture::Bytes(damagedRoot.toJsonString())),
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

        // Authenticated but malformed content is refused and left unchanged.
        SimpleJSON root = OlderRoot("4.0");
        const std::string validRoot = root.toEscapedString();
        root["entry_" + std::string(32, 'a')] = "{}";
        const std::string badEntry = root.toEscapedString();
        root.data.erase("entry_" + std::string(32, 'a'));
        root["user_old"] = "{}";
        const std::string badKey = root.toEscapedString();
        for (const std::string& text :
             {"PQCDBJSON4\n" + badEntry, "PQCDBJSON4\n" + badKey, "PQCDBJSON3\n" + validRoot,
              validRoot, "PQCDBJSON4\n" + validRoot + " ",
              "PQCDBJSON4\n" + OlderRoot("3.0").toEscapedString(), std::string("PQCDBJSON4\n"),
              "PQCDBJSON5\n" + validRoot}) {
            const fs::path path = testRoot / "malformed.pqc";
            success &= Expect(LegacyFixture::WriteContainer(path, "PQCDB004", 4, password,
                                                            LegacyFixture::Bytes(text), 131072),
                              "create malformed PQCDB004");
            const auto bytes = ReadAll(path);
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(!reader.initialize() && ReadAll(path) == bytes,
                              "refuse malformed content: " + text);
        }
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
