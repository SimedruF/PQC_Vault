#pragma once

#include <cstddef>
#include <cstdint>

// scrypt parameter sets accepted by the persistent formats. Every format version
// is bound to exactly one set, so a modified header can request neither a weaker
// derivation nor an excessive amount of memory.
namespace KdfParams {

struct Scrypt {
    std::uint64_t n;
    std::uint32_t r;
    std::uint32_t p;
};

constexpr bool operator==(const Scrypt& left, const Scrypt& right) noexcept {
    return left.n == right.n && left.r == right.r && left.p == right.p;
}

constexpr bool operator!=(const Scrypt& left, const Scrypt& right) noexcept {
    return !(left == right);
}

constexpr std::uint32_t SCRYPT_ID = 1;

// 32 MiB: user V2-V5, PQCENC02, PQCDB002, PQCBKP01. Read-only compatibility.
constexpr Scrypt SCRYPT_LEGACY{32768, 8, 1};

// 128 MiB: user V6, PQCENC03/04, PQCDB003/004/005, PQCBKP02/03.
constexpr Scrypt SCRYPT_CURRENT{131072, 8, 1};

constexpr std::size_t SALT_SIZE = 32;
constexpr std::size_t KEY_SIZE = 32;

} // namespace KdfParams
