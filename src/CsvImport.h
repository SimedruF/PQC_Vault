#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "EncryptedDatabase.h"

// Passwords exported by Chrome, Brave, Edge or Firefox as a CSV file. Reading the file
// changes nothing; the user chooses the rows before Save().
namespace CsvImport {

constexpr std::size_t MAX_FILE_BYTES = 16U * 1024U * 1024U;
constexpr std::size_t MAX_ROWS = 20000;

enum class Kind {
    New,
    Duplicate, // The same login is in the vault or earlier in the file
    Conflict,  // The vault has another password for this account; entry.id is its entry
    Repeated,  // An earlier row of the file has another password for this account
    Invalid    // Cannot be stored, for example without a username
};

struct Row {
    Kind kind;
    EncryptedDatabase::Entry entry;
    bool selected = false;

    bool canImport() const { return kind != Kind::Duplicate && kind != Kind::Invalid; }
};

// On failure, error explains what is wrong, with a line number and never with contents.
bool Parse(const std::string& text, const EncryptedDatabase& database, std::vector<Row>& rows,
           std::string& error);
bool ReadFile(const std::filesystem::path& file, const EncryptedDatabase& database,
              std::vector<Row>& rows, std::string& error);

// Saves the selected rows in one write, or none of them. A conflict replaces only the
// password of the saved entry.
bool Save(EncryptedDatabase& database, const std::vector<Row>& rows);

} // namespace CsvImport
