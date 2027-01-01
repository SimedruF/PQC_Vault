// Replaces the global operator delete so that every freed C++ object is overwritten.
// Strings, containers and temporary copies can hold passwords, and erasing each one
// by hand would miss the buffers that std::string abandons while it grows.

#include "SecureAlloc.h"

#include <cstddef>
#include <cstdlib>
#include <new>

#include <openssl/crypto.h>

#if defined(_WIN32) || defined(__GLIBC__) || defined(__linux__)
#include <malloc.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#endif

namespace {

std::size_t BlockSize(void* block) noexcept {
#if defined(_WIN32)
    return _msize(block);
#elif defined(__APPLE__)
    return malloc_size(block);
#elif defined(__linux__)
    return malloc_usable_size(block);
#else
    (void)block;
    return 0;
#endif
}

} // namespace

void SecureAlloc::CleanseAndFree(void* block) noexcept {
    if (block != nullptr) {
        OPENSSL_cleanse(block, BlockSize(block));
        std::free(block);
    }
}

// AddressSanitizer needs its own operators to report mismatched allocations.
#if defined(__SANITIZE_ADDRESS__)
#define PQCWALLET_KEEP_DEFAULT_OPERATORS
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PQCWALLET_KEEP_DEFAULT_OPERATORS
#endif
#endif

#ifndef PQCWALLET_KEEP_DEFAULT_OPERATORS

// The array and nothrow forms call these. Over-aligned types keep the defaults.
void* operator new(std::size_t size) {
    while (true) {
        if (void* block = std::malloc(size != 0 ? size : 1)) {
            return block;
        }
        const std::new_handler handler = std::get_new_handler();
        if (handler == nullptr) {
            throw std::bad_alloc();
        }
        handler();
    }
}

void operator delete(void* block) noexcept { SecureAlloc::CleanseAndFree(block); }
void operator delete(void* block, std::size_t) noexcept { SecureAlloc::CleanseAndFree(block); }

#endif
