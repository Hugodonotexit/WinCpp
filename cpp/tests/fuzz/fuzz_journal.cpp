// Any bytes as a journal: parsing must not crash, and a record that parses must write back to one that parses the same.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include <wincpp/journal.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace wincpp;
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    if (const auto parsed = journal::parse(text, L"fuzz")) {
        for (const journal::Entry& entry : parsed.value().entries) {
            if (const auto line = journal::to_line(entry)) {
                const auto again = journal::parse_line(*line);
                if (!again || !(*again == entry)) {
                    std::abort();
                }
            }
        }
    }
    return 0;
}
