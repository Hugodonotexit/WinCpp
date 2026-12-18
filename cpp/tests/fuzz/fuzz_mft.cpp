// Any bytes as an MFT record and as a run list: the parsers must not read outside them.
#include <cstddef>
#include <cstdint>
#include <vector>

#include <wincpp/mft.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace wincpp;
    const std::span<const std::uint8_t> input(data, size);
    (void)mft::decode_runs(input);
    (void)mft::data_runs(input);
    std::vector<std::uint8_t> record(input.begin(), input.end()); // parse_record fixes the record up in place
    if (auto parsed = mft::parse_record(record)) {
        mft::Records records;
        mft::merge(records, static_cast<std::uint32_t>(parsed->base), std::move(parsed->record));
        (void)mft::totals(records, false);
        (void)mft::path_of(records, static_cast<std::uint32_t>(parsed->base), L'C');
    }
    return 0;
}
