// Compression setting of an archive, the PQCENC04 contents and the migration to them.

#include "ArchiveContent.h"
#include "AtomicFile.h"
#include "CryptoArchive.h"
#include "legacy_container_fixture.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ArchiveContent::Compression;
using Bytes = std::vector<std::uint8_t>;
using Method = FileEntry::Method;

bool success = true;

void Expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
        success = false;
    }
}

Bytes Text(std::size_t size) {
    const std::string line = "The quick brown fox jumps over the lazy dog, line ";
    std::string text;
    for (std::size_t i = 0; text.size() < size; ++i) {
        text += line + std::to_string(i * 7919) + "\n";
    }
    text.resize(size);
    return {text.begin(), text.end()};
}

Bytes Noise(std::size_t size) {
    Bytes data(size);
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    for (auto& value : data) {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        value = static_cast<std::uint8_t>(state >> 32U);
    }
    return data;
}

FileEntry Entry(const std::string& name, const Bytes& data, Compression compression) {
    FileEntry entry;
    entry.name = name;
    entry.timestamp = "2027-01-01 10:00:00";
    Expect(ArchiveContent::Pack(data, compression, entry), "pack " + name);
    return entry;
}

Bytes Encoded(const ArchiveContent::Contents& contents) {
    Bytes output;
    Expect(ArchiveContent::Encode(contents, output), "encode contents");
    return output;
}

bool Accepts(const Bytes& data) {
    ArchiveContent::Contents contents;
    return ArchiveContent::Decode(data, contents);
}

void TestPacking() {
    const Bytes text = Text(300000);
    const Bytes noise = Noise(300000);
    for (const auto& data : {Bytes(), Bytes{1}, Bytes{1, 1}, text, noise}) {
        for (const auto compression :
             {Compression::Off, Compression::Fast, Compression::Maximum}) {
            const FileEntry entry = Entry("file", data, compression);
            Bytes original{0xff};
            Expect(entry.size == data.size() && ArchiveContent::Unpack(entry, original) &&
                       original == data && entry.data.size() <= data.size(),
                   "recover the exact original, never stored larger");
        }
    }
    const std::size_t fast = Entry("t", text, Compression::Fast).data.size();
    const std::size_t maximum = Entry("t", text, Compression::Maximum).data.size();
    Expect(fast < text.size() / 3 && maximum < fast, "maximum is smaller than fast");
    Expect(Entry("t", text, Compression::Off).method == Method::Stored &&
               Entry("t", noise, Compression::Fast).method == Method::Stored,
           "store unchanged when off or when nothing is gained");
    Expect(Entry("big", Noise(6U << 20U), Compression::Maximum).method == Method::Stored,
           "large incompressible files are recognised from samples");

    // More than one thread is used above 8 MiB.
    const Bytes large = Text(12U << 20U);
    Bytes original;
    Expect(ArchiveContent::Unpack(Entry("large", large, Compression::Maximum), original) &&
               original == large,
           "recover a large file compressed in parallel");

    FileEntry wrong = Entry("t", text, Compression::Fast);
    ++wrong.size;
    Expect(!ArchiveContent::Unpack(wrong, original) && original.empty(), "reject a wrong size");
    wrong.size = static_cast<std::size_t>(ArchiveContent::MAX_FILE_SIZE) + 1;
    Expect(!ArchiveContent::Unpack(wrong, original), "reject a size above the limit");
    wrong = Entry("t", text, Compression::Fast);
    wrong.data[wrong.data.size() / 2] ^= 0xffU;
    Expect(!ArchiveContent::Unpack(wrong, original) || original != text,
           "damaged compressed data never looks like the original");
}

void TestContents() {
    ArchiveContent::Contents contents;
    contents.compression = Compression::Maximum;
    contents.files["a.txt"] = Entry("a.txt", Text(5000), Compression::Fast);
    contents.files["b.bin"] = Entry("b.bin", Noise(100), Compression::Fast);
    contents.files["c"] = Entry("c", {}, Compression::Fast);
    const Bytes valid = Encoded(contents);

    ArchiveContent::Contents decoded;
    Expect(ArchiveContent::Decode(valid, decoded) &&
               decoded.compression == Compression::Maximum && decoded.files.size() == 3 &&
               decoded.files["a.txt"].method == Method::Zstandard && Encoded(decoded) == valid,
           "decode what was encoded");

    bool truncated = false;
    for (std::size_t size = 0; size < valid.size(); ++size) {
        truncated |= Accepts({valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(size)});
    }
    Expect(!truncated, "reject every truncation");
    Bytes changed = valid;
    changed.push_back(0);
    Expect(!Accepts(changed), "reject data after the last file");
    changed = valid;
    changed[0] = 3;
    Expect(!Accepts(changed), "reject an unknown setting");

    // Layout: setting 1, count 4, name length 4, "a.txt" 5, method 1, size 8, stored 8.
    const auto with = [&](std::size_t offset, std::uint8_t value) {
        Bytes copy = valid;
        copy[offset] = value;
        return copy;
    };
    Expect(!Accepts(with(1, 0xff)) && !Accepts(with(4, 2)) && !Accepts(with(4, 4)),
           "reject a wrong number of files");
    Expect(!Accepts(with(5, 0xff)), "reject a huge name");
    Expect(!Accepts(with(9, '/')) && !Accepts(with(9, 'z')),
           "reject unsafe names and names out of order");
    Expect(!Accepts(with(14, 0)) && !Accepts(with(14, 2)), "reject a wrong method");
    Expect(!Accepts(with(15, 0x7f)) && !Accepts(with(19, 1)) && !Accepts(with(22, 0)),
           "reject a declared size that the compressed data does not have");
    Expect(!Accepts(with(23, 0xff)) && !Accepts(with(30, 1)), "reject a wrong stored size");
    const Bytes kept = Encoded(decoded);
    Expect(!ArchiveContent::Decode(changed, decoded) && Encoded(decoded) == kept,
           "a rejected input leaves the previous contents");

    // A second frame, or data after the frame, is not the file that was stored.
    auto& entry = contents.files["a.txt"];
    const Bytes frame = entry.data;
    entry.data.insert(entry.data.end(), frame.begin(), frame.end());
    Expect(!Accepts(Encoded(contents)), "reject a second compressed frame");
    entry.data = frame;
    entry.data.push_back(0);
    Expect(!Accepts(Encoded(contents)), "reject data after the compressed frame");

    Bytes output;
    ArchiveContent::Contents many;
    for (std::uint32_t i = 0; i <= ArchiveContent::MAX_FILES; ++i) {
        const std::string name = "f" + std::to_string(i);
        many.files[name] = Entry(name, {}, Compression::Off);
    }
    Expect(!ArchiveContent::Encode(many, output), "refuse an archive that could not be read back");
    many.files.erase(many.files.begin());
    Expect(ArchiveContent::Encode(many, output) && Accepts(output), "accept the maximum count");
}

void TestArchive(const fs::path& root) {
    const std::string password = "compression test password";
    const Bytes text = Text(200000);
    const Bytes noise = Noise(50000);
    Expect(LegacyFixture::Write(root / "text.txt", text) &&
               LegacyFixture::Write(root / "noise.bin", noise),
           "write input files");

    CryptoArchive archive("alice", "first");
    CryptoArchive other("alice", "second");
    const fs::path path = root / "archives/alice_first.enc";
    Expect(archive.InitializeArchive(password) && other.InitializeArchive(password) &&
               archive.GetCompression() == Compression::Fast,
           "a new archive uses fast compression");
    Expect(archive.AddFile((root / "text.txt").string(), "text.txt") &&
               archive.AddFile((root / "noise.bin").string(), "noise.bin"),
           "add files");
    const auto fast = archive.GetStats();
    Expect(LegacyFixture::Magic(path) == "PQCENC04" && fast.totalSize == 250000 &&
               fast.storedSize < 120000 && fs::file_size(path) < 120000,
           "the archive on disk is smaller than its files");

    Expect(archive.SetCompression(Compression::Off, false) &&
               archive.GetStats().storedSize == fast.storedSize,
           "changing only the setting keeps stored files");
    Expect(archive.SetCompression(Compression::Off, true) &&
               archive.GetStats().storedSize == 250000 && fs::file_size(path) > 250000,
           "turn compression off for stored files");

    const Bytes before = LegacyFixture::Read(path);
    AtomicFile::Testing::FailNextWriteBeforeReplace();
    Expect(!archive.SetCompression(Compression::Maximum, true) &&
               archive.GetCompression() == Compression::Off &&
               archive.GetStats().storedSize == 250000 && LegacyFixture::Read(path) == before,
           "a failed write keeps the setting and the files");
    AtomicFile::Testing::FailNextWriteBeforeReplace();
    Expect(!archive.SetCompression(Compression::Maximum, false) &&
               archive.GetCompression() == Compression::Off,
           "a failed write keeps the setting");
    ArchiveContent::Progress cancelled;
    cancelled.cancelled = true;
    Expect(!archive.SetCompression(Compression::Maximum, true, &cancelled) &&
               !archive.SetCompression(Compression::Fast, true, &cancelled) &&
               archive.GetCompression() == Compression::Off &&
               LegacyFixture::Read(path) == before,
           "cancelling keeps the setting and the files");

    ArchiveContent::Progress progress;
    Expect(archive.SetCompression(Compression::Maximum, true, &progress) &&
               progress.done == 250000 && progress.total == 250000 &&
               archive.GetStats().storedSize < fast.storedSize,
           "apply maximum compression and report progress");

    CryptoArchive reader("alice", "first");
    CryptoArchive otherReader("alice", "second");
    Expect(reader.LoadArchive(password) && otherReader.LoadArchive(password) &&
               reader.GetCompression() == Compression::Maximum &&
               otherReader.GetCompression() == Compression::Fast,
           "each archive remembers its own setting");
    Expect(reader.GetFileData("text.txt") == text && reader.GetFileData("noise.bin") == noise &&
               reader.VerifyIntegrity() && reader.RepairArchive(),
           "recover every file");
    Expect(fs::create_directory(root / "out") &&
               reader.ExtractFile("text.txt", (root / "out").string()) &&
               LegacyFixture::Read(root / "out/text.txt") == text,
           "extract the original file");
    Expect(reader.ResetArchive() && reader.GetCompression() == Compression::Maximum,
           "emptying an archive keeps its setting");

    // Compressed contents must not be read by the rules of an older version.
    Bytes relabeled = LegacyFixture::Read(path);
    relabeled[7] = '3';
    relabeled[11] = 3;
    Expect(LegacyFixture::Write(root / "archives/alice_relabeled.enc", relabeled),
           "write a relabeled archive");
    CryptoArchive older("alice", "relabeled");
    Expect(!older.LoadArchive(password), "reject PQCENC04 relabeled as PQCENC03");
}

void TestCancelling(const fs::path& root) {
    Expect(LegacyFixture::Write(root / "large.txt", Text(24U << 20U)), "write a large file");
    CryptoArchive archive("carol", "large");
    Expect(archive.InitializeArchive("password") &&
               archive.SetCompression(Compression::Maximum, false),
           "create an archive with maximum compression");
    const Bytes before = LegacyFixture::Read(root / "archives/carol_large.enc");
    ArchiveContent::Progress progress;
    bool added = true;
    std::thread worker([&] {
        added = archive.AddFile((root / "large.txt").string(), "large.txt", &progress);
    });
    while (progress.done == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    progress.cancelled = true;
    worker.join();
    Expect(!added && archive.GetFileList().empty() &&
               LegacyFixture::Read(root / "archives/carol_large.enc") == before,
           "cancelling while a file is compressed adds nothing");
}

Bytes LegacyContents(const std::string& name, const Bytes& data) {
    Bytes output;
    const auto number = [&](auto value) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
        output.insert(output.end(), bytes, bytes + sizeof(value));
    };
    number(std::uint32_t{1});
    number(static_cast<std::uint32_t>(name.size()));
    output.insert(output.end(), name.begin(), name.end());
    number(static_cast<std::uint64_t>(data.size()));
    output.insert(output.end(), data.begin(), data.end());
    number(std::uint32_t{0});
    number(std::uint32_t{0});
    return output;
}

void TestMigration(const fs::path& root) {
    const std::string password = "migration password";
    const Bytes text = Text(100000);
    const fs::path path = root / "archives/bob_old.enc";
    Expect(LegacyFixture::WriteContainer(path, "PQCENC03", 3, password,
                                         LegacyContents("old.txt", text), 131072),
           "write a PQCENC03 archive");
    const Bytes before = LegacyFixture::Read(path);

    CryptoArchive wrong("bob", "old");
    Expect(!wrong.LoadArchive("wrong") && LegacyFixture::Read(path) == before,
           "a wrong password does not migrate");
    CryptoArchive untouched("bob", "old");
    Bytes replacement;
    Expect(untouched.LoadArchive(password, false) && LegacyFixture::Read(path) == before &&
               untouched.PreparePasswordChange(password, "new password", replacement) &&
               replacement.size() > 8 && replacement[7] == '4',
           "a password change writes the current format");
    AtomicFile::Testing::FailNextWriteBeforeReplace();
    CryptoArchive interrupted("bob", "old");
    Expect(interrupted.LoadArchive(password) && interrupted.GetFileData("old.txt") == text &&
               LegacyFixture::Read(path) == before,
           "an interrupted migration keeps the old file usable");

    CryptoArchive migrated("bob", "old");
    Expect(migrated.LoadArchive(password) && LegacyFixture::Magic(path) == "PQCENC04" &&
               migrated.GetCompression() == Compression::Fast &&
               migrated.GetFileData("old.txt") == text && fs::file_size(path) < 50000,
           "opening migrates and compresses an old archive");
    const Bytes after = LegacyFixture::Read(path);
    CryptoArchive again("bob", "old");
    Expect(again.LoadArchive(password) && again.GetFileData("old.txt") == text &&
               LegacyFixture::Read(path) == after,
           "a migrated archive is not rewritten again");
    Expect(LegacyFixture::Write(path, replacement) && again.LoadArchive("new password") &&
               again.GetFileData("old.txt") == text,
           "the archive opens with the new password");

    Bytes oldContents = LegacyContents("old.txt", text);
    oldContents.push_back(0);
    Expect(LegacyFixture::WriteContainer(path, "PQCENC03", 3, password, oldContents, 131072) &&
               !again.LoadArchive(password),
           "reject extra data in an old archive");
}

} // namespace

int main() {
    const fs::path original = fs::current_path();
    const fs::path root = fs::temp_directory_path() /
        ("pqcwallet_archive_compression_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        fs::create_directories(root);
        fs::current_path(root);
        TestPacking();
        TestContents();
        TestArchive(root);
        TestCancelling(root);
        TestMigration(root);
    } catch (const std::exception& error) {
        std::cerr << "FAILED with exception: " << error.what() << std::endl;
        success = false;
    }
    fs::current_path(original);
    std::error_code cleanupError;
    fs::remove_all(root, cleanupError);
    return success ? 0 : 1;
}
