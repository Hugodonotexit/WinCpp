#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include <wincpp/mft.h>
#include <wincpp/treemap.h>

using namespace wincpp;
using Bytes = std::vector<std::uint8_t>;

namespace {

void put(Bytes& b, std::size_t at, std::uint64_t value, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        b[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

/// A 1024-byte record in use: the file "ab" in folder 5 with one non-resident $DATA (8192 on disk, 5000 of content).
Bytes record() {
    Bytes b(1024);
    std::memcpy(b.data(), "FILE", 4);
    put(b, 4, 0x30, 2); // update sequence array at 0x30
    put(b, 6, 3, 2); // its 3 entries: the number and one per sector
    b[0x30] = 1;
    b[510] = 1;
    b[1022] = 1;
    put(b, 0x14, 0x38, 2); // first attribute
    put(b, 0x16, 1, 2); // in use
    std::size_t o = 0x38;
    // $FILE_NAME, resident
    put(b, o, 0x30, 4);
    put(b, o + 4, 0x70, 4);
    put(b, o + 0x14, 0x18, 2);
    const std::size_t c = o + 0x18;
    put(b, c, 5, 8); // parent
    b[c + 0x40] = 2; // name length
    b[c + 0x41] = 1; // Win32 name space
    put(b, c + 0x42, 'a', 2);
    put(b, c + 0x44, 'b', 2);
    o += 0x70;
    // $DATA, non-resident
    put(b, o, 0x80, 4);
    put(b, o + 4, 0x48, 4);
    b[o + 8] = 1;
    put(b, o + 0x28, 8192, 8);
    put(b, o + 0x30, 5000, 8);
    o += 0x48;
    put(b, o, 0xFFFF'FFFF, 4);
    put(b, 0x18, o + 8, 4); // bytes used
    return b;
}

mft::Record rec(std::uint32_t parent, const wchar_t* name, bool dir, std::uint64_t alloc, std::uint64_t logical) {
    return mft::Record{parent, name, dir, alloc, logical};
}

} // namespace

TEST_CASE("runs are decoded with signed offsets", "[mft]") {
    // 2 clusters at LCN 0x10, a sparse run of 3, then 1 cluster one back (delta -1)
    const Bytes b{0x11, 0x02, 0x10, 0x03, 0x03, 0x00, 0x00, 0x11, 0x01, 0xFF, 0x00};
    const auto runs = mft::decode_runs(b);
    REQUIRE(runs);
    CHECK(*runs == std::vector<mft::Run>{{0x10, 2}, {0, 3}, {0xF, 1}});
    CHECK(mft::decode_runs(Bytes{})->empty());
}

TEST_CASE("damaged run lists are rejected", "[mft]") {
    CHECK_FALSE(mft::decode_runs(Bytes{0x09})); // 9 length bytes: wider than the 64 bits it is stored in
    CHECK_FALSE(mft::decode_runs(Bytes{0x91, 0x01, 1, 2, 3, 4, 5, 6, 7, 8, 9})); // 9 offset bytes
    CHECK_FALSE(mft::decode_runs(Bytes{0x11, 0x02})); // cut off
    // a run at the biggest LCN followed by +1 cannot be represented
    CHECK_FALSE(mft::decode_runs(Bytes{0x81, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0x11, 0x01, 0x01}));
    CHECK_FALSE(mft::decode_runs(Bytes{0x11, 0x01, 0xFF})); // a run before the start of the volume
}

TEST_CASE("the data runs of a record are found", "[mft]") {
    Bytes b(256);
    put(b, 0x14, 0x38, 2);
    put(b, 0x38, 0x80, 4);
    put(b, 0x3C, 0x48, 4);
    b[0x40] = 1; // non-resident
    put(b, 0x58, 0x40, 2); // run list at +0x40
    const std::uint8_t runs[] = {0x21, 0x18, 0x34, 0x12, 0x11, 0x08, 0xFE};
    std::memcpy(b.data() + 0x78, runs, sizeof(runs));
    const auto found = mft::data_runs(b);
    REQUIRE(found);
    CHECK(*found == std::vector<mft::Run>{{0x1234, 24}, {0x1232, 8}});
    CHECK_FALSE(mft::data_runs(Bytes(16)));
}

TEST_CASE("a record gives name, parent and sizes", "[mft]") {
    Bytes b = record();
    const auto parsed = mft::parse_record(b);
    REQUIRE(parsed);
    CHECK(parsed->base == 0);
    CHECK(parsed->record.name == L"ab");
    CHECK(parsed->record.parent == 5);
    CHECK_FALSE(parsed->record.dir);
    CHECK(parsed->record.alloc == 8192);
    CHECK(parsed->record.logical == 5000);
}

TEST_CASE("torn and unused records are rejected", "[mft]") {
    Bytes torn = record();
    torn[510] = 9; // the sector end does not carry the sequence number
    CHECK_FALSE(mft::parse_record(torn));
    Bytes unused = record();
    unused[0x16] = 0;
    CHECK_FALSE(mft::parse_record(unused));
    Bytes garbage(1024, 0xAB);
    CHECK_FALSE(mft::parse_record(garbage));
}

TEST_CASE("a record cut off anywhere is handled without reading past its end", "[mft]") {
    const Bytes whole = record();
    for (std::size_t n = 0; n < whole.size(); n += 7) {
        Bytes part(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(n));
        (void)mft::parse_record(part); // ASan and the fuzzer watch the reads; here it must simply not crash
        (void)mft::data_runs(part);
    }
    // lengths that point outside the record
    Bytes b = record();
    put(b, 0x38 + 4, 0xFFFF'FFF0, 4);
    CHECK(mft::parse_record(b)->record.name.empty());
    b = record();
    put(b, 0x38 + 0x14, 0xFFF0, 2); // the name's content offset
    CHECK_FALSE(mft::parse_record(b));
}

TEST_CASE("extension records are joined with their base", "[mft]") {
    mft::Records records;
    mft::merge(records, 40, rec(0, L"", false, 100, 90)); // an extension seen first: sizes only
    mft::merge(records, 40, rec(5, L"big.bin", false, 50, 40));
    CHECK(records.at(40).name == L"big.bin");
    CHECK(records.at(40).parent == 5);
    CHECK(records.at(40).alloc == 150);
    CHECK(records.at(40).logical == 130);
}

TEST_CASE("sizes are summed up the folders", "[mft]") {
    mft::Records records;
    records[30] = rec(5, L"docs", true, 0, 0);
    records[31] = rec(30, L"a.txt", false, 4096, 10);
    records[32] = rec(30, L"b.txt", false, 8192, 20);
    records[33] = rec(5, L"c.txt", false, 4096, 5);
    records[mft::kBadClus] = rec(5, L"$BadClus", false, 1ull << 40, 0);
    records[50] = rec(51, L"x", false, 1, 1); // a parent cycle in a damaged table
    records[51] = rec(50, L"y", true, 0, 0);
    const auto on_disk = mft::totals(records, false);
    CHECK(on_disk.at(30) == 12288);
    CHECK(on_disk.at(31) == 4096);
    CHECK(on_disk.at(mft::kRoot) == 16384);
    CHECK_FALSE(on_disk.contains(mft::kBadClus));
    CHECK(mft::totals(records, true).at(mft::kRoot) == 35);
}

TEST_CASE("paths are built from the parents", "[mft]") {
    mft::Records records;
    records[30] = rec(5, L"docs", true, 0, 0);
    records[31] = rec(30, L"a.txt", false, 1, 1);
    records[32] = rec(99, L"lost.txt", false, 1, 1);
    const auto file = mft::path_of(records, 31, L'D');
    CHECK(file.path == L"D:\\docs\\a.txt");
    CHECK(file.depth == 2);
    CHECK(mft::path_of(records, mft::kRoot, L'D').path == L"D:\\");
    CHECK(mft::path_of(records, 32, L'D').path == L"D:\\?\\lost.txt");
}

TEST_CASE("sizes are shown in binary units", "[mft]") {
    CHECK(mft::human_size(0) == L"0.0 B");
    CHECK(mft::human_size(1536) == L"1.5 KB");
    CHECK(mft::human_size(5ull << 30) == L"5.0 GB");
    CHECK(mft::human_size(3ull << 50) == L"3072.0 TB");
}

TEST_CASE("the treemap fills the rectangle and keeps the size ratios", "[treemap]") {
    const TreemapItem items[] = {{1, 600}, {2, 300}, {3, 200}, {4, 100}, {5, 100}};
    const auto cells = squarify(items, 0, 0, 400, 300);
    REQUIRE(cells.size() == 5);
    const auto area = [&](std::uint32_t id) {
        for (const TreemapCell& c : cells) {
            if (c.id == id) {
                return (c.right - c.left) * (c.bottom - c.top);
            }
        }
        return 0.0;
    };
    double total = 0;
    for (std::uint32_t id = 1; id <= 5; ++id) {
        total += area(id);
    }
    CHECK(std::abs(total - 120000.0) < 1.0);
    CHECK(std::abs(area(1) / area(2) - 2.0) < 1e-6);
    for (const TreemapCell& c : cells) {
        CHECK(c.left >= -1e-9);
        CHECK(c.top >= -1e-9);
        CHECK(c.right <= 400 + 1e-6);
        CHECK(c.bottom <= 300 + 1e-6);
    }
}

TEST_CASE("the treemap of nothing is empty", "[treemap]") {
    CHECK(squarify({}, 0, 0, 100, 100).empty());
    const TreemapItem zero[] = {{1, 0}};
    CHECK(squarify(zero, 0, 0, 100, 100).empty());
    const TreemapItem one[] = {{1, 10}, {2, 0}};
    CHECK(squarify(one, 0, 0, 0, 100).empty());
    CHECK(squarify(one, 0, 0, 100, 100).size() == 1); // items without a size get no cell
}
