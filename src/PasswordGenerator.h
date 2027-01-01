#pragma once

#include <cstddef>
#include <string>

// Uniformly distributed characters from the system's cryptographic generator.
// Returns an empty text if random data is not available.
std::string GeneratePassword(std::size_t length, bool symbols = true);
