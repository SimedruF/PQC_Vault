#pragma once

#include "KdfParams.h"

#include <cstdint>
#include <string>
#include <vector>

#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace ScryptKdf {

// N=131072, r=8 needs slightly more than 128 MiB, so the limit must be higher.
constexpr std::uint64_t MAX_MEMORY = 256ULL * 1024ULL * 1024ULL;

// Derives a 256-bit key. Only the parameter sets listed in KdfParams are accepted.
inline bool DeriveKey(const std::string& password,
                      const std::vector<std::uint8_t>& salt,
                      const KdfParams::Scrypt& params,
                      std::vector<std::uint8_t>& key) {
    if (password.empty() || salt.size() != KdfParams::SALT_SIZE ||
        (params != KdfParams::SCRYPT_LEGACY && params != KdfParams::SCRYPT_CURRENT)) {
        return false;
    }

    key.assign(KdfParams::KEY_SIZE, 0);
    if (EVP_PBE_scrypt(password.data(), password.size(), salt.data(), salt.size(),
                       params.n, params.r, params.p, MAX_MEMORY,
                       key.data(), key.size()) != 1) {
        OPENSSL_cleanse(key.data(), key.size());
        key.clear();
        return false;
    }
    return true;
}

} // namespace ScryptKdf
