#include "PasswordGenerator.h"

#include <string_view>

#include <openssl/rand.h>

#include "SecureMemory.h"

std::string GeneratePassword(std::size_t length, bool symbols) {
    constexpr std::string_view all =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!@#$%^&*";
    constexpr std::size_t alphanumeric = 62;
    const std::string_view chars = symbols ? all : all.substr(0, alphanumeric);
    // Larger bytes are discarded, or the first characters would be more likely.
    const std::size_t acceptanceLimit = 256U - (256U % chars.size());

    std::string password;
    password.reserve(length);
    while (password.size() < length) {
        unsigned char randomByte = 0;
        if (RAND_bytes(&randomByte, 1) != 1) {
            SecureMemory::Cleanse(password);
            return {};
        }
        if (randomByte < acceptanceLimit) {
            password.push_back(chars[randomByte % chars.size()]);
        }
    }
    return password;
}
