#pragma once

namespace SecureAlloc {

// Overwrites the whole block before returning it to malloc.
void CleanseAndFree(void* block) noexcept;

} // namespace SecureAlloc
