#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// A file of an archive. Inside an archive `data` holds the stored bytes, which are
// compressed when `method` says so; `size` is always the original size.
struct FileEntry {
    enum class Method : std::uint8_t { Stored = 0, Zstandard = 1 };

    std::string name;
    std::string path;
    std::vector<std::uint8_t> data;
    std::size_t size = 0;
    std::string timestamp;
    std::string hash;  // SHA-256 of the original bytes, as hex
    Method method = Method::Stored;
};

// The plaintext inside an archive container: its settings and its files.
// See documentation/ARCHIVE_FORMAT_V4.md.
namespace ArchiveContent {

enum class Compression : std::uint8_t { Off = 0, Fast = 1, Maximum = 2 };

// Shared with the thread that started a long operation.
struct Progress {
    std::atomic<bool> cancelled{false};
    std::atomic<std::uint64_t> done{0};
    std::atomic<std::uint64_t> total{0};
};

using Files = std::map<std::string, FileEntry>;

struct Contents {
    Compression compression = Compression::Fast;
    Files files;
};

constexpr std::uint64_t MAX_FILE_SIZE = 512ULL * 1024ULL * 1024ULL;
// Leaves room for the container header and tag below its limit of 1 GiB.
constexpr std::uint64_t MAX_ENCODED_SIZE = 1024ULL * 1024ULL * 1024ULL - 1024ULL;
constexpr std::uint32_t MAX_FILES = 1000;

// Sets data, size and method from the original bytes. A file that does not become
// smaller is stored unchanged. False if cancelled; the entry is then unchanged.
bool Pack(const std::vector<std::uint8_t>& original, Compression compression,
          FileEntry& entry, Progress* progress = nullptr);

// Recovers exactly entry.size bytes, or fails.
bool Unpack(const FileEntry& entry, std::vector<std::uint8_t>& original);

// Packs every file again. `output` is complete only if this succeeds.
bool Repack(const Files& input, Compression compression, Files& output,
            Progress* progress = nullptr);

// Version 4. Decode accepts only what Encode can produce.
bool Encode(const Contents& contents, std::vector<std::uint8_t>& output);
bool Decode(const std::vector<std::uint8_t>& input, Contents& contents);

// Versions 1 to 3, which had no settings and no compression.
bool DecodeLegacy(const std::vector<std::uint8_t>& input, Contents& contents);

void Cleanse(Files& files) noexcept;

} // namespace ArchiveContent
