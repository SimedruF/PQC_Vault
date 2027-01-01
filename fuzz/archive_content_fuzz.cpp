#include "ArchiveContent.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

// The contents are authenticated, but an archive may come from someone who knows the
// password. Anything accepted must have a single encoding and recover its exact size.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::vector<std::uint8_t> input(data, data + size);
    for (const bool legacy : {false, true}) {
        ArchiveContent::Contents contents;
        if (!(legacy ? ArchiveContent::DecodeLegacy(input, contents)
                     : ArchiveContent::Decode(input, contents))) {
            continue;
        }
        std::vector<std::uint8_t> encoded;
        if (!ArchiveContent::Encode(contents, encoded) || (!legacy && encoded != input)) {
            std::abort();
        }
        for (const auto& [name, entry] : contents.files) {
            (void)name;
            std::vector<std::uint8_t> original;
            if (entry.size <= 16U * 1024U * 1024U && ArchiveContent::Unpack(entry, original) &&
                original.size() != entry.size) {
                std::abort();
            }
        }
    }
    return 0;
}
