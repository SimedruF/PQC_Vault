#include "CsvImport.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>

#include "SecureMemory.h"
#include "WebOrigin.h"

namespace {

using Entry = EncryptedDatabase::Entry;
using Fields = std::vector<std::string>;

constexpr std::size_t MAX_COLUMNS = 32;
constexpr std::size_t MAX_TEXT = 1024;
constexpr std::size_t MAX_PASSWORD = 4096;
constexpr std::size_t MAX_ADDRESS = 2048;
constexpr std::size_t MAX_NOTES = 64U * 1024U;

void Cleanse(Fields& fields) {
    for (auto& field : fields) {
        SecureMemory::Cleanse(field);
    }
    fields.clear();
}

bool IsUtf8(const std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t size = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2
                               : lead >= 0xe0 && lead < 0xf0 ? 3
                               : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        if (size == 0 || size > text.size() - i) {
            return false;
        }
        std::uint32_t value = size == 1 ? lead : lead & (0x7fU >> size);
        for (std::size_t j = 1; j < size; ++j) {
            const auto next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xc0U) != 0x80U) {
                return false;
            }
            value = (value << 6U) | (next & 0x3fU);
        }
        if ((size == 3 && value < 0x800) || (size == 4 && (value < 0x10000 || value > 0x10ffff)) ||
            (value >= 0xd800 && value < 0xe000)) {
            return false;
        }
        i += size;
    }
    return true;
}

// Reads records as described by RFC 4180. Anything ambiguous is an error, because a
// misplaced quote would shift a password into another column.
class Reader {
public:
    explicit Reader(const std::string& text) : text_(text) {
        if (text_.compare(0, 3, "\xef\xbb\xbf") == 0) {
            position_ = 3;
        }
    }

    std::size_t line() const { return line_; }

    // False at the end of the text or after an error.
    bool next(Fields& fields) {
        Cleanse(fields);
        if (failed_ || position_ >= text_.size()) {
            return false;
        }
        while (fields.size() < MAX_COLUMNS) {
            std::string& field = fields.emplace_back();
            if (!(peek() == '"' ? readQuoted(field) : readPlain(field))) {
                break;
            }
            const int separator = peek();
            if (separator == ',') {
                ++position_;
                continue;
            }
            if (separator == '\r') {
                ++position_;
                if (peek() != '\n') {
                    break;
                }
            }
            if (separator != END) {
                ++position_;
                ++line_;
            }
            return true;
        }
        failed_ = true;
        return false;
    }
    bool failed() const { return failed_; }

private:
    static constexpr int END = -1;
    int peek() const {
        return position_ < text_.size() ? static_cast<unsigned char>(text_[position_]) : END;
    }

    bool readPlain(std::string& field) {
        const std::size_t end = std::min(text_.find_first_of(",\r\n\"", position_), text_.size());
        field.assign(text_, position_, end - position_);
        position_ = end;
        return peek() != '"';
    }

    bool readQuoted(std::string& field) {
        // Reserved at once, so that growing does not leave copies of a password behind.
        std::size_t size = 0;
        std::size_t end = position_ + 1;
        for (;; ++end, ++size) {
            if (end >= text_.size()) {
                return false;
            }
            if (text_[end] == '"') {
                if (end + 1 >= text_.size() || text_[end + 1] != '"') {
                    break;
                }
                ++end;
            }
        }
        field.reserve(size);
        for (++position_; position_ < end; ++position_) {
            field += text_[position_];
            position_ += text_[position_] == '"' ? 1 : 0;
            line_ += field.back() == '\n' ? 1 : 0;
        }
        ++position_;
        const int after = peek();
        return after == ',' || after == '\r' || after == '\n' || after == END;
    }

    const std::string& text_;
    std::size_t position_ = 0;
    std::size_t line_ = 1;
    bool failed_ = false;
};

struct Columns {
    std::map<std::string, std::size_t> index;

    std::string get(const Fields& fields, const char* name) const {
        const auto found = index.find(name);
        return found == index.end() ? std::string() : fields[found->second];
    }
};

// Firefox writes milliseconds.
std::string Seconds(const std::string& milliseconds, const std::string& otherwise) {
    return milliseconds.size() > 3 && milliseconds.size() <= 14 &&
                   milliseconds.find_first_not_of("0123456789") == std::string::npos
               ? milliseconds.substr(0, milliseconds.size() - 3)
               : otherwise;
}

Entry ReadEntry(const Fields& fields, const Columns& columns, const std::string& now) {
    Entry entry;
    const std::string address = columns.get(fields, "url");
    std::string origin;
    if (WebOrigin::Normalize(address, origin)) {
        entry.origins.push_back(origin);
    } else {
        entry.unconfirmed_address = address; // For example an Android app or http
    }
    entry.title = columns.get(fields, "name");
    entry.username = columns.get(fields, "username");
    if (entry.title.empty()) {
        entry.title = !origin.empty()  ? WebOrigin::DisplayHost(origin)
                      : !address.empty() ? address : entry.username;
    }
    entry.password = columns.get(fields, "password");
    entry.notes = columns.get(fields, "note");
    entry.notes.erase(std::remove(entry.notes.begin(), entry.notes.end(), '\r'),
                      entry.notes.end());
    entry.created_at = Seconds(columns.get(fields, "timecreated"), now);
    entry.last_used = Seconds(columns.get(fields, "timelastused"), "Never");
    return entry;
}

bool IsValid(const Entry& entry) {
    using Database = EncryptedDatabase;
    return !entry.username.empty() && !entry.password.empty() &&
           entry.username.size() <= MAX_TEXT && entry.title.size() <= MAX_TEXT &&
           entry.password.size() <= MAX_PASSWORD && entry.notes.size() <= MAX_NOTES &&
           entry.unconfirmed_address.size() <= MAX_ADDRESS &&
           Database::isStorableField(entry.username) && Database::isStorableField(entry.title) &&
           Database::isStorableField(entry.password) &&
           Database::isStorableField(entry.unconfirmed_address) &&
           Database::isStorableText(entry.notes);
}

// The same account has the same address and username.
std::string AccountKey(const std::string& address, const std::string& username) {
    return address + '\n' + username;
}

} // namespace

bool CsvImport::Parse(const std::string& text, const EncryptedDatabase& database,
                      std::vector<Row>& rows, std::string& error) {
    rows.clear();
    if (!database.isUnlocked()) {
        error = "The vault is locked.";
        return false;
    }
    if (text.size() > MAX_FILE_BYTES || !IsUtf8(text)) {
        error = "This is not a CSV file with passwords: it is too large or not UTF-8 text.";
        return false;
    }

    Reader reader(text);
    Fields fields;
    Columns columns;
    if (reader.next(fields)) {
        for (std::size_t i = 0; i < fields.size(); ++i) {
            std::string name = fields[i];
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
                return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            });
            if (!columns.index.emplace(name, i).second) {
                columns.index.clear();
                break;
            }
        }
    }
    if (columns.index.count("url") == 0 || columns.index.count("username") == 0 ||
        columns.index.count("password") == 0) {
        Cleanse(fields);
        error = "The first line must name the columns url, username and password, as in the "
                "files exported by Chrome, Brave and Firefox.";
        return false;
    }
    const std::size_t width = fields.size();

    std::map<std::string, std::vector<std::string>> saved;
    for (const auto& summary : database.listEntries()) {
        for (const auto& origin : summary.origins) {
            saved[AccountKey(origin, summary.username)].push_back(summary.id);
        }
        if (!summary.unconfirmed_address.empty()) {
            saved[AccountKey(summary.unconfirmed_address, summary.username)].push_back(summary.id);
        }
    }
    std::map<std::string, std::vector<std::size_t>> seen;
    std::map<std::string, std::size_t> replaced; // Entry of the vault -> row
    const std::string now = std::to_string(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));

    std::size_t line = reader.line();
    for (; reader.next(fields); line = reader.line()) {
        if (fields.size() == 1 && fields[0].empty()) {
            continue;
        }
        if (fields.size() != width || rows.size() == MAX_ROWS) {
            break;
        }
        Row row{Kind::New, ReadEntry(fields, columns, now)};
        if (!IsValid(row.entry)) {
            row.kind = Kind::Invalid;
        } else {
            const std::string key = AccountKey(
                row.entry.origins.empty() ? row.entry.unconfirmed_address : row.entry.origins[0],
                row.entry.username);
            const auto inVault = saved.find(key);
            if (inVault != saved.end()) {
                row.kind = Kind::Conflict;
                row.entry.id = inVault->second.front();
                for (const auto& id : inVault->second) {
                    Entry existing;
                    if (database.getEntry(id, existing) && existing.hasRecoverablePassword() &&
                        database.verifyPassword(id, row.entry.password)) {
                        row.kind = Kind::Duplicate;
                    }
                }
            }
            auto& earlier = seen[key];
            for (const std::size_t other : earlier) {
                if (rows[other].entry.password == row.entry.password) {
                    row.kind = Kind::Duplicate;
                } else if (row.kind != Kind::Duplicate) {
                    row.kind = Kind::Repeated;
                }
            }
            if (row.kind == Kind::Repeated) {
                row.entry.id.clear(); // Saved as another entry, if the user wants it
            }
            if (row.kind == Kind::Conflict) {
                // An entry with several addresses can match more than one account.
                const auto [other, first] = replaced.emplace(row.entry.id, rows.size());
                if (!first) {
                    const bool same =
                        rows[other->second].entry.password == row.entry.password;
                    row.kind = same ? Kind::Duplicate : Kind::Repeated;
                    row.entry.id.clear();
                }
            }
            earlier.push_back(rows.size());
        }
        row.selected = row.kind == Kind::New;
        rows.push_back(row);
    }
    const bool complete = !reader.failed() && fields.empty();
    Cleanse(fields);
    if (!complete) {
        error = rows.size() == MAX_ROWS
            ? "The file has more than " + std::to_string(MAX_ROWS) + " passwords."
            : "The file is damaged at line " + std::to_string(line) + ". Nothing was imported.";
        rows.clear();
        return false;
    }
    if (rows.empty()) {
        error = "The file has no passwords.";
        return false;
    }
    return true;
}

bool CsvImport::ReadFile(const std::filesystem::path& file, const EncryptedDatabase& database,
                         std::vector<Row>& rows, std::string& error) {
    rows.clear();
    std::error_code failure;
    std::uintmax_t size = 0;
    if (std::filesystem::is_regular_file(file, failure)) {
        size = std::filesystem::file_size(file, failure);
    }
    if (failure || size == 0 || size > MAX_FILE_BYTES) {
        error = "The file cannot be read, is empty or is larger than 16 MiB.";
        return false;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    SecureMemory::ScopedCleanse guard(text);
    std::ifstream input;
    input.rdbuf()->pubsetbuf(nullptr, 0); // No second copy of the passwords in a buffer
    input.open(file, std::ios::binary);
    if (!input.read(text.data(), static_cast<std::streamsize>(text.size()))) {
        error = "The file cannot be read.";
        return false;
    }
    return Parse(text, database, rows, error);
}

bool CsvImport::Save(EncryptedDatabase& database, const std::vector<Row>& rows) {
    std::vector<Entry> entries;
    for (const auto& row : rows) {
        if (!row.selected || !row.canImport()) {
            continue;
        }
        if (row.kind != Kind::Conflict) {
            entries.push_back(row.entry);
            continue;
        }
        Entry existing;
        if (!database.getEntry(row.entry.id, existing)) {
            return false;
        }
        SecureMemory::Cleanse(existing.password);
        existing.password = row.entry.password;
        existing.encrypted_password.clear();
        existing.salt.clear();
        entries.push_back(existing);
    }
    return !entries.empty() && database.saveEntries(entries);
}
