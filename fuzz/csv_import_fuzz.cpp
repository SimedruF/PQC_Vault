#include "CsvImport.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "WebOrigin.h"

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

// A synthetic vault, so that rows can also be duplicates and conflicts. Its file is
// removed at once; Parse() needs only what is in memory.
const EncryptedDatabase& Vault() {
    static const auto vault = [] {
        const auto directory = std::filesystem::temp_directory_path() /
            ("pqcwallet-csv-fuzz-" + std::to_string(getpid()));
        std::filesystem::create_directories(directory);
        auto opened = std::make_unique<EncryptedDatabase>((directory / "vault.pqc").string(),
                                                          "Synthetic-Master");
        EncryptedDatabase::Entry entry;
        entry.title = "Saved";
        entry.username = "ana";
        entry.password = "one";
        entry.origins = {"https://one.test", "https://two.test"};
        Require(opened->initialize() && opened->addEntry(entry));
        std::filesystem::remove_all(directory);
        return opened;
    }();
    return *vault;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using CsvImport::Kind;
    const std::string text(reinterpret_cast<const char*>(data), size);
    std::vector<CsvImport::Row> rows;
    std::string error;
    if (!CsvImport::Parse(text, Vault(), rows, error)) {
        Require(rows.empty() && !error.empty() && error.size() < 200);
        return 0;
    }
    Require(rows.size() <= CsvImport::MAX_ROWS);
    for (const auto& row : rows) {
        // Only new logins are selected without the user.
        Require(row.selected == (row.kind == Kind::New));
        if (!row.canImport()) {
            continue;
        }
        Require(!row.entry.username.empty() && !row.entry.password.empty());
        EncryptedDatabase::Entry saved;
        Require((row.kind == Kind::Conflict) ==
                (!row.entry.id.empty() && Vault().getEntry(row.entry.id, saved)));
        for (const auto& origin : row.entry.origins) {
            std::string normal;
            Require(WebOrigin::Normalize(origin, normal) && normal == origin);
        }
    }
    return 0;
}
