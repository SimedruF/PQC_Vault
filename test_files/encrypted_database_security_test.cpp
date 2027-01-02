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

// A published test number, not a real card
EncryptedDatabase::Card MakeCard(const std::string& label) {
    EncryptedDatabase::Card card;
    card.label = label;
    card.holder = "TEST HOLDER";
    card.number = "4242 4242-4242 4242";
    card.exp_month = "08";
    card.exp_year = "2031";
    card.notes = "line 1\nline \"2\"";
    card.created_at = "100";
    return card;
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
        success &= Expect(HasMagic(databasePath, "PQCDB006"), "write PQCDB006 header");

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
            success &= Expect(migrated.initialize() && HasMagic(path, "PQCDB006") &&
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

        // Approved browsers
        {
            const fs::path path = testRoot / "browsers.pqc";
            EncryptedDatabase vault(path.string(), password);
            auto entry = MakeEntry("ana");
            success &= Expect(vault.initialize() && vault.addEntry(entry), "create a vault");
            EncryptedDatabase::Browser browser;
            browser.name = "Test \"browser\"";
            browser.token_hash = std::string(64, 'a');
            browser.created_at = "100";

            const auto before = ReadAll(path);
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!vault.addBrowser(browser) && browser.id.empty() &&
                              vault.listBrowsers().empty() && ReadAll(path) == before,
                              "an approval that cannot be saved is not kept");
            for (const auto& [name, hash, date] :
                 {std::array<std::string, 3>{"", browser.token_hash, "100"},
                  {"a\nb", browser.token_hash, "100"},
                  {std::string(65, 'n'), browser.token_hash, "100"},
                  {"n", "", "100"}, {"n", std::string(63, 'a'), "100"},
                  {"n", std::string(64, 'A'), "100"}, {"n", browser.token_hash, ""},
                  {"n", browser.token_hash, "-1"}}) {
                EncryptedDatabase::Browser invalid{"", name, hash, date};
                success &= Expect(!vault.addBrowser(invalid), "refuse an invalid browser");
            }
            success &= Expect(vault.addBrowser(browser) && browser.id.size() == 32,
                              "approve a browser");

            const fs::path backup = testRoot / "browsers.pqcbak";
            success &= Expect(vault.exportBackup(backup.string(), "recovery key"),
                              "export a vault with a browser");
            EncryptedDatabase other((testRoot / "other.pqc").string(), password);
            success &= Expect(other.initialize() &&
                              other.importBackup(backup.string(), "recovery key") &&
                              other.listEntries().size() == 1 && other.listBrowsers().empty(),
                              "a backup holds no approvals");

            const std::string newPassword = "another master password";
            success &= Expect(vault.changeMasterPassword(password, newPassword),
                              "change the master password of a vault with a browser");
            EncryptedDatabase reopened(path.string(), newPassword);
            success &= Expect(reopened.initialize() && reopened.listBrowsers().size() == 1 &&
                              reopened.listBrowsers()[0].id == browser.id &&
                              reopened.listBrowsers()[0].name == browser.name &&
                              reopened.listBrowsers()[0].token_hash == browser.token_hash &&
                              reopened.listEntries().size() == 1,
                              "an approval lasts after a restart and is not an entry");
            EncryptedDatabase::Browser second = browser;
            success &= Expect(reopened.addBrowser(second), "approve a second browser");
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!reopened.removeBrowser(browser.id) &&
                              reopened.listBrowsers().size() == 2,
                              "a revocation that cannot be saved is reported");
            success &= Expect(reopened.removeBrowser(browser.id) &&
                              !reopened.removeBrowser(browser.id) &&
                              !reopened.removeBrowser(entry.id) &&
                              reopened.importBackup(backup.string(), "recovery key") &&
                              reopened.listBrowsers().size() == 1 &&
                              reopened.listBrowsers()[0].id == second.id,
                              "a restore keeps approvals and does not undo a revocation");
            EncryptedDatabase again(path.string(), newPassword);
            success &= Expect(again.initialize() && again.listBrowsers().size() == 1,
                              "a revocation lasts after a restart");
            again.lock();
            success &= Expect(again.listBrowsers().empty() && !again.addBrowser(second) &&
                              !again.removeBrowser(second.id), "no approvals while locked");
        }

        // PQCDB004 differs only by the approved browsers.
        {
            const std::string id(32, 'b');
            SimpleJSON record;
            for (const char* field : {"title", "username", "email", "origins",
                                      "unconfirmed_address", "notes", "password",
                                      "encrypted_password", "salt", "created_at", "last_used"}) {
                record[field] = std::string("value-") + field;
            }
            record["origins"] = "https://example.test";
            SimpleJSON root = OlderRoot("4.0");
            root["entry_" + id] = record.toEscapedString();
            const fs::path path = testRoot / "previous.pqc";
            success &= Expect(LegacyFixture::WriteContainer(
                                  path, "PQCDB004", 4, password,
                                  LegacyFixture::Bytes("PQCDBJSON4\n" + root.toEscapedString()),
                                  131072), "create PQCDB004");
            const auto previousBytes = ReadAll(path);
            EncryptedDatabase wrong(path.string(), "wrong password");
            success &= Expect(!wrong.initialize() && ReadAll(path) == previousBytes,
                              "wrong password does not migrate PQCDB004");
            {
                AtomicFile::Testing::FailNextWriteBeforeReplace();
                EncryptedDatabase interrupted(path.string(), password);
                success &= Expect(interrupted.initialize() && ReadAll(path) == previousBytes &&
                                  interrupted.listEntries().size() == 1,
                                  "interrupted migration keeps PQCDB004 usable");
            }
            EncryptedDatabase migrated(path.string(), password);
            success &= Expect(migrated.initialize() && HasMagic(path, "PQCDB006") &&
                              !fs::exists(path.string() + ".recovery"), "migrate PQCDB004");
            const auto migratedBytes = ReadAll(path);
            EncryptedDatabase reader(path.string(), password);
            EncryptedDatabase::Entry entry;
            success &= Expect(reader.initialize() && ReadAll(path) == migratedBytes &&
                              reader.getEntry(id, entry) && entry.title == "value-title" &&
                              entry.username == "value-username" &&
                              entry.email == "value-email" && entry.notes == "value-notes" &&
                              entry.password == "value-password" &&
                              entry.encrypted_password == "value-encrypted_password" &&
                              entry.salt == "value-salt" &&
                              entry.unconfirmed_address == "value-unconfirmed_address" &&
                              entry.created_at == "value-created_at" &&
                              entry.last_used == "value-last_used" &&
                              entry.origins == std::vector<std::string>{"https://example.test"},
                              "keep every field and the identifier from PQCDB004");

            SimpleJSON browser;
            browser["name"] = "n";
            browser["token_hash"] = std::string(64, 'a');
            browser["created_at"] = "1";
            root["browser_" + id] = browser.toEscapedString();
            success &= Expect(LegacyFixture::WriteContainer(
                                  path, "PQCDB004", 4, password,
                                  LegacyFixture::Bytes("PQCDBJSON4\n" + root.toEscapedString()),
                                  131072), "create PQCDB004 with a browser");
            EncryptedDatabase mixed(path.string(), password);
            success &= Expect(!mixed.initialize(), "PQCDB004 cannot hold approvals");

            const auto opens = [&](const SimpleJSON& content) {
                EncryptedDatabase vault(path.string(), password);
                return LegacyFixture::WriteContainer(
                           path, "PQCDB006", 6, password,
                           LegacyFixture::Bytes("PQCDBJSON6\n" + content.toEscapedString()),
                           131072) && vault.initialize();
            };
            SimpleJSON content = OlderRoot("6.0");
            for (int i = 0; i < 16; ++i) {
                content["browser_" + std::string(31, 'c') + "0123456789abcdef"[i]] =
                    browser.toEscapedString();
            }
            success &= Expect(opens(content), "accept 16 browsers");
            EncryptedDatabase full(path.string(), password);
            EncryptedDatabase::Browser extra{"", "n", std::string(64, 'a'), "1"};
            success &= Expect(full.initialize() && !full.addBrowser(extra),
                              "refuse one more browser");
            content["browser_" + id] = browser.toEscapedString();
            success &= Expect(!opens(content), "refuse content with 17 browsers");
            content = OlderRoot("6.0");
            content["browser_x"] = browser.toEscapedString();
            success &= Expect(!opens(content), "refuse a browser with an invalid identifier");
            content.data.erase("browser_x");
            browser["token_hash"] = "";
            content["browser_" + id] = browser.toEscapedString();
            success &= Expect(!opens(content), "refuse a browser without a token hash");
            browser["token_hash"] = std::string(64, 'a');
            browser["extra"] = "x";
            content["browser_" + id] = browser.toEscapedString();
            success &= Expect(!opens(content), "refuse a browser with an unknown field");
        }

        // Payment cards
        {
            const fs::path path = testRoot / "cards.pqc";
            EncryptedDatabase vault(path.string(), password);
            auto entry = MakeEntry("ana");
            EncryptedDatabase::Browser browser{"", "n", std::string(64, 'a'), "1"};
            success &= Expect(vault.initialize() && vault.addEntry(entry) &&
                              vault.addBrowser(browser), "create a vault for cards");
            auto card = MakeCard("Personal");
            const auto before = ReadAll(path);
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!vault.addCard(card) && card.id.empty() && vault.listCards().empty() &&
                              ReadAll(path) == before, "a card that cannot be saved is not kept");

            const auto refused = [&](auto change) {
                auto invalid = MakeCard("Personal");
                change(invalid);
                return !vault.addCard(invalid) &&
                       EncryptedDatabase::normalizeCard(invalid) != nullptr;
            };
            for (const std::string number :
                 {"", "4242424242424241", "42424242424", "42424242424242424242",
                  "4242x4242424242424", "4242\n424242424242", "0x4242424242424242"}) {
                success &= Expect(refused([&](auto& c) { c.number = number; }),
                                  "refuse card number: " + number);
            }
            for (const std::string month : {"", "0", "00", "13", "8", "1a", " 8", "008"}) {
                success &= Expect(refused([&](auto& c) { c.exp_month = month; }),
                                  "refuse month: " + month);
            }
            for (const std::string year : {"", "31", "1999", "2100", "20x1", "20311"}) {
                success &= Expect(refused([&](auto& c) { c.exp_year = year; }),
                                  "refuse year: " + year);
            }
            success &= Expect(refused([](auto& c) { c.label.clear(); }) &&
                              refused([](auto& c) { c.label = "a\nb"; }) &&
                              refused([](auto& c) { c.holder = "a\x01"; }) &&
                              refused([](auto& c) { c.notes = "a\x01"; }) &&
                              ReadAll(path) == before, "refuse invalid card fields");

            success &= Expect(vault.addCard(card) && card.id.size() == 32 &&
                              card.number == "4242424242424242", "save a card");
            auto second = MakeCard("Business");
            second.holder.clear();
            second.number = "378282246310005"; // 15 digits
            success &= Expect(vault.addCard(second), "save a second card");

            EncryptedDatabase reader(path.string(), password);
            EncryptedDatabase::Card stored;
            success &= Expect(reader.initialize() && reader.getCard(card.id, stored) &&
                              stored.label == "Personal" && stored.holder == "TEST HOLDER" &&
                              stored.number == "4242424242424242" && stored.exp_month == "08" &&
                              stored.exp_year == "2031" && stored.notes == card.notes &&
                              stored.created_at == "100", "keep every field of a card");
            const auto cards = reader.listCards();
            success &= Expect(cards.size() == 2 && cards[0].label == "Business" &&
                              cards[0].last_digits == "0005" && cards[1].last_digits == "4242" &&
                              cards[1].id == card.id && reader.listEntries().size() == 1 &&
                              reader.listBrowsers().size() == 1 &&
                              reader.getStatistics()["Payment Cards"] == "2" &&
                              reader.getStatistics()["Total Entries"] == "1",
                              "cards are listed apart from entries");
            success &= Expect(!reader.getEntry(card.id, loaded) &&
                              !reader.getCard(entry.id, stored) && !reader.deleteCard(entry.id) &&
                              !reader.deleteEntry(card.id), "a card is not an entry");

            auto edited = card;
            edited.label = "Renamed";
            edited.number = "5555 5555 5555 4444";
            const auto beforeEdit = ReadAll(path);
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!reader.updateCard(edited) && ReadAll(path) == beforeEdit &&
                              reader.getCard(card.id, stored) && stored.label == "Personal",
                              "interrupted edit keeps the card");
            AtomicFile::Testing::FailNextWriteBeforeReplace();
            success &= Expect(!reader.deleteCard(card.id) && ReadAll(path) == beforeEdit &&
                              reader.getCard(card.id, stored), "interrupted delete keeps the card");
            auto unknown = edited;
            unknown.id = std::string(32, 'a');
            success &= Expect(!reader.updateCard(unknown) && reader.updateCard(edited) &&
                              reader.getCard(card.id, stored) &&
                              stored.number == "5555555555554444" && stored.label == "Renamed",
                              "edit only a card that exists");

            const std::string newPassword = "another master password";
            success &= Expect(reader.changeMasterPassword(password, newPassword) &&
                              reader.deleteCard(second.id) && !reader.deleteCard(second.id),
                              "rekey and delete a card");
            EncryptedDatabase again(path.string(), newPassword);
            success &= Expect(again.initialize() && again.listCards().size() == 1 &&
                              again.getCard(card.id, stored) && stored.label == "Renamed",
                              "cards last after a new master password");
            again.lock();
            success &= Expect(again.listCards().empty() && !again.getCard(card.id, stored) &&
                              !again.addCard(second) && !again.updateCard(edited) &&
                              !again.deleteCard(card.id), "no cards while locked");
        }

        // PQCDB005 differs only by the cards.
        {
            const std::string id(32, 'd');
            SimpleJSON card;
            card["label"] = "Card";
            card["holder"] = "";
            card["number"] = "4242424242424242";
            card["exp_month"] = "08";
            card["exp_year"] = "2031";
            card["notes"] = "";
            card["created_at"] = "1";
            SimpleJSON browser;
            browser["name"] = "n";
            browser["token_hash"] = std::string(64, 'a');
            browser["created_at"] = "1";
            SimpleJSON entry;
            for (const char* field : {"title", "username", "email", "origins",
                                      "unconfirmed_address", "notes", "password",
                                      "encrypted_password", "salt", "created_at", "last_used"}) {
                entry[field] = std::string("value-") + field;
            }
            const fs::path path = testRoot / "version5.pqc";
            const auto write = [&](const SimpleJSON& content, int version) {
                const std::string digit = std::to_string(version);
                return LegacyFixture::WriteContainer(
                    path, "PQCDB00" + digit, static_cast<std::uint32_t>(version), password,
                    LegacyFixture::Bytes("PQCDBJSON" + digit + "\n" + content.toEscapedString()),
                    131072);
            };
            SimpleJSON root = OlderRoot("5.0");
            root["entry_" + id] = entry.toEscapedString();
            root["browser_" + id] = browser.toEscapedString();
            success &= Expect(write(root, 5), "create PQCDB005");
            const auto previousBytes = ReadAll(path);
            EncryptedDatabase wrong(path.string(), "wrong password");
            success &= Expect(!wrong.initialize() && ReadAll(path) == previousBytes,
                              "wrong password does not migrate PQCDB005");
            {
                AtomicFile::Testing::FailNextWriteBeforeReplace();
                EncryptedDatabase interrupted(path.string(), password);
                success &= Expect(interrupted.initialize() && ReadAll(path) == previousBytes &&
                                  interrupted.listEntries().size() == 1,
                                  "interrupted migration keeps PQCDB005 usable");
            }
            EncryptedDatabase migrated(path.string(), password);
            success &= Expect(migrated.initialize() && HasMagic(path, "PQCDB006") &&
                              !fs::exists(path.string() + ".recovery"), "migrate PQCDB005");
            const auto migratedBytes = ReadAll(path);
            EncryptedDatabase reader(path.string(), password);
            success &= Expect(reader.initialize() && ReadAll(path) == migratedBytes &&
                              reader.getEntry(id, loaded) && loaded.title == "value-title" &&
                              loaded.password == "value-password" &&
                              loaded.notes == "value-notes" && reader.listBrowsers().size() == 1 &&
                              reader.listBrowsers()[0].id == id && reader.listCards().empty(),
                              "keep entries and approvals from PQCDB005");
            auto tampered = previousBytes;
            tampered.back() ^= 0x01;
            success &= Expect(LegacyFixture::Write(path, tampered), "tamper PQCDB005");
            EncryptedDatabase modified(path.string(), password);
            success &= Expect(!modified.initialize() && ReadAll(path) == tampered,
                              "modified PQCDB005 is rejected and not migrated");

            root["card_" + id] = card.toEscapedString();
            success &= Expect(write(root, 5), "create PQCDB005 with a card");
            EncryptedDatabase mixed(path.string(), password);
            success &= Expect(!mixed.initialize(), "PQCDB005 cannot hold cards");

            const auto opens = [&](const SimpleJSON& content) {
                EncryptedDatabase vault(path.string(), password);
                return write(content, 6) && vault.initialize();
            };
            SimpleJSON content = OlderRoot("6.0");
            for (int i = 0; i < 50; ++i) {
                content["card_" + std::string(30, 'c') + std::to_string(10 + i)] =
                    card.toEscapedString();
            }
            success &= Expect(opens(content), "accept 50 cards");
            EncryptedDatabase full(path.string(), password);
            auto extra = MakeCard("Extra");
            success &= Expect(full.initialize() && !full.addCard(extra), "refuse one more card");
            content["card_" + id] = card.toEscapedString();
            success &= Expect(!opens(content), "refuse content with 51 cards");

            const auto opensCard = [&](const std::string& key, const SimpleJSON& record) {
                SimpleJSON single = OlderRoot("6.0");
                single[key] = record.toEscapedString();
                return opens(single);
            };
            success &= Expect(opensCard("card_" + id, card) && !opensCard("card_x", card),
                              "refuse a card with an invalid identifier");
            for (const auto& [field, value] :
                 {std::pair<const char*, const char*>{"label", ""}, {"number", "4242"},
                  {"number", "4242 4242 4242 4242"}, {"exp_month", "13"}, {"exp_year", "31"},
                  {"created_at", ""}, {"cvv", "123"}}) {
                auto invalid = card;
                invalid[field] = value;
                success &= Expect(!opensCard("card_" + id, invalid),
                                  std::string("refuse a stored card with a wrong ") + field);
            }
            card.data.erase("holder");
            success &= Expect(!opensCard("card_" + id, card), "refuse a card without a field");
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
            success &= Expect(reader.initialize() && HasMagic(path, "PQCDB006") &&
                              reader.listEntries().size() == 1,
                              "rewrite plaintext database as PQCDB006");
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
        SimpleJSON root = OlderRoot("6.0");
        const std::string validRoot = root.toEscapedString();
        root["entry_" + std::string(32, 'a')] = "{}";
        const std::string badEntry = root.toEscapedString();
        root.data.erase("entry_" + std::string(32, 'a'));
        root["user_old"] = "{}";
        const std::string badKey = root.toEscapedString();
        for (const std::string& text :
             {"PQCDBJSON6\n" + badEntry, "PQCDBJSON6\n" + badKey, "PQCDBJSON3\n" + validRoot,
              validRoot, "PQCDBJSON6\n" + validRoot + " ",
              "PQCDBJSON6\n" + OlderRoot("3.0").toEscapedString(), std::string("PQCDBJSON6\n"),
              "PQCDBJSON4\n" + validRoot}) {
            const fs::path path = testRoot / "malformed.pqc";
            success &= Expect(LegacyFixture::WriteContainer(path, "PQCDB006", 6, password,
                                                            LegacyFixture::Bytes(text), 131072),
                              "create malformed PQCDB006");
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
