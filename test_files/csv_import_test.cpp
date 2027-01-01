// Import of passwords exported by browsers. Only synthetic data is used.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "AtomicFile.h"
#include "CsvImport.h"

using CsvImport::Kind;
using CsvImport::Row;

namespace {

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

const std::string HEADER = "name,url,username,password,note\n";

} // namespace

int main() {
    namespace fs = std::filesystem;
    const fs::path directory = fs::temp_directory_path() /
        ("pqcwallet-csv-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(directory);
    {
        const std::string vaultPath = (directory / "vault.pqc").string();
        EncryptedDatabase vault(vaultPath, "Synthetic-Master");
        EncryptedDatabase::Entry saved;
        saved.title = "Saved";
        saved.username = "ana";
        saved.password = "old-password";
        saved.notes = "saved note";
        saved.origins = {"https://one.test", "https://two.test"};
        EncryptedDatabase::Entry verifier;
        verifier.title = "Old";
        verifier.username = "old";
        verifier.origins = {"https://old.test"};
        // SHA-256("secret" + "salt")
        verifier.encrypted_password =
            "f84fa2149dbb62ed4e0cf1f550d2949b33a6513d3a7707e08502511c79ccb0ee";
        verifier.salt = "salt";
        Check(vault.initialize() && vault.addEntry(saved) && vault.addEntry(verifier),
              "synthetic vault created");

        std::vector<Row> rows;
        std::string error;
        const auto parse = [&](const std::string& text) {
            error.clear();
            return CsvImport::Parse(text, vault, rows, error);
        };

        // Chrome and Brave
        Check(parse("\xef\xbb\xbf" + HEADER +
                    "site.test,https://site.test/login?x=1,ana,\"p,\"\"q\"\"\nr\",\"a\r\nb\"\r\n"
                    "one.test,https://one.test/,ana,old-password,\n"
                    "two.test,https://two.test/,ana,new-password,\n"
                    "old.test,https://old.test/,old,secret,\n"
                    ",http://plain.test/,ana,p1,\n"
                    "App,android://hash@com.app/,ana,p2,\n"
                    "site.test,https://site.test/other,ana,another,\n"
                    "site.test,https://site.test/other,ana,another,\n"
                    "nobody.test,https://nobody.test/,,p3,\n"
                    "empty.test,https://empty.test/,ana,,\n"
                    ",https://titled.test/,maria,p4,"), "Chrome file with every kind of row");
        const std::vector<Kind> kinds = {Kind::Invalid, Kind::Duplicate, Kind::Conflict,
            Kind::Conflict, Kind::New, Kind::New, Kind::New, Kind::Duplicate, Kind::Invalid,
            Kind::Invalid, Kind::New};
        bool matches = rows.size() == kinds.size();
        for (std::size_t i = 0; matches && i < kinds.size(); ++i) {
            matches = rows[i].kind == kinds[i] && rows[i].selected == (kinds[i] == Kind::New);
            if (!matches) std::cout << "  row " << i << std::endl;
        }
        Check(matches, "only new logins are selected; a password with a line break is refused");
        if (rows.size() == kinds.size()) {
            Check(rows[0].entry.password == "p,\"q\"\nr" && rows[0].entry.notes == "a\nb",
                  "quotes, commas and line breaks are read");
            Check(rows[4].entry.origins.empty() &&
                      rows[4].entry.unconfirmed_address == "http://plain.test/" &&
                      rows[5].entry.unconfirmed_address == "android://hash@com.app/" &&
                      rows[5].entry.title == "App",
                  "apps and addresses without https need confirmation");
            Check(rows[10].entry.title == "titled.test", "a missing name uses the website");
        }

        const auto before = vault.listEntries().size();
        rows[2].selected = rows[3].selected = true;
        rows[1].selected = true; // Must have no effect
        AtomicFile::Testing::FailNextWriteBeforeReplace();
        Check(!CsvImport::Save(vault, rows) && vault.listEntries().size() == before,
              "an interrupted import changes nothing");
        EncryptedDatabase::Entry entry;
        Check(vault.getEntry(saved.id, entry) && entry.password == "old-password",
              "an interrupted import keeps the old password");
        Check(CsvImport::Save(vault, rows), "import saved");
        EncryptedDatabase reopened(vaultPath, "Synthetic-Master");
        Check(reopened.initialize() && reopened.listEntries().size() == before + 4,
              "every selected login is in the vault after a restart");
        Check(reopened.getEntry(saved.id, entry) && entry.password == "new-password" &&
                  entry.notes == "saved note" && entry.title == "Saved" &&
                  entry.origins.size() == 2, "a conflict replaces only the password");
        Check(reopened.getEntry(verifier.id, entry) && entry.password == "secret" &&
                  entry.encrypted_password.empty(), "an older entry receives its password");

        // One entry of the vault with two addresses
        Check(parse(HEADER + "a,https://one.test/,ana,x1,\nb,https://two.test/,ana,x2,\n"
                             "c,https://two.test/,ana,x1,\n") &&
                  rows[0].kind == Kind::Conflict && rows[1].kind == Kind::Repeated &&
                  rows[1].entry.id.empty() && rows[2].kind != Kind::Conflict,
              "one entry is never replaced twice");
        for (auto& row : rows) row.selected = true;
        Check(CsvImport::Save(vault, rows), "  and the selection can be saved");

        // Firefox
        Check(parse("\"url\",\"username\",\"password\",\"httpRealm\",\"formActionOrigin\",\"guid\","
                    "\"timeCreated\",\"timeLastUsed\",\"timePasswordChanged\"\r\n"
                    "\"https://fox.test\",\"ana\",\"p\",,\"https://fox.test\",\"{1}\","
                    "\"1700000000123\",\"1700000001123\",\"1700000000123\"\r\n") &&
                  rows.size() == 1 && rows[0].kind == Kind::New &&
                  rows[0].entry.created_at == "1700000000" &&
                  rows[0].entry.last_used == "1700000001" && rows[0].entry.title == "fox.test",
              "Firefox file");

        // Damaged files
        const std::string good = HEADER + "a,https://a.test/,ana,visible-password,\n";
        for (const auto& [name, text] : std::vector<std::pair<std::string, std::string>>{
                 {"empty", ""}, {"header only", HEADER}, {"no header", "a,https://a.test/,u,p,\n"},
                 {"repeated column", "url,username,password,password\na,b,c,d\n"},
                 {"missing column", good + "a,https://b.test/,u,p\n"},
                 {"extra column", good + "a,https://b.test/,u,p,n,x\n"},
                 {"open quote", good + "a,https://b.test/,u,\"p,\n"},
                 {"text after a quote", good + "a,https://b.test/,u,\"p\"x,\n"},
                 {"quote inside a field", good + "a,https://b.test/,u,p\"q,\n"},
                 {"lone carriage return", good + "a,https://b.test/,u,p,\rb\n"},
                 {"invalid UTF-8", good + "a,https://b.test/,u,\xff\xfe,\n"},
                 {"surrogate in UTF-8", good + "a,https://b.test/,u,\xed\xa0\x80,\n"},
                 {"many columns", std::string(5000, ',') + "\n"}}) {
            Check(!parse(text) && rows.empty() && !error.empty() &&
                      error.find("visible-password") == std::string::npos, "refused: " + name);
        }
        parse(good + "a,https://b.test/,u,\"p\nq\",\na,https://b.test/,u\n");
        Check(error.find("line 5") != std::string::npos, "the error names the line: " + error);
        Check(parse(HEADER + "a,https://z.test/,ana,nul" + std::string(1, '\0') + ",\n") &&
                  rows[0].kind == Kind::Invalid, "control characters cannot be imported");
        std::string many = HEADER;
        for (std::size_t i = 0; i < CsvImport::MAX_ROWS; ++i) {
            many += "a,https://s" + std::to_string(i) + ".test/,ana,p,\n";
        }
        Check(parse(many) && rows.size() == CsvImport::MAX_ROWS, "the largest number of rows");
        Check(!parse(many + "a,https://last.test/,ana,p,\n") && rows.empty(),
              "one more row is refused");

        // Files
        const fs::path file = directory / "passwords.csv";
        std::ofstream(file) << good;
        Check(CsvImport::ReadFile(file, vault, rows, error) && rows.size() == 1, "file read");
        Check(!CsvImport::ReadFile(directory, vault, rows, error) &&
                  !CsvImport::ReadFile(directory / "missing.csv", vault, rows, error),
              "a directory or a missing file is refused");
        fs::resize_file(file, CsvImport::MAX_FILE_BYTES + 1);
        Check(!CsvImport::ReadFile(file, vault, rows, error), "a huge file is refused");
        vault.lock();
        Check(!parse(good), "nothing is read for a locked vault");
    }
    fs::remove_all(directory);
    std::cout << (failures == 0 ? "All CSV import tests passed" : "Some tests FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
