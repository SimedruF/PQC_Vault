#include "ArchiveContent.h"

#include "PathSecurity.h"
#include "SecureMemory.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>

// Needed only for contexts with our own allocator, which overwrites freed memory.
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

namespace {

constexpr std::uint32_t MAX_NAME_SIZE = 1024;
constexpr std::uint32_t MAX_TIMESTAMP_SIZE = 64;
constexpr std::uint32_t MAX_HASH_SIZE = 128;
constexpr std::size_t CHUNK_SIZE = 1024U * 1024U;
constexpr std::size_t PARALLEL_SIZE = 8U * CHUNK_SIZE;

// zstd keeps parts of the files in its work buffers. The size is stored in front of
// each block, because free() does not receive it.
constexpr std::size_t BLOCK_HEADER = alignof(std::max_align_t);

void* Allocate(void*, std::size_t size) {
    if (size > SIZE_MAX - BLOCK_HEADER) {
        return nullptr;
    }
    auto* block = static_cast<std::uint8_t*>(std::malloc(size + BLOCK_HEADER));
    if (block == nullptr) {
        return nullptr;
    }
    std::memcpy(block, &size, sizeof(size));
    return block + BLOCK_HEADER;
}

void Free(void*, void* address) {
    if (address == nullptr) {
        return;
    }
    auto* block = static_cast<std::uint8_t*>(address) - BLOCK_HEADER;
    std::size_t size = 0;
    std::memcpy(&size, block, sizeof(size));
    SecureMemory::Cleanse(block, size + BLOCK_HEADER);
    std::free(block);
}

using Compressor = std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)>;
using Decompressor = std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)>;

Compressor NewCompressor() {
    return {ZSTD_createCCtx_advanced({Allocate, Free, nullptr}), ZSTD_freeCCtx};
}

// Photos, video and ZIP files gain nothing from minutes of slow compression, so small
// samples spread over the whole file are tried first.
bool LooksIncompressible(const std::vector<std::uint8_t>& data) {
    constexpr std::size_t SAMPLES = 32;
    constexpr std::size_t SAMPLE_SIZE = 64U * 1024U;
    if (data.size() < SAMPLES * SAMPLE_SIZE * 2) {
        return false;
    }
    Compressor context = NewCompressor();
    if (!context) {
        return false;
    }
    std::vector<std::uint8_t> output(ZSTD_compressBound(SAMPLE_SIZE));
    std::size_t total = 0;
    for (std::size_t i = 0; i < SAMPLES; ++i) {
        const std::size_t start = (data.size() - SAMPLE_SIZE) / (SAMPLES - 1) * i;
        const std::size_t written = ZSTD_compressCCtx(
            context.get(), output.data(), output.size(), data.data() + start, SAMPLE_SIZE, 1);
        if (ZSTD_isError(written)) {
            return false;
        }
        total += written;
    }
    return total > SAMPLES * SAMPLE_SIZE / 100 * 99;
}

enum class Result { Compressed, NotSmaller, Cancelled };

Result Compress(const std::vector<std::uint8_t>& input, ArchiveContent::Compression compression,
                std::vector<std::uint8_t>& output, ArchiveContent::Progress* progress) {
    const bool maximum = compression == ArchiveContent::Compression::Maximum;
    if (input.size() < 2 || (maximum && LooksIncompressible(input))) {
        return Result::NotSmaller;
    }
    Compressor context = NewCompressor();
    if (!context ||
        ZSTD_isError(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel,
                                            maximum ? 19 : 3)) ||
        ZSTD_isError(ZSTD_CCtx_setPledgedSrcSize(context.get(), input.size()))) {
        return Result::NotSmaller;
    }
    if (maximum && input.size() >= PARALLEL_SIZE) {
        // Optional: refused by a zstd built without threads. Small jobs with a shorter
        // overlap stop within a second and cost about 0.3% of the size.
        const int workers = static_cast<int>(
            std::clamp(std::thread::hardware_concurrency() / 2U, 1U, 4U));
        (void)ZSTD_CCtx_setParameter(context.get(), ZSTD_c_nbWorkers, workers);
        (void)ZSTD_CCtx_setParameter(context.get(), ZSTD_c_jobSize,
                                     static_cast<int>(CHUNK_SIZE));
        (void)ZSTD_CCtx_setParameter(context.get(), ZSTD_c_overlapLog, 6);
    }

    // No room for a result that is not smaller than the input.
    std::vector<std::uint8_t> buffer(input.size() - 1);
    ZSTD_outBuffer out{buffer.data(), buffer.size(), 0};
    std::size_t offset = 0;
    while (true) {
        const std::size_t size = std::min(CHUNK_SIZE, input.size() - offset);
        const bool last = offset + size == input.size();
        ZSTD_inBuffer in{input.data() + offset, size, 0};
        std::size_t remaining = 0;
        do {
            if (progress != nullptr && progress->cancelled) {
                return Result::Cancelled;
            }
            remaining = ZSTD_compressStream2(context.get(), &out, &in,
                                             last ? ZSTD_e_end : ZSTD_e_continue);
            if (ZSTD_isError(remaining)) {
                return Result::NotSmaller;
            }
            if (out.pos == out.size && (in.pos < in.size || !last || remaining != 0)) {
                return Result::NotSmaller;
            }
        } while (in.pos < in.size || (last && remaining != 0));
        offset += size;
        if (progress != nullptr) {
            progress->done += size;
        }
        if (last) {
            break;
        }
    }
    output.assign(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(out.pos));
    return Result::Compressed;
}

// One whole frame that declares exactly the expected size.
bool IsValidFrame(const std::uint8_t* data, std::size_t size, std::uint64_t originalSize) {
    return ZSTD_getFrameContentSize(data, size) == originalSize &&
           ZSTD_findFrameCompressedSize(data, size) == size;
}

class Reader {
public:
    Reader(const std::vector<std::uint8_t>& data, bool native) : data_(data), native_(native) {}

    // Versions 1 to 3 used the byte order of the computer; version 4 is big-endian.
    template <typename Integer>
    bool Number(Integer& value) {
        if (data_.size() - offset_ < sizeof(Integer)) {
            return false;
        }
        if (native_) {
            std::memcpy(&value, data_.data() + offset_, sizeof(Integer));
        } else {
            std::uint64_t result = 0;
            for (std::size_t i = 0; i < sizeof(Integer); ++i) {
                result = (result << 8U) | data_[offset_ + i];
            }
            value = static_cast<Integer>(result);
        }
        offset_ += sizeof(Integer);
        return true;
    }

    bool Text(std::uint32_t limit, std::string& value) {
        std::uint32_t size = 0;
        if (!Number(size) || size > limit || size > data_.size() - offset_) {
            return false;
        }
        value.assign(reinterpret_cast<const char*>(data_.data()) + offset_, size);
        offset_ += size;
        return true;
    }

    bool Bytes(std::uint64_t size, std::vector<std::uint8_t>& value) {
        if (size > data_.size() - offset_) {
            return false;
        }
        const auto begin = data_.begin() + static_cast<std::ptrdiff_t>(offset_);
        value.assign(begin, begin + static_cast<std::ptrdiff_t>(size));
        offset_ += static_cast<std::size_t>(size);
        return true;
    }

    [[nodiscard]] bool AtEnd() const { return offset_ == data_.size(); }

private:
    const std::vector<std::uint8_t>& data_;
    std::size_t offset_ = 0;
    bool native_;
};

template <typename Integer>
void Append(std::vector<std::uint8_t>& output, Integer value) {
    for (std::size_t i = sizeof(Integer); i-- > 0;) {
        output.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) >> (i * 8U)));
    }
}

void AppendText(std::vector<std::uint8_t>& output, const std::string& text) {
    Append(output, static_cast<std::uint32_t>(text.size()));
    output.insert(output.end(), text.begin(), text.end());
}

bool ReadFile(Reader& reader, bool legacy, FileEntry& entry) {
    std::uint64_t size = 0;
    std::uint64_t storedSize = 0;
    std::uint8_t method = 0;
    if (!reader.Text(MAX_NAME_SIZE, entry.name) ||
        !PathSecurity::ValidateStoredFilename(entry.name) ||
        (!legacy && !reader.Number(method)) || !reader.Number(size) ||
        size > ArchiveContent::MAX_FILE_SIZE) {
        return false;
    }
    if (legacy) {
        storedSize = size;
    } else if (!reader.Number(storedSize)) {
        return false;
    }
    entry.size = static_cast<std::size_t>(size);
    entry.method = static_cast<FileEntry::Method>(method);
    const bool compressed = entry.method == FileEntry::Method::Zstandard;
    if ((!compressed && entry.method != FileEntry::Method::Stored) ||
        (compressed ? storedSize >= size : storedSize != size) ||
        !reader.Bytes(storedSize, entry.data) ||
        (compressed && !IsValidFrame(entry.data.data(), entry.data.size(), size))) {
        return false;
    }
    return reader.Text(MAX_TIMESTAMP_SIZE, entry.timestamp) &&
           reader.Text(MAX_HASH_SIZE, entry.hash);
}

bool DecodeFiles(Reader& reader, bool legacy, ArchiveContent::Files& files) {
    std::uint32_t count = 0;
    if (!reader.Number(count) || count > ArchiveContent::MAX_FILES) {
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        FileEntry entry;
        if (!ReadFile(reader, legacy, entry)) {
            SecureMemory::Cleanse(entry.data);
            return false;
        }
        // Version 4 is sorted, so each archive has a single encoding.
        if (!legacy && !files.empty() && !(files.rbegin()->first < entry.name)) {
            return false;
        }
        for (const auto& existing : files) {
            if (PathSecurity::NamesCollide(existing.first, entry.name)) {
                return false;
            }
        }
        std::string name = entry.name;
        files.emplace(std::move(name), std::move(entry));
    }
    return reader.AtEnd();
}

bool DecodeInto(const std::vector<std::uint8_t>& input, bool legacy,
                ArchiveContent::Contents& contents) {
    ArchiveContent::Contents result;
    Reader reader(input, legacy);
    std::uint8_t compression = static_cast<std::uint8_t>(result.compression);
    if ((!legacy && (!reader.Number(compression) ||
                     compression > static_cast<std::uint8_t>(
                                       ArchiveContent::Compression::Maximum))) ||
        !DecodeFiles(reader, legacy, result.files)) {
        ArchiveContent::Cleanse(result.files);
        return false;
    }
    result.compression = static_cast<ArchiveContent::Compression>(compression);
    std::swap(contents.compression, result.compression);
    contents.files.swap(result.files);
    ArchiveContent::Cleanse(result.files);
    return true;
}

} // namespace

bool ArchiveContent::Pack(const std::vector<std::uint8_t>& original, Compression compression,
                          FileEntry& entry, Progress* progress) {
    const std::uint64_t start = progress != nullptr ? progress->done.load() : 0;
    std::vector<std::uint8_t> packed;
    SecureMemory::ScopedCleanse packedGuard(packed);
    const Result result = compression == Compression::Off
        ? Result::NotSmaller
        : Compress(original, compression, packed, progress);
    if (result == Result::Cancelled) {
        return false;
    }

    FileEntry candidate;
    candidate.size = original.size();
    if (result == Result::Compressed) {
        // The original is about to be dropped, so prove that it can be recovered.
        candidate.method = FileEntry::Method::Zstandard;
        candidate.data.swap(packed);
        std::vector<std::uint8_t> check;
        SecureMemory::ScopedCleanse checkGuard(check);
        if (!Unpack(candidate, check) || check != original) {
            candidate.method = FileEntry::Method::Stored;
        }
    }
    if (candidate.method == FileEntry::Method::Stored) {
        candidate.data = original;
    }
    if (progress != nullptr) {
        progress->done = start + original.size();
    }
    SecureMemory::Cleanse(entry.data);
    entry.data.swap(candidate.data);
    entry.size = candidate.size;
    entry.method = candidate.method;
    return true;
}

bool ArchiveContent::Unpack(const FileEntry& entry, std::vector<std::uint8_t>& original) {
    original.clear();
    if (entry.method == FileEntry::Method::Stored) {
        if (entry.data.size() != entry.size) {
            return false;
        }
        original = entry.data;
        return true;
    }
    // Checked before allocating, so a small archive cannot ask for unlimited memory.
    if (entry.method != FileEntry::Method::Zstandard || entry.size > MAX_FILE_SIZE ||
        !IsValidFrame(entry.data.data(), entry.data.size(), entry.size)) {
        return false;
    }
    Decompressor context(ZSTD_createDCtx_advanced({Allocate, Free, nullptr}), ZSTD_freeDCtx);
    if (!context) {
        return false;
    }
    original.resize(entry.size);
    const std::size_t written =
        ZSTD_decompressDCtx(context.get(), original.data(), original.size(),
                            entry.data.data(), entry.data.size());
    if (ZSTD_isError(written) || written != entry.size) {
        SecureMemory::Cleanse(original);
        original.clear();
        return false;
    }
    return true;
}

bool ArchiveContent::Repack(const Files& input, Compression compression, Files& output,
                            Progress* progress) {
    if (progress != nullptr) {
        for (const auto& [name, entry] : input) {
            (void)name;
            progress->total += entry.size;
        }
    }
    for (const auto& [name, entry] : input) {
        FileEntry next;
        next.name = entry.name;
        next.path = entry.path;
        next.timestamp = entry.timestamp;
        next.hash = entry.hash;
        std::vector<std::uint8_t> original;
        SecureMemory::ScopedCleanse originalGuard(original);
        if (!Unpack(entry, original) || !Pack(original, compression, next, progress)) {
            Cleanse(output);
            output.clear();
            return false;
        }
        output[name] = std::move(next);
    }
    return true;
}

bool ArchiveContent::Encode(const Contents& contents, std::vector<std::uint8_t>& output) {
    output.clear();
    if (contents.files.size() > MAX_FILES) {
        return false;
    }
    std::uint64_t total = 1 + 4;
    for (const auto& [name, entry] : contents.files) {
        const bool stored = entry.method == FileEntry::Method::Stored;
        if (name != entry.name || name.size() > MAX_NAME_SIZE ||
            !PathSecurity::ValidateStoredFilename(name) || entry.size > MAX_FILE_SIZE ||
            (stored ? entry.data.size() != entry.size : entry.data.size() >= entry.size) ||
            entry.timestamp.size() > MAX_TIMESTAMP_SIZE || entry.hash.size() > MAX_HASH_SIZE) {
            return false;
        }
        total += 4 + name.size() + 1 + 8 + 8 + entry.data.size() + 4 + entry.timestamp.size() +
                 4 + entry.hash.size();
    }
    if (total > MAX_ENCODED_SIZE) {
        return false;
    }

    output.reserve(static_cast<std::size_t>(total));
    Append(output, static_cast<std::uint8_t>(contents.compression));
    Append(output, static_cast<std::uint32_t>(contents.files.size()));
    for (const auto& [name, entry] : contents.files) {
        AppendText(output, name);
        Append(output, static_cast<std::uint8_t>(entry.method));
        Append(output, static_cast<std::uint64_t>(entry.size));
        Append(output, static_cast<std::uint64_t>(entry.data.size()));
        output.insert(output.end(), entry.data.begin(), entry.data.end());
        AppendText(output, entry.timestamp);
        AppendText(output, entry.hash);
    }
    return true;
}

bool ArchiveContent::Decode(const std::vector<std::uint8_t>& input, Contents& contents) {
    return DecodeInto(input, false, contents);
}

bool ArchiveContent::DecodeLegacy(const std::vector<std::uint8_t>& input, Contents& contents) {
    return DecodeInto(input, true, contents);
}

void ArchiveContent::Cleanse(Files& files) noexcept {
    for (auto& [name, entry] : files) {
        (void)name;
        SecureMemory::Cleanse(entry.data);
    }
}
