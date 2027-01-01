#include "FormatValidation.h"
#include "SimpleJson.h"
#include "WebOrigin.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    FormatValidation::UserFormat format = FormatValidation::UserFormat::Invalid;
    (void)FormatValidation::ValidateUserFile(data, size, &format);
    (void)FormatValidation::ValidateArchiveFile(data, size);
    (void)FormatValidation::ValidateDatabaseFile(data, size);
    (void)FormatValidation::ValidateBackupFile(data, size);

    // Accepted input must be canonical; the original parser must only not crash.
    const std::string text(reinterpret_cast<const char*>(data), size);
    SimpleJSON json;
    if (json.parseEscaped(text) && json.toEscapedString() != text) {
        std::abort();
    }
    (void)json.parseFromString(text);

    // A normalized address must be stable, or stored entries would stop matching.
    std::string origin;
    std::string again;
    if (WebOrigin::Normalize(text, origin) &&
        (!WebOrigin::Normalize(origin, again) || again != origin)) {
        std::abort();
    }
    return 0;
}
