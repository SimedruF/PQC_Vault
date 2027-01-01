#pragma once

// Independent writer for the scrypt N=32768 containers (PQCENC02, PQCDB002 and
// PQCBKP01). The application only reads them, so migration tests build them here.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace LegacyFixture {

inline void AppendBe(std::vector<std::uint8_t>& output, std::uint64_t value, int bytes) {
    for (int shift = (bytes - 1) * 8; shift >= 0; shift -= 8) {
        output.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

inline std::vector<std::uint8_t> Read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

inline bool Write(const std::filesystem::path& path, const std::vector<std::uint8_t>& data) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
    file.flush();
    return file.good();
}

inline std::string Magic(const std::filesystem::path& path) {
    const auto data = Read(path);
    return data.size() < 8 ? std::string() : std::string(data.begin(), data.begin() + 8);
}

inline std::uint64_t ScryptN(const std::filesystem::path& path) {
    const auto data = Read(path);
    std::uint64_t n = 0;
    for (std::size_t i = 16; i < 24 && data.size() >= 24; ++i) {
        n = (n << 8U) | data[i];
    }
    return n;
}

inline bool WriteContainer(const std::filesystem::path& path, const std::string& magic,
                           std::uint32_t version, const std::string& password,
                           const std::vector<std::uint8_t>& plaintext) {
    std::vector<std::uint8_t> salt(32);
    std::vector<std::uint8_t> nonce(12);
    std::vector<std::uint8_t> key(32);
    if (RAND_bytes(salt.data(), 32) != 1 || RAND_bytes(nonce.data(), 12) != 1 ||
        EVP_PBE_scrypt(password.data(), password.size(), salt.data(), salt.size(), 32768, 8,
                       1, 64ULL * 1024 * 1024, key.data(), key.size()) != 1) {
        return false;
    }

    std::vector<std::uint8_t> output(magic.begin(), magic.end());
    AppendBe(output, version, 4);
    AppendBe(output, 1, 4);
    AppendBe(output, 32768, 8);
    AppendBe(output, 8, 4);
    AppendBe(output, 1, 4);
    AppendBe(output, salt.size(), 4);
    AppendBe(output, nonce.size(), 4);
    AppendBe(output, 16, 4);
    AppendBe(output, plaintext.size(), 8);
    output.insert(output.end(), salt.begin(), salt.end());
    output.insert(output.end(), nonce.begin(), nonce.end());

    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> context(
        EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::vector<std::uint8_t> ciphertext(plaintext.size());
    std::vector<std::uint8_t> tag(16);
    int length = 0;
    if (!context ||
        EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, key.data(),
                           nonce.data()) != 1 ||
        EVP_EncryptUpdate(context.get(), nullptr, &length, output.data(),
                          static_cast<int>(output.size())) != 1 ||
        EVP_EncryptUpdate(context.get(), ciphertext.data(), &length, plaintext.data(),
                          static_cast<int>(plaintext.size())) != 1 ||
        EVP_EncryptFinal_ex(context.get(), tag.data(), &length) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, 16, tag.data()) != 1) {
        return false;
    }
    output.insert(output.end(), ciphertext.begin(), ciphertext.end());
    output.insert(output.end(), tag.begin(), tag.end());
    return Write(path, output);
}

} // namespace LegacyFixture
