#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include <wincpp/utf16.h>

#include "helpers.h"
#include "zipfile.h"

using namespace wincpp;
namespace zip = wincpp::files::zip;

namespace {

template <typename T>
T at(const std::vector<std::uint8_t>& bytes, std::size_t place) {
    T value{};
    REQUIRE(place + sizeof(T) <= bytes.size());
    std::memcpy(&value, bytes.data() + place, sizeof(T));
    return value;
}

std::vector<std::uint8_t> bytes_of(const std::filesystem::path& file) {
    const std::string text = test::read_text(file);
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

/// Reads an archive the way any ZIP program does: from the closing record to the list, from the list to each file.
/// The value: every file's bytes by its name; a folder has none.
std::map<std::string, std::string> unpacked(const std::vector<std::uint8_t>& archive) {
    std::map<std::string, std::string> out;
    REQUIRE(archive.size() >= 22);
    const std::size_t end = archive.size() - 22; // no comment is written
    REQUIRE(at<std::uint32_t>(archive, end) == 0x06054B50);
    const std::size_t count = at<std::uint16_t>(archive, end + 10);
    std::size_t place = at<std::uint32_t>(archive, end + 16);
    REQUIRE(place + at<std::uint32_t>(archive, end + 12) == end);
    for (std::size_t i = 0; i < count; ++i) {
        REQUIRE(at<std::uint32_t>(archive, place) == 0x02014B50);
        const auto method = at<std::uint16_t>(archive, place + 10);
        const auto crc = at<std::uint32_t>(archive, place + 16);
        const std::size_t packed = at<std::uint32_t>(archive, place + 20), size = at<std::uint32_t>(archive, place + 24);
        const std::size_t name_bytes = at<std::uint16_t>(archive, place + 28), extra = at<std::uint16_t>(archive, place + 30);
        const std::size_t local = at<std::uint32_t>(archive, place + 42);
        const std::string name(archive.begin() + static_cast<std::ptrdiff_t>(place + 46), archive.begin() + static_cast<std::ptrdiff_t>(place + 46 + name_bytes));
        place += 46 + name_bytes + extra;
        // the file's own header says the same
        REQUIRE(at<std::uint32_t>(archive, local) == 0x04034B50);
        REQUIRE(at<std::uint16_t>(archive, local + 8) == method);
        REQUIRE(at<std::uint32_t>(archive, local + 14) == crc);
        REQUIRE(at<std::uint16_t>(archive, local + 26) == name_bytes);
        const std::size_t data = local + 30 + name_bytes + at<std::uint16_t>(archive, local + 28);
        REQUIRE(data + packed <= archive.size());
        std::string plain(size, '\0');
        if (method == 0) {
            REQUIRE(packed == size);
            std::memcpy(plain.data(), archive.data() + data, size);
        } else {
            REQUIRE(method == 8);
            z_stream stream{};
            REQUIRE(inflateInit2(&stream, -15) == Z_OK);
            stream.next_in = const_cast<Bytef*>(archive.data() + data);
            stream.avail_in = static_cast<uInt>(packed);
            stream.next_out = reinterpret_cast<Bytef*>(plain.data());
            stream.avail_out = static_cast<uInt>(size);
            const int result = size == 0 ? Z_STREAM_END : inflate(&stream, Z_FINISH);
            inflateEnd(&stream);
            REQUIRE(result == Z_STREAM_END);
            REQUIRE(stream.avail_in == 0);
        }
        REQUIRE(crc32(0, reinterpret_cast<const Bytef*>(plain.data()), static_cast<uInt>(plain.size())) == crc);
        REQUIRE(out.emplace(name, std::move(plain)).second);
    }
    REQUIRE(place == end);
    return out;
}

} // namespace

TEST_CASE("a ZIP entry's header and the archive's list are laid out as the format says", "[zip]") {
    zip::Entry entry;
    entry.name = "dir/a.txt";
    entry.crc = 0x11223344;
    entry.packed = 5;
    entry.size = 9;
    entry.method = 8;
    entry.time = 0x6000;
    entry.date = 0x5A21;
    entry.attributes = 0x20;
    entry.offset = 100;
    const std::vector<std::uint8_t> local = zip::local_header(entry, false);
    REQUIRE(local.size() == 30 + entry.name.size());
    CHECK(at<std::uint32_t>(local, 0) == 0x04034B50);
    CHECK(at<std::uint16_t>(local, 4) == 20);
    CHECK(at<std::uint16_t>(local, 6) == 0x0800); // the name is UTF-8
    CHECK(at<std::uint16_t>(local, 8) == 8);
    CHECK(at<std::uint32_t>(local, 14) == 0x11223344);
    CHECK(at<std::uint32_t>(local, 18) == 5);
    CHECK(at<std::uint32_t>(local, 22) == 9);
    CHECK(std::string(local.begin() + 30, local.end()) == "dir/a.txt");

    // with room for big sizes: both 32-bit fields are full, the real ones follow the name
    const std::vector<std::uint8_t> wide = zip::local_header(entry, true);
    REQUIRE(wide.size() == local.size() + 20);
    CHECK(at<std::uint16_t>(wide, 4) == 45);
    CHECK(at<std::uint32_t>(wide, 18) == 0xFFFFFFFF);
    CHECK(at<std::uint32_t>(wide, 22) == 0xFFFFFFFF);
    CHECK(at<std::uint16_t>(wide, local.size()) == 0x0001);
    CHECK(at<std::uint64_t>(wide, local.size() + 4) == 9);
    CHECK(at<std::uint64_t>(wide, local.size() + 12) == 5);

    const std::vector<zip::Entry> one = {entry};
    const std::vector<std::uint8_t> list = zip::directory(one, 500);
    REQUIRE(list.size() == 46 + entry.name.size() + 22);
    CHECK(at<std::uint32_t>(list, 0) == 0x02014B50);
    CHECK(at<std::uint32_t>(list, 38) == 0x20);
    CHECK(at<std::uint32_t>(list, 42) == 100);
    const std::size_t end = list.size() - 22;
    CHECK(at<std::uint32_t>(list, end) == 0x06054B50);
    CHECK(at<std::uint16_t>(list, end + 10) == 1);
    CHECK(at<std::uint32_t>(list, end + 12) == end);
    CHECK(at<std::uint32_t>(list, end + 16) == 500);
}

TEST_CASE("an archive past 4 GB or 65,534 entries gets the ZIP64 records", "[zip]") {
    zip::Entry distant;
    distant.name = "big.bin";
    distant.size = 5ULL << 30;
    distant.packed = 100;
    distant.offset = 6ULL << 30;
    const std::vector<zip::Entry> one = {distant};
    const std::vector<std::uint8_t> list = zip::directory(one, 7ULL << 30);
    // the entry: full 32-bit fields for size and place, the real ones behind the name; the packed size fits and stays
    CHECK(at<std::uint32_t>(list, 20) == 100);
    CHECK(at<std::uint32_t>(list, 24) == 0xFFFFFFFF);
    CHECK(at<std::uint32_t>(list, 42) == 0xFFFFFFFF);
    REQUIRE(at<std::uint16_t>(list, 30) == 20);
    const std::size_t extra = 46 + distant.name.size();
    CHECK(at<std::uint16_t>(list, extra) == 0x0001);
    CHECK(at<std::uint16_t>(list, extra + 2) == 16);
    CHECK(at<std::uint64_t>(list, extra + 4) == (5ULL << 30));
    CHECK(at<std::uint64_t>(list, extra + 12) == (6ULL << 30));
    const std::size_t entry_bytes = extra + 20, end = list.size() - 22;
    REQUIRE(list.size() == entry_bytes + 56 + 20 + 22);
    CHECK(at<std::uint32_t>(list, entry_bytes) == 0x06064B50);
    CHECK(at<std::uint64_t>(list, entry_bytes + 24) == 1);
    CHECK(at<std::uint64_t>(list, entry_bytes + 40) == entry_bytes);
    CHECK(at<std::uint64_t>(list, entry_bytes + 48) == (7ULL << 30));
    CHECK(at<std::uint32_t>(list, entry_bytes + 56) == 0x07064B50);
    CHECK(at<std::uint64_t>(list, entry_bytes + 64) == (7ULL << 30) + entry_bytes);
    CHECK(at<std::uint32_t>(list, end + 16) == 0xFFFFFFFF);

    std::vector<zip::Entry> many(70'000);
    for (std::size_t i = 0; i < many.size(); ++i) {
        many[i].name = std::to_string(i);
    }
    const std::vector<std::uint8_t> long_list = zip::directory(many, 0);
    const std::size_t long_end = long_list.size() - 22;
    CHECK(at<std::uint16_t>(long_list, long_end + 10) == 0xFFFF);
    CHECK(at<std::uint32_t>(long_list, long_end - 20) == 0x07064B50);
    CHECK(at<std::uint64_t>(long_list, long_end - 20 - 56 + 32) == 70'000);
}

TEST_CASE("files and folders are packed and come back byte for byte", "[zip]") {
    const test::TempDir dir;
    const std::filesystem::path root = dir.path / L"in";
    std::filesystem::create_directories(root / L"docs" / L"deep");
    std::filesystem::create_directories(root / L"docs" / L"empty");
    std::string text;
    for (int i = 0; i < 4000; ++i) {
        text += "line " + std::to_string(i) + " of a text that packs well\n";
    }
    std::string noise(50'000, '\0'); // nothing to gain: stored as it is
    unsigned seed = 12345;
    for (char& c : noise) {
        seed = seed * 1664525U + 1013904223U;
        c = static_cast<char>(seed >> 24);
    }
    std::string big; // past the size that is packed whole: written piece by piece
    big.reserve(34U << 20);
    while (big.size() < (33U << 20)) {
        big += text;
    }
    const std::wstring odd = L"\x65E5\x672C\x8A9E \x00E4.txt"; // a name outside ASCII
    test::write_text(root / L"docs" / L"a.txt", text);
    test::write_text(root / L"docs" / L"deep" / L"noise.bin", noise);
    test::write_text(root / L"docs" / L"deep" / L"nothing", "");
    test::write_text(root / L"docs" / odd, "x");
    test::write_text(root / L"alone.txt", "alone");
    test::write_text(root / L"big.log", big);
    test::write_text(root / L"left out.txt", "not asked for");
    for (int i = 0; i < 300; ++i) { // more files than workers and their window
        test::write_text(root / L"docs" / (L"n" + std::to_wstring(i) + L".txt"), "file " + std::to_string(i) + text.substr(0, static_cast<std::size_t>(i) * 7));
    }

    const std::filesystem::path made = root / L"out.zip"; // in the folder it packs from, as the file manager makes it
    const std::vector<std::wstring> names = {L"docs", L"alone.txt", L"big.log"};
    REQUIRE(zip::pack(root.native(), names, made.native()) == 0);
    const std::vector<std::uint8_t> archive = bytes_of(made);
    const std::map<std::string, std::string> back = unpacked(archive);
    CHECK(back.size() == 3 + 300 + 4 + 2); // three folders, the numbered files, four more in docs, two beside it
    CHECK(back.at("docs/") == "");
    CHECK(back.at("docs/empty/") == "");
    CHECK(back.at("docs/a.txt") == text);
    CHECK(back.at("docs/deep/noise.bin") == noise);
    CHECK(back.at("docs/deep/nothing") == "");
    CHECK(back.at("docs/" + to_utf8(odd)) == "x");
    CHECK(back.at("alone.txt") == "alone");
    CHECK(back.at("big.log") == big);
    CHECK(back.at("docs/n299.txt") == "file 299" + text.substr(0, 299 * 7));
    CHECK(!back.contains("left out.txt"));
    CHECK(archive.size() < big.size() / 8); // the text was packed, not stored
    // the same files give the same archive: the workers' order does not show
    const std::filesystem::path again = dir.path / L"again.zip";
    REQUIRE(zip::pack(root.native(), names, again.native()) == 0);
    CHECK(bytes_of(again) == archive);
}

TEST_CASE("packing says what went wrong and leaves no half archive", "[zip]") {
    const test::TempDir dir;
    test::write_text(dir.path / L"a.txt", "a");
    const std::vector<std::wstring> missing = {L"a.txt", L"not there.txt"};
    CHECK(zip::pack(dir.path.native(), missing, (dir.path / L"x.zip").native()) == ERROR_FILE_NOT_FOUND);
    CHECK(!std::filesystem::exists(dir.path / L"x.zip"));
    for (const wchar_t* bad : {L"", L"..", L"..\\up", L"a/b", L"C:x"}) { // only names of the folder itself
        const std::vector<std::wstring> names = {L"a.txt", bad};
        CHECK(zip::pack(dir.path.native(), names, (dir.path / L"y.zip").native()) == ERROR_INVALID_NAME);
        CHECK(!std::filesystem::exists(dir.path / L"y.zip"));
    }
    // an archive of that name is there already: it is not written over
    test::write_text(dir.path / L"taken.zip", "mine");
    const std::vector<std::wstring> one = {L"a.txt"};
    CHECK(zip::pack(dir.path.native(), one, (dir.path / L"taken.zip").native()) == ERROR_FILE_EXISTS);
    CHECK(test::read_text(dir.path / L"taken.zip") == "mine");
}

TEST_CASE("an archive's closing records and list are read back, the ZIP64 ones too", "[zip]") {
    std::vector<zip::Entry> entries(3);
    entries[0] = {"docs/", 0, 0, 0, 0, 0, 0x6000, 0x5A21, FILE_ATTRIBUTE_DIRECTORY};
    entries[1] = {"docs/a.txt", 0x11223344, 40, 100, 35, 8, 0x6000, 0x5A21, 0};
    entries[2] = {"big.bin", 0x55667788, 5'000'000'000ULL, 6'000'000'000ULL, 200, 8, 0x6000, 0x5A21, 0};
    const std::uint64_t at = 5'000'001'000ULL; // past 4 GB: the ZIP64 records are written
    const std::vector<std::uint8_t> tail = zip::directory(entries, at);
    const auto end = zip::end_of(tail, at);
    REQUIRE(end.has_value());
    CHECK(end->at == at);
    CHECK(end->entries == 3);
    REQUIRE(end->size < tail.size());
    const auto back = zip::entries_of(std::span<const std::uint8_t>(tail).first(static_cast<std::size_t>(end->size)), end->entries);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == 3);
    CHECK((*back)[1].name == "docs/a.txt");
    CHECK((*back)[1].crc == 0x11223344);
    CHECK((*back)[1].packed == 40);
    CHECK((*back)[1].size == 100);
    CHECK((*back)[1].offset == 35);
    CHECK((*back)[1].method == 8);
    CHECK((*back)[2].packed == 5'000'000'000ULL);
    CHECK((*back)[2].size == 6'000'000'000ULL);
    CHECK((*back)[2].offset == 200);

    // a small archive has the short record only; a comment after it is stepped over
    entries.pop_back();
    std::vector<std::uint8_t> small = zip::directory(entries, 300);
    const auto plain = zip::end_of(small, 300);
    REQUIRE(plain.has_value());
    CHECK(plain->at == 300);
    CHECK(plain->entries == 2);
    small[small.size() - 2] = 5; // the comment's length
    small.insert(small.end(), {'h', 'e', 'l', 'l', 'o'});
    CHECK(zip::end_of(small, 300).has_value());

    // not an archive, a list cut short, more entries claimed than there are
    CHECK(!zip::end_of(std::vector<std::uint8_t>(100, 0), 0));
    CHECK(!zip::end_of({}, 0));
    CHECK(!zip::entries_of(std::span<const std::uint8_t>(tail).first(60), 3));
    CHECK(!zip::entries_of(std::span<const std::uint8_t>(tail).first(static_cast<std::size_t>(end->size)), 4));
    CHECK(!zip::entries_of(std::vector<std::uint8_t>(200, 0), 2));
}

TEST_CASE("an entry's name becomes a place inside the folder, or is refused", "[zip]") {
    CHECK(zip::place_of("a.txt") == L"a.txt");
    CHECK(zip::place_of("docs/deep/a.txt") == L"docs\\deep\\a.txt");
    CHECK(zip::place_of("docs/") == L"docs");
    CHECK(zip::place_of("docs\\a.txt") == L"docs\\a.txt"); // archives made on Windows by careless programs
    CHECK(zip::place_of("./a//b") == L"a\\b");
    CHECK(zip::place_of(to_utf8(L"\x65E5\x672C/\x00E4.txt")) == L"\x65E5\x672C\\\x00E4.txt");
    for (const char* bad : {"", "/", "..", "../a", "a/../../b", "a/..", "/etc/passwd", "\\Windows\\x", "C:/x", "C:x", "a/b:stream", "a?b", "a*b", "a<b", "a|b", "a\"b",
             "NUL", "nul.txt", "docs/COM1", "LPT9.log", "a\tb", "end. ", "dot.", "a /b"}) {
        INFO(bad);
        CHECK(!zip::place_of(bad));
    }
    CHECK(zip::place_of("null.txt") == L"null.txt");
    CHECK(zip::place_of("COM10") == L"COM10");
    CHECK(zip::place_of("...x") == L"...x");
}

namespace {

/// An archive of our own making, entry by entry: what no packer would write can be written here.
struct Made {
    std::vector<std::uint8_t> bytes;
    std::vector<zip::Entry> entries;

    void add(const std::string& name, const std::string& plain, std::uint16_t method = 0) {
        zip::Entry entry;
        entry.name = name;
        entry.crc = static_cast<std::uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(plain.data()), static_cast<uInt>(plain.size())));
        entry.size = entry.packed = plain.size();
        entry.offset = bytes.size();
        entry.method = method;
        entry.date = 0x5A21;
        const std::vector<std::uint8_t> head = zip::local_header(entry, false);
        bytes.insert(bytes.end(), head.begin(), head.end());
        bytes.insert(bytes.end(), plain.begin(), plain.end());
        entries.push_back(entry);
    }
    std::filesystem::path write(const std::filesystem::path& to) {
        std::vector<std::uint8_t> all = bytes;
        const std::vector<std::uint8_t> list = zip::directory(entries, bytes.size());
        all.insert(all.end(), list.begin(), list.end());
        test::write_text(to, std::string(all.begin(), all.end()));
        return to;
    }
};

std::size_t files_under(const std::filesystem::path& folder) {
    std::size_t n = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
        (void)entry;
        ++n;
    }
    return n;
}

} // namespace

TEST_CASE("an archive is unpacked into a folder, every file as it was packed", "[zip]") {
    const test::TempDir dir;
    const std::filesystem::path root = dir.path / L"in";
    std::filesystem::create_directories(root / L"docs" / L"deep");
    std::filesystem::create_directories(root / L"docs" / L"empty");
    std::string text;
    for (int i = 0; i < 4000; ++i) {
        text += "line " + std::to_string(i) + " of a text that packs well\n";
    }
    std::string big;
    while (big.size() < (33U << 20)) { // past the unpacker's buffers many times over, and packed piece by piece
        big += text;
    }
    std::string noise(300'000, '\0');
    unsigned seed = 777;
    for (char& c : noise) {
        seed = seed * 1664525U + 1013904223U;
        c = static_cast<char>(seed >> 24);
    }
    const std::wstring odd = L"\x65E5\x672C\x8A9E \x00E4.txt";
    test::write_text(root / L"docs" / L"a.txt", text);
    test::write_text(root / L"docs" / L"deep" / L"noise.bin", noise);
    test::write_text(root / L"docs" / L"deep" / L"nothing", "");
    test::write_text(root / L"docs" / odd, "x");
    test::write_text(root / L"big.log", big);
    for (int i = 0; i < 300; ++i) {
        test::write_text(root / L"docs" / (L"n" + std::to_wstring(i) + L".txt"), "file " + std::to_string(i) + text.substr(0, static_cast<std::size_t>(i) * 7));
    }
    const std::filesystem::path made = dir.path / L"out.zip";
    const std::vector<std::wstring> names = {L"docs", L"big.log"};
    REQUIRE(zip::pack(root.native(), names, made.native()) == 0);

    const std::filesystem::path out = dir.path / L"out";
    std::filesystem::create_directories(out);
    REQUIRE(zip::unpack(made.native(), out.native()) == 0);
    CHECK(files_under(out) == files_under(root));
    CHECK(test::read_text(out / L"docs" / L"a.txt") == text);
    CHECK(test::read_text(out / L"docs" / L"deep" / L"noise.bin") == noise);
    CHECK(test::read_text(out / L"docs" / L"deep" / L"nothing") == "");
    CHECK(test::read_text(out / L"docs" / odd) == "x");
    CHECK(test::read_text(out / L"big.log") == big);
    CHECK(test::read_text(out / L"docs" / L"n299.txt") == "file 299" + text.substr(0, 299 * 7));
    CHECK(std::filesystem::is_directory(out / L"docs" / L"empty"));
    // the time a file was written comes back, to the two seconds a ZIP keeps
    const auto before = std::filesystem::last_write_time(root / L"docs" / L"a.txt"), after = std::filesystem::last_write_time(out / L"docs" / L"a.txt");
    CHECK(std::chrono::abs(before - after) <= std::chrono::seconds(2));
}

TEST_CASE("an archive that leads out of the folder, is damaged or is none unpacks nothing wrong", "[zip]") {
    const test::TempDir dir;
    const std::filesystem::path out = dir.path / L"out";
    std::filesystem::create_directories(out);

    Made fine;
    fine.add("a.txt", "alpha");
    fine.add("sub/b.txt", "beta"); // no entry for the folder itself: it is made all the same
    fine.add("A.TXT", "later");    // the same file to Windows: the later entry stays
    REQUIRE(zip::unpack(fine.write(dir.path / L"fine.zip").native(), out.native()) == 0);
    CHECK(test::read_text(out / L"a.txt") == "later");
    CHECK(test::read_text(out / L"sub" / L"b.txt") == "beta");

    for (const char* bad : {"../escaped.txt", "sub/../../escaped.txt", "/escaped.txt", "C:/escaped.txt", "x/NUL"}) {
        INFO(bad);
        const std::filesystem::path into = dir.path / L"guarded";
        std::filesystem::create_directories(into);
        Made way_out;
        way_out.add("first.txt", "written before the bad name is met, were the names not all looked at first");
        way_out.add(bad, "out");
        CHECK(zip::unpack(way_out.write(dir.path / L"bad.zip").native(), into.native()) == ERROR_INVALID_NAME);
        CHECK(files_under(into) == 0);
        CHECK(!std::filesystem::exists(dir.path / L"escaped.txt"));
    }

    const std::filesystem::path into = dir.path / L"damaged";
    std::filesystem::create_directories(into);
    Made wrong_sum;
    wrong_sum.add("a.txt", "alpha");
    wrong_sum.bytes.back() ^= 1; // one bit of the file's bytes
    CHECK(zip::unpack(wrong_sum.write(dir.path / L"sum.zip").native(), into.native()) == ERROR_CRC);
    CHECK(!std::filesystem::exists(into / L"a.txt")); // not left as if it were whole

    Made not_packed;
    not_packed.add("a.txt", "these bytes are no deflate stream at all", 8);
    CHECK(zip::unpack(not_packed.write(dir.path / L"stream.zip").native(), into.native()) == ERROR_FILE_CORRUPT);
    Made unknown;
    unknown.add("a.txt", "alpha", 12); // bzip2
    CHECK(zip::unpack(unknown.write(dir.path / L"method.zip").native(), into.native()) == ERROR_NOT_SUPPORTED);
    Made locked;
    locked.add("a.txt", "alpha");
    locked.entries[0].flags = 1;
    std::vector<std::uint8_t> list = zip::directory(locked.entries, locked.bytes.size());
    list[8] |= 1; // the list says: with a password
    std::vector<std::uint8_t> all = locked.bytes;
    all.insert(all.end(), list.begin(), list.end());
    test::write_text(dir.path / L"locked.zip", std::string(all.begin(), all.end()));
    CHECK(zip::unpack((dir.path / L"locked.zip").native(), into.native()) == ERROR_NOT_SUPPORTED);
    Made beyond;
    beyond.add("a.txt", "alpha");
    beyond.entries[0].offset = 5000; // a place past the end of the file
    CHECK(zip::unpack(beyond.write(dir.path / L"beyond.zip").native(), into.native()) == ERROR_FILE_CORRUPT);

    test::write_text(dir.path / L"text.zip", "this is not an archive, only a file with that ending");
    CHECK(zip::unpack((dir.path / L"text.zip").native(), into.native()) == ERROR_FILE_CORRUPT);
    test::write_text(dir.path / L"empty.zip", "");
    CHECK(zip::unpack((dir.path / L"empty.zip").native(), into.native()) == ERROR_FILE_CORRUPT);
    CHECK(zip::unpack((dir.path / L"not there.zip").native(), into.native()) == ERROR_FILE_NOT_FOUND);
    CHECK(files_under(into) == 0);
}

// Not part of a normal run: wincpp-tests "[.unzipbench]" with WINCPP_BENCH_UNZIP naming an archive unpacks it five
// times into the temporary folder and prints how long each took.
TEST_CASE("how long unpacking an archive takes", "[.unzipbench]") {
    char* archive = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&archive, &length, "WINCPP_BENCH_UNZIP") != 0 || archive == nullptr) {
        SKIP("WINCPP_BENCH_UNZIP is not set");
    }
    const std::filesystem::path from(to_wide(archive));
    free(archive);
    const test::TempDir dir;
    for (int run = 0; run < 5; ++run) {
        const std::filesystem::path into = dir.path / (L"run" + std::to_wstring(run));
        std::filesystem::create_directories(into);
        const auto start = std::chrono::steady_clock::now();
        const DWORD code = zip::unpack(from.native(), into.native());
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("run %d: %.3f s, code %lu, %zu files and folders\n", run, seconds, code, files_under(into));
    }
}

// Not part of a normal run: wincpp-tests "[.zipbench]" with WINCPP_BENCH_ZIP naming a folder packs it five times
// into the temporary folder and prints how long each took.
TEST_CASE("how long packing a folder takes", "[.zipbench]") {
    char* folder = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&folder, &length, "WINCPP_BENCH_ZIP") != 0 || folder == nullptr) {
        SKIP("WINCPP_BENCH_ZIP is not set");
    }
    const std::filesystem::path from(to_wide(folder));
    free(folder);
    const test::TempDir dir;
    const std::vector<std::wstring> names = {from.filename().native()};
    for (int run = 0; run < 5; ++run) {
        const std::filesystem::path made = dir.path / (L"bench" + std::to_wstring(run) + L".zip");
        const auto start = std::chrono::steady_clock::now();
        const DWORD code = zip::pack(from.parent_path().native(), names, made.native());
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("run %d: %.3f s, code %lu, %.1f MB\n", run, seconds, code, static_cast<double>(std::filesystem::file_size(made)) / (1 << 20));
    }
}

TEST_CASE("packing and unpacking say how far they are, and stop when they are told to", "[zip]") {
    const test::TempDir dir;
    std::string text;
    while (text.size() < (9U << 20)) { // one that goes piece by piece, beside small ones
        text += "a line of text " + std::to_string(text.size()) + "\n";
    }
    std::filesystem::create_directories(dir.path / L"in");
    test::write_text(dir.path / L"in" / L"big.txt", text);
    for (int i = 0; i < 20; ++i) {
        test::write_text(dir.path / L"in" / (std::to_wstring(i) + L".txt"), "123");
    }
    const std::vector<std::wstring> names = {L"in"};
    const std::wstring archive = (dir.path / L"a.zip").native();
    zip::Progress packing;
    REQUIRE(zip::pack(dir.path.native(), names, archive, &packing) == 0);
    CHECK(packing.total == text.size() + 60);
    CHECK(packing.done == packing.total);
    std::filesystem::create_directories(dir.path / L"out");
    zip::Progress unpacking;
    REQUIRE(zip::unpack(archive, (dir.path / L"out").native(), &unpacking) == 0);
    CHECK(unpacking.total == text.size() + 60);
    CHECK(unpacking.done == unpacking.total);

    zip::Progress stopped;
    stopped.cancel = true;
    CHECK(zip::pack(dir.path.native(), names, (dir.path / L"b.zip").native(), &stopped) == ERROR_CANCELLED);
    CHECK(!std::filesystem::exists(dir.path / L"b.zip"));
    std::filesystem::create_directories(dir.path / L"none");
    CHECK(zip::unpack(archive, (dir.path / L"none").native(), &stopped) == ERROR_CANCELLED);
    CHECK(files_under(dir.path / L"none") <= 1); // its folder at most
    // told in the middle of it
    zip::Progress midway;
    std::thread stopper([&midway] {
        while (midway.done == 0) {
            std::this_thread::yield();
        }
        midway.cancel = true;
    });
    const DWORD code = zip::pack(dir.path.native(), names, (dir.path / L"c.zip").native(), &midway);
    stopper.join();
    CHECK((code == ERROR_CANCELLED || midway.done == midway.total));
    CHECK(std::filesystem::exists(dir.path / L"c.zip") == (code == 0));
}

TEST_CASE("the time left is told once it can be", "[zip]") {
    CHECK(!zip::seconds_left(0, 100, 5000));
    CHECK(!zip::seconds_left(10, 100, 1999)); // too early to say
    CHECK(!zip::seconds_left(100, 100, 5000));
    CHECK(!zip::seconds_left(120, 100, 5000));
    CHECK(zip::seconds_left(50, 100, 10'000) == 11);
    CHECK(zip::seconds_left(1, 3, 2000) == 5);
    CHECK(!zip::seconds_left(1, ~0ULL, 2000));
}
