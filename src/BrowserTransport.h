#pragma once

#include <cstddef>

// What the application and pqcwallet-bridge must agree on. No other dependencies, so
// that the bridge stays small. Each message is a length (32 bits, native byte order)
// followed by that many bytes of JSON.
namespace BrowserTransport {

constexpr std::size_t MAX_MESSAGE_BYTES = 64 * 1024;

// The socket is $XDG_RUNTIME_DIR/<DIRECTORY_NAME>/<SOCKET_NAME>. Browsers installed as a
// snap cannot open it; they use ~/snap/<browser>/common/<DIRECTORY_NAME>/<SOCKET_NAME>,
// next to their own copy of the bridge.
constexpr const char* DIRECTORY_NAME = "pqcwallet";
constexpr const char* SOCKET_NAME = "browser.sock";

} // namespace BrowserTransport
