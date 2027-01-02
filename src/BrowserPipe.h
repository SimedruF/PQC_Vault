#pragma once

// Windows only: the named pipe between PQC Wallet and pqcwallet-bridge.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <cstddef>
#include <string>
#include <utility>

namespace BrowserPipe {

class Handle {
public:
    explicit Handle(HANDLE handle = nullptr) : handle_(handle) {}
    ~Handle() { Reset(); }
    Handle(Handle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) Reset(std::exchange(other.handle_, nullptr));
        return *this;
    }
    void Reset(HANDLE handle = nullptr) {
        if (IsValid()) CloseHandle(handle_);
        handle_ = handle;
    }
    HANDLE Get() const { return handle_; }
    bool IsValid() const { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE handle_;
};

// The security identifier of the user who runs this program, or an empty text.
inline std::wstring CurrentUser() {
    HANDLE opened = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &opened)) {
        return {};
    }
    const Handle token(opened);
    alignas(TOKEN_USER) std::byte buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    wchar_t* text = nullptr;
    if (!GetTokenInformation(token.Get(), TokenUser, buffer, sizeof(buffer), &size) ||
        !ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid, &text)) {
        return {};
    }
    std::wstring user(text);
    LocalFree(text);
    return user;
}

inline std::wstring Name(const std::wstring& user) {
    return L"\\\\.\\pipe\\ro.pqcwallet.browser." + user;
}

// Any user may create a pipe with this name while PQC Wallet is closed, but only as its
// own property. Messages can hold passwords, so the bridge checks the owner first.
inline bool IsOwnedBy(HANDLE pipe, const std::wstring& user) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                        nullptr, nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t* text = nullptr;
    const bool same = owner != nullptr && ConvertSidToStringSidW(owner, &text) && user == text;
    LocalFree(text);
    LocalFree(descriptor);
    return same;
}

} // namespace BrowserPipe
