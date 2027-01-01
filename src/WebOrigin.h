#pragma once

#include <string>

// Website addresses are compared as exact origins: scheme, host and port.
namespace WebOrigin {

// Converts a typed address to its canonical origin, for example
// "https://Example.com/login" or "example.com" to "https://example.com".
// International names become punycode. Only https is accepted. Text that could be
// read in more than one way is refused: credentials in the address, backslashes,
// whitespace, numeric shorthand for IP addresses and single words without a scheme.
bool Normalize(const std::string& text, std::string& origin);

// Host and optional port of a canonical origin, for display.
std::string DisplayHost(const std::string& origin);

} // namespace WebOrigin
