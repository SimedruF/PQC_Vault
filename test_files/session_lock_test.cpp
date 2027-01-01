// After a lock no request may return data, and no secret may remain in memory.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "AutoLock.h"
#include "EncryptedDatabase.h"
#include "InstanceLock.h"

#if defined(__SANITIZE_ADDRESS__)
#define PQC_TEST_ASAN
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PQC_TEST_ASAN
#endif
#endif

namespace {

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

// Synthetic secrets are stored masked, so that searching the memory finds only the
// copies made by the code under test.
constexpr char MASK = 0x55;

struct Marker {
    const char* name;
    std::string masked;
};

Marker MakeMarker(const char* name, unsigned seed) {
    Marker marker{name, {}};
    for (unsigned i = 0; i < 24; ++i) {
        seed = seed * 1103515245U + 12345U;
        marker.masked += static_cast<char>(('a' + (seed >> 16U) % 26U) ^ MASK);
    }
    return marker;
}

std::string Reveal(const Marker& marker) {
    std::string text = marker.masked;
    for (char& c : text) c ^= MASK;
    return text;
}

// Copies of the marker in the writable memory of this process.
std::size_t CountInMemory(const Marker& marker) {
    std::size_t found = 0;
#if defined(__linux__) && !defined(PQC_TEST_ASAN)
    std::ifstream maps("/proc/self/maps");
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> regions;
    for (std::string line; std::getline(maps, line);) {
        std::istringstream fields(line);
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
        char dash = 0;
        std::string permissions;
        fields >> std::hex >> begin >> dash >> end >> permissions;
        if (permissions.rfind("rw", 0) == 0) regions.emplace_back(begin, end);
    }
    const std::size_t size = marker.masked.size();
    for (const auto& [begin, end] : regions) {
        const auto* data = reinterpret_cast<const volatile char*>(begin);
        for (std::size_t i = 0; i + size <= end - begin; ++i) {
            std::size_t matched = 0;
            while (matched < size &&
                   static_cast<char>(data[i + matched] ^ MASK) == marker.masked[matched]) {
                ++matched;
            }
            found += matched == size ? 1 : 0;
        }
    }
#else
    (void)marker;
#endif
    return found;
}

void TestLockedDatabase(const std::filesystem::path& directory) {
    const std::string path = (directory / "vault.pqc").string();
    const std::string backup = (directory / "vault.backup").string();
    const std::string afterLock = (directory / "after-lock.backup").string();
    const std::vector<Marker> markers = {
        MakeMarker("master password", 1), MakeMarker("entry password", 2),
        MakeMarker("username", 3), MakeMarker("notes", 4), MakeMarker("title", 5)};

    std::string id;
    std::shared_ptr<EncryptedDatabase> otherOwner;
    {
        auto database = std::make_shared<EncryptedDatabase>(path, Reveal(markers[0]));
        EncryptedDatabase::Entry entry;
        entry.title = Reveal(markers[4]);
        entry.username = Reveal(markers[2]);
        entry.notes = Reveal(markers[3]);
        entry.password = Reveal(markers[1]);
        entry.origins = {"https://login.example.com"};
        Check(database->initialize() && database->addEntry(entry), "synthetic vault created");
        id = entry.id;
        otherOwner = database;
    }

    // Reopen, as after a login, and use every kind of request.
    otherOwner.reset();
    otherOwner = std::make_shared<EncryptedDatabase>(path, Reveal(markers[0]));
    {
        EncryptedDatabase::Entry entry;
        Check(otherOwner->initialize() && otherOwner->isUnlocked() &&
                  otherOwner->getEntry(id, entry) && otherOwner->listEntries().size() == 1 &&
                  otherOwner->findByOrigin("https://login.example.com").size() == 1 &&
                  otherOwner->verifyPassword(id, Reveal(markers[1])) &&
                  otherOwner->updateEntry(entry) &&
                  otherOwner->exportBackup(backup, "Synthetic-Backup-Key"),
              "requests succeed while unlocked");
#if defined(__linux__) && !defined(PQC_TEST_ASAN)
        // Proves that the search works: these copies are expected.
        Check(CountInMemory(markers[0]) > 0 && CountInMemory(markers[1]) > 0,
              "memory search finds secrets while unlocked");
#endif
    }
    const auto sizeBefore = std::filesystem::file_size(path);
    const auto timeBefore = std::filesystem::last_write_time(path);

    otherOwner->lock();

    Check(!otherOwner->isUnlocked(), "state is locked");
    {
        EncryptedDatabase::Entry entry;
        Check(!otherOwner->getEntry(id, entry) && entry.password.empty() &&
                  entry.username.empty(),
              "locked: getEntry returns nothing");
        Check(otherOwner->listEntries().empty(), "locked: listEntries is empty");
        Check(otherOwner->findByOrigin("https://login.example.com").empty(),
              "locked: findByOrigin is empty");
        Check(!otherOwner->verifyPassword(id, Reveal(markers[1])),
              "locked: verifyPassword does not confirm a password");
        Check(otherOwner->getStatistics()["Total Entries"] == "0",
              "locked: statistics do not reveal the number of entries");
        entry.title = "New";
        entry.username = "new";
        Check(!otherOwner->addEntry(entry), "locked: addEntry is refused");
        entry.id = id;
        Check(!otherOwner->updateEntry(entry) && !otherOwner->deleteEntry(id),
              "locked: update and delete are refused");
        Check(!otherOwner->exportBackup(afterLock, "Synthetic-Backup-Key") &&
                  !std::filesystem::exists(afterLock),
              "locked: export writes nothing");
        Check(!otherOwner->importBackup(backup, "Synthetic-Backup-Key"),
              "locked: import is refused");
        Check(!otherOwner->changeMasterPassword(Reveal(markers[0]), "Another-Password"),
              "locked: password change is refused");
        Check(!otherOwner->changeMasterPassword("", "Another-Password"),
              "locked: the erased password is not accepted as empty");
        Check(!otherOwner->initialize() && !otherOwner->isUnlocked(),
              "locked: the object cannot be reopened without the password");
    }
    Check(std::filesystem::file_size(path) == sizeBefore &&
              std::filesystem::last_write_time(path) == timeBefore,
          "locked: the vault file is unchanged");

    for (const auto& marker : markers) {
        const std::size_t copies = CountInMemory(marker);
        Check(copies == 0, std::string("locked: no copy in memory of the ") + marker.name +
                               " (" + std::to_string(copies) + " found)");
    }

    EncryptedDatabase reopened(path, Reveal(markers[0]));
    Check(reopened.initialize() && reopened.listEntries().size() == 1,
          "the vault opens again with the password");
}

void TestAutoLock() {
    using Clocks = AutoLock::Clocks;
    AutoLock timer(Clocks{100.0, 500.0});
    Check(!timer.Check({699.0, 1099.0}, 10), "stays open before the limit");
    Check(timer.SecondsLeft({640.0, 1040.0}, 10) == 60.0, "remaining time is exact");
    timer.RecordActivity({699.0, 1099.0});
    Check(!timer.Check({1298.0, 1698.0}, 10), "activity restarts the interval");
    Check(timer.Check({1299.0, 1699.0}, 10) == LockReason::Inactivity,
          "locks when the limit is reached");
    Check(!timer.Check({1300.0, 1700.0}, 10), "the interval restarts after a lock");
    Check(!timer.Check({1301.0, 1702.5}, 10), "small clock differences are ignored");
    Check(timer.Check({1302.0, 1710.0}, 10) == LockReason::Suspend,
          "a suspend shorter than the limit locks");
    Check(!timer.Check({1303.0, 1711.0}, 10), "a suspend is reported once");
    Check(timer.Check({1363.0, 1771.0}, 0) == LockReason::Inactivity,
          "an invalid limit cannot disable the lock");

    const Clocks first = AutoLock::Now();
    const Clocks second = AutoLock::Now();
    Check(second.awake >= first.awake && second.elapsed >= first.elapsed &&
              first.elapsed > 0.0, "system clocks advance");

    Check(AutoLock::ParseMinutes("1") == 1 && AutoLock::ParseMinutes("120") == 120,
          "valid settings are accepted");
    for (const char* text : {"", "0", "-5", "121", "abc", "5x", " 5", "99999999999999"}) {
        Check(AutoLock::ParseMinutes(text) == AutoLock::DEFAULT_MINUTES,
              std::string("invalid setting uses the default: '") + text + "'");
    }
}

void TestInstanceLock(const std::filesystem::path& directory) {
    using Status = InstanceLock::Status;
    const auto file = directory / "instance.lock";
    {
        InstanceLock first(file);
        InstanceLock second(file);
        InstanceLock elsewhere(directory / "other.lock");
        Check(first.GetStatus() == Status::Acquired, "first instance starts");
        Check(second.GetStatus() == Status::Busy, "second instance is refused");
        Check(elsewhere.GetStatus() == Status::Acquired, "another vault is independent");
    }
    Check(InstanceLock(file).GetStatus() == Status::Acquired,
          "a new instance starts after the first one closed");
    Check(InstanceLock(directory / "missing" / "x.lock").GetStatus() == Status::Unavailable,
          "an unusable directory is not reported as another instance");
}

} // namespace

int main() {
    const auto directory = std::filesystem::temp_directory_path() /
        ("pqcwallet-session-lock-" +
         std::to_string(static_cast<long long>(AutoLock::Now().elapsed * 1e6)));
    std::filesystem::create_directories(directory);
    TestLockedDatabase(directory);
    TestAutoLock();
    TestInstanceLock(directory);
    std::filesystem::remove_all(directory);
    std::cout << (failures == 0 ? "All session lock tests passed" : "Some tests FAILED")
              << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
