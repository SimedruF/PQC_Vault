#include "FormatValidation.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool Expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
    }
    return condition;
}

template <typename Integer>
void AppendNative(std::vector<std::uint8_t>& output, Integer value) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    output.insert(output.end(), bytes, bytes + sizeof(value));
}

void AppendBe32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        output.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void AppendBe64(std::vector<std::uint8_t>& output, std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        output.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

std::vector<std::uint8_t> MakeUserV5() {
    std::vector<std::uint8_t> result{'P', 'Q', 'C', 'U', 'S', 'R', '0', '5'};
    AppendBe32(result, 5);
    AppendBe64(result, 24 + 9 * 9);
    AppendBe32(result, 9);
    for (std::uint8_t value = 1; value <= 9; ++value) {
        AppendBe64(result, 1);
        result.push_back(value);
    }
    return result;
}

std::vector<std::uint8_t> MakeUserV6(std::uint64_t n = 131072) {
    std::vector<std::uint8_t> result{'P', 'Q', 'C', 'U', 'S', 'R', '0', '6'};
    AppendBe32(result, 6);
    AppendBe64(result, 44 + 9 * 9);
    AppendBe32(result, 1);
    AppendBe64(result, n);
    AppendBe32(result, 8);
    AppendBe32(result, 1);
    AppendBe32(result, 9);
    for (std::uint8_t value = 1; value <= 9; ++value) {
        AppendBe64(result, 1);
        result.push_back(value);
    }
    return result;
}

std::vector<std::uint8_t> MakeNativeUser(std::uint32_t version,
                                         std::size_t componentCount,
                                         bool sizeTLengths) {
    std::vector<std::uint8_t> result;
    if (version != 1) {
        AppendNative(result, version);
    }
    for (std::size_t i = 0; i < componentCount; ++i) {
        if (sizeTLengths) {
            AppendNative(result, std::size_t{1});
        } else {
            AppendNative(result, std::uint64_t{1});
        }
        result.push_back(static_cast<std::uint8_t>(i + 1));
    }
    return result;
}

std::vector<std::uint8_t> MakeAuthenticatedContainer(const char (&magic)[9],
                                                     std::uint32_t version,
                                                     std::uint64_t n) {
    std::vector<std::uint8_t> result(magic, magic + 8);
    AppendBe32(result, version);
    AppendBe32(result, 1);
    AppendBe64(result, n);
    AppendBe32(result, 8);
    AppendBe32(result, 1);
    AppendBe32(result, 32);
    AppendBe32(result, 12);
    AppendBe32(result, 16);
    AppendBe64(result, 1);
    result.insert(result.end(), 32 + 12 + 1 + 16, 0x5a);
    return result;
}

bool ValidateUserAs(const std::vector<std::uint8_t>& input,
                    FormatValidation::UserFormat expected) {
    FormatValidation::UserFormat actual = FormatValidation::UserFormat::Invalid;
    return FormatValidation::ValidateUserFile(input.data(), input.size(), &actual) &&
           actual == expected;
}

} // namespace

int main() {
    bool success = true;

    const auto userV1 = MakeNativeUser(1, 4, true);
    const auto userV2 = MakeNativeUser(2, 7, true);
    const auto userV3 = MakeNativeUser(3, 9, false);
    const auto userV4 = MakeNativeUser(4, 9, false);
    const auto userV5 = MakeUserV5();
    const auto userV6 = MakeUserV6();
    success &= Expect(ValidateUserAs(userV1, FormatValidation::UserFormat::V1),
                      "accept structurally valid V1 user format");
    success &= Expect(ValidateUserAs(userV2, FormatValidation::UserFormat::V2),
                      "accept structurally valid V2 user format");
    success &= Expect(ValidateUserAs(userV3, FormatValidation::UserFormat::V3),
                      "accept structurally valid V3 user format");
    success &= Expect(ValidateUserAs(userV4, FormatValidation::UserFormat::V4),
                      "accept structurally valid V4 user format");
    success &= Expect(ValidateUserAs(userV5, FormatValidation::UserFormat::V5),
                      "accept structurally valid portable V5 user format");

    success &= Expect(ValidateUserAs(userV6, FormatValidation::UserFormat::V6),
                      "accept structurally valid V6 user format");
    for (const std::uint64_t n : {std::uint64_t{0}, std::uint64_t{32768},
                                  std::uint64_t{262144}, ~std::uint64_t{0}}) {
        const auto wrongCost = MakeUserV6(n);
        success &= Expect(!FormatValidation::ValidateUserFile(wrongCost.data(), wrongCost.size()),
                          "reject V6 user file with any other scrypt cost");
    }
    // Offsets: version, KDF id, r, p and component count.
    for (const std::size_t offset : {11U, 23U, 35U, 39U, 43U}) {
        auto modified = userV6;
        modified[offset] ^= 0x01;
        success &= Expect(!FormatValidation::ValidateUserFile(modified.data(), modified.size()),
                          "reject modified V6 header field");
    }
    auto trailingV6 = userV6;
    trailingV6.push_back(0);
    success &= Expect(!FormatValidation::ValidateUserFile(trailingV6.data(), trailingV6.size()),
                      "reject trailing V6 bytes");
    auto maliciousV6 = userV6;
    std::fill(maliciousV6.begin() + 44, maliciousV6.begin() + 52, 0xff);
    success &= Expect(!FormatValidation::ValidateUserFile(maliciousV6.data(), maliciousV6.size()),
                      "reject malicious V6 component length");

    std::vector<std::vector<std::uint8_t>> userFormats =
        {userV1, userV2, userV3, userV4, userV5, userV6};
    for (auto format : userFormats) {
        format.pop_back();
        success &= Expect(!FormatValidation::ValidateUserFile(format.data(), format.size()),
                          "reject every truncated user format");
    }

    auto trailingUser = userV5;
    trailingUser.push_back(0);
    success &= Expect(!FormatValidation::ValidateUserFile(trailingUser.data(), trailingUser.size()),
                      "reject trailing V5 bytes");
    auto maliciousUser = userV5;
    std::fill(maliciousUser.begin() + 24, maliciousUser.begin() + 32, 0xff);
    success &= Expect(!FormatValidation::ValidateUserFile(maliciousUser.data(), maliciousUser.size()),
                      "reject malicious V5 component length");

    auto archiveV1 = std::vector<std::uint8_t>{'P', 'Q', 'C', 'E', 'N', 'C', '0', '1'};
    AppendNative(archiveV1, std::uint64_t{1});
    archiveV1.push_back(0x42);
    success &= Expect(FormatValidation::ValidateArchiveFile(archiveV1.data(), archiveV1.size()),
                      "accept PQCENC01 structure");

    const auto archiveV2 = MakeAuthenticatedContainer("PQCENC02", 2, 32768);
    const auto databaseV2 = MakeAuthenticatedContainer("PQCDB002", 2, 32768);
    success &= Expect(FormatValidation::ValidateArchiveFile(archiveV2.data(), archiveV2.size()),
                      "accept PQCENC02 structure");
    success &= Expect(FormatValidation::ValidateDatabaseFile(databaseV2.data(), databaseV2.size()),
                      "accept PQCDB002 structure");

    auto truncatedArchive = archiveV2;
    truncatedArchive.pop_back();
    success &= Expect(!FormatValidation::ValidateArchiveFile(truncatedArchive.data(),
                                                              truncatedArchive.size()),
                      "reject truncated PQCENC02");
    auto oversizedArchive = archiveV2;
    std::fill(oversizedArchive.begin() + 44, oversizedArchive.begin() + 52, 0xff);
    success &= Expect(!FormatValidation::ValidateArchiveFile(oversizedArchive.data(),
                                                              oversizedArchive.size()),
                      "reject oversized encrypted payload declaration");
    auto trailingDatabase = databaseV2;
    trailingDatabase.push_back(0);
    success &= Expect(!FormatValidation::ValidateDatabaseFile(trailingDatabase.data(),
                                                             trailingDatabase.size()),
                      "reject trailing PQCDB002 data");

    // Every container version is bound to one scrypt parameter set.
    struct Container {
        const char (&magic)[9];
        std::uint32_t version;
        std::uint64_t n;
        bool (*validate)(const std::uint8_t*, std::size_t) noexcept;
    };
    const Container containers[] = {
        {"PQCENC02", 2, 32768, FormatValidation::ValidateArchiveFile},
        {"PQCENC03", 3, 131072, FormatValidation::ValidateArchiveFile},
        {"PQCENC04", 4, 131072, FormatValidation::ValidateArchiveFile},
        {"PQCDB002", 2, 32768, FormatValidation::ValidateDatabaseFile},
        {"PQCDB003", 3, 131072, FormatValidation::ValidateDatabaseFile},
        {"PQCDB004", 4, 131072, FormatValidation::ValidateDatabaseFile},
        {"PQCDB005", 5, 131072, FormatValidation::ValidateDatabaseFile},
        {"PQCDB006", 6, 131072, FormatValidation::ValidateDatabaseFile},
        {"PQCBKP01", 1, 32768, FormatValidation::ValidateBackupFile},
        {"PQCBKP02", 2, 131072, FormatValidation::ValidateBackupFile},
        {"PQCBKP03", 3, 131072, FormatValidation::ValidateBackupFile},
        {"PQCBKP04", 4, 131072, FormatValidation::ValidateBackupFile},
    };
    for (const auto& container : containers) {
        const std::string name = container.magic;
        auto valid = MakeAuthenticatedContainer(container.magic, container.version, container.n);
        success &= Expect(container.validate(valid.data(), valid.size()), "accept " + name);
        for (const std::uint64_t n : {std::uint64_t{0}, std::uint64_t{32768},
                                      std::uint64_t{131072}, std::uint64_t{1} << 40U}) {
            const auto other = MakeAuthenticatedContainer(container.magic, container.version, n);
            success &= Expect(container.validate(other.data(), other.size()) == (n == container.n),
                              "accept only the scrypt cost of " + name);
        }
        const auto wrongVersion =
            MakeAuthenticatedContainer(container.magic, container.version + 1, container.n);
        success &= Expect(!container.validate(wrongVersion.data(), wrongVersion.size()),
                          "reject version that does not match " + name);
        auto trailing = valid;
        trailing.push_back(0);
        success &= Expect(!container.validate(trailing.data(), trailing.size()),
                          "reject trailing data in " + name);
        auto oversized = valid;
        std::fill(oversized.begin() + 44, oversized.begin() + 52, 0xff);
        success &= Expect(!container.validate(oversized.data(), oversized.size()),
                          "reject malicious payload length in " + name);
        valid.pop_back();
        success &= Expect(!container.validate(valid.data(), valid.size()),
                          "reject truncated " + name);
    }

    success &= Expect(!FormatValidation::ValidateUserFile(nullptr, 0),
                      "reject empty user input");
    success &= Expect(!FormatValidation::ValidateArchiveFile(nullptr, 0),
                      "reject empty archive input");
    success &= Expect(!FormatValidation::ValidateDatabaseFile(nullptr, 0),
                      "reject empty database input");
    success &= Expect(!FormatValidation::ValidateBackupFile(nullptr, 0),
                      "reject empty backup input");
    return success ? 0 : 1;
}
