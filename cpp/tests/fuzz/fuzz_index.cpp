// Any bytes as a change-journal reply, an index snapshot, a pipe frame and a search answer: none may crash, and
// whatever loads must save to bytes that load to the same index.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/index.h>
#include <wincpp/pipe.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace wincpp;
    const std::span<const std::uint8_t> bytes(data, size);

    index::Index built;
    index::usn_records(bytes, [&built](const index::Change& change) { built.apply(change); });
    const std::vector<std::string> words = {"a"};
    (void)built.query(words, 'C');

    if (auto loaded = index::Index::load(bytes)) {
        const index::Index& first = loaded.value().index;
        (void)first.query(words, 'C');
        const auto saved = first.snapshot(loaded.value().journal_id, loaded.value().usn);
        const auto again = index::Index::load(saved);
        if (!again || again.value().index.live() != first.live() || again.value().usn != loaded.value().usn) {
            std::abort();
        }
    }
    if (const auto frame = pipe::decode(bytes, pipe::kMaxReply)) {
        if (pipe::encode(frame.value()) != std::vector<std::uint8_t>(data, data + size)) {
            std::abort();
        }
    }
    (void)index::from_reply(std::string_view(reinterpret_cast<const char*>(data), size));
    return 0;
}
