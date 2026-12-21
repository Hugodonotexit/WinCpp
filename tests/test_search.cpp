#include <fstream>
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <wincpp/content.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/processes.h>
#include <wincpp/utf16.h>

#include "helpers.h"

using namespace wincpp;

namespace {

constexpr std::uint64_t kRootRecord = 5;

/// One USN_RECORD_V2 as Windows writes it, padded to eight bytes.
std::vector<std::uint8_t> usn_record(std::uint64_t file, std::uint64_t parent, std::uint32_t reason, std::wstring_view name) {
    const std::size_t length = (60 + name.size() * 2 + 7) / 8 * 8;
    std::vector<std::uint8_t> out(length);
    const auto put = [&out](std::size_t at, auto value) { std::memcpy(out.data() + at, &value, sizeof(value)); };
    put(0, static_cast<std::uint32_t>(length));
    put(4, std::uint16_t{2});
    put(8, file);
    put(16, parent);
    put(40, reason);
    put(56, static_cast<std::uint16_t>(name.size() * 2));
    put(58, std::uint16_t{60});
    std::memcpy(out.data() + 60, name.data(), name.size() * 2);
    return out;
}

std::vector<std::uint8_t> usn_reply(std::uint64_t next, const std::vector<std::vector<std::uint8_t>>& records) {
    std::vector<std::uint8_t> out(8);
    std::memcpy(out.data(), &next, 8);
    for (const auto& record : records) {
        out.insert(out.end(), record.begin(), record.end());
    }
    return out;
}

/// C:\ with Users\me\Report.TXT, Users\me\notes.txt and Windows\notepad.exe.
index::Index small_drive() {
    index::Index index;
    index.insert(kRootRecord, kRootRecord, ".");
    index.insert(30, kRootRecord, "Users");
    index.insert(31, 30, "me");
    index.insert(32, 31, "Report.TXT");
    index.insert(33, 31, "notes.txt");
    index.insert(40, kRootRecord, "Windows");
    index.insert(41, 40, "notepad.exe");
    return index;
}

std::vector<std::string> words(std::string_view typed) {
    return index::split_words(typed);
}

} // namespace

TEST_CASE("change-journal replies are read record by record", "[search]") {
    const auto reply = usn_reply(777, {usn_record(0x0001'0000'0000'0020ULL, 5, index::kReasonCreate, L"a.txt"), usn_record(33, 5, index::kReasonDelete, L"\x0444\x0430\x0439\x043B")});
    std::vector<index::Change> seen;
    const auto next = index::usn_records(reply, [&seen](const index::Change& change) { seen.push_back(change); });
    REQUIRE(next == 777);
    REQUIRE(seen.size() == 2);
    CHECK(seen[0].file == 0x0001'0000'0000'0020ULL);
    CHECK(seen[0].name == "a.txt");
    CHECK(seen[1].reason == index::kReasonDelete);
    CHECK(seen[1].name == to_utf8(L"\x0444\x0430\x0439\x043B"));

    SECTION("a reply too short to hold a position is nothing") {
        CHECK(!index::usn_records(std::span(reply).first(7), [](const index::Change&) { FAIL("no record expected"); }));
    }
    SECTION("a record that does not fit ends the reading without a crash") {
        for (std::size_t cut = 8; cut < reply.size(); ++cut) {
            std::size_t count = 0;
            CHECK(index::usn_records(std::span(reply).first(cut), [&count](const index::Change&) { ++count; }) == 777);
            CHECK(count <= 2);
        }
    }
    SECTION("lying lengths, name positions and versions are refused") {
        auto record = usn_record(32, 5, 0, L"a.txt");
        const auto with = [&record](std::size_t at, std::uint16_t value) {
            auto bad = record;
            std::memcpy(bad.data() + at, &value, 2);
            std::size_t count = 0;
            index::usn_records(usn_reply(1, {bad}), [&count](const index::Change&) { ++count; });
            return count;
        };
        CHECK(with(4, 3) == 0);      // version 3 has another layout
        CHECK(with(56, 4000) == 0);  // a name longer than the record
        CHECK(with(58, 10) == 0);    // a name inside the fixed part
        CHECK(with(56, 7) == 0);     // half a character
        CHECK(with(0, 0xFFFF) == 0); // a record longer than the reply
        CHECK(with(56, 10) == 1);
    }
}

TEST_CASE("the index follows creates, renames, moves and deletes", "[search]") {
    index::Index index = small_drive();
    CHECK(index.live() == 7);
    CHECK(index.path(32, 'C') == "C:\\Users\\me\\Report.TXT");
    CHECK(index.path(41, 'D') == "D:\\Windows\\notepad.exe");

    index.apply({32, 40, index::kReasonRenameNew, "moved.txt"}); // renamed and moved in one record
    CHECK(index.path(32, 'C') == "C:\\Windows\\moved.txt");
    CHECK(index.live() == 7);

    index.apply({33, 31, index::kReasonCreate | index::kReasonDelete, "notes.txt"}); // made and deleted before the record closed
    CHECK(!index.get(33));
    CHECK(index.live() == 6);
    index.remove(33); // twice does nothing
    CHECK(index.live() == 6);

    SECTION("the sequence number of a file reference is not part of the record number") {
        index.insert(0x00AB'0000'0000'0064ULL, 0x0003'0000'0000'0028ULL, "x.dll");
        CHECK(index.path(100, 'C') == "C:\\Windows\\x.dll");
    }
    SECTION("absurd input is ignored") {
        index.insert(index::kMaxRecords, kRootRecord, "far.txt");
        index.insert(50, kRootRecord, "");
        index.insert(51, kRootRecord, std::string(70'000, 'a'));
        CHECK(index.live() == 6);
    }
    SECTION("a loop of parents ends") {
        index.insert(60, 61, "a");
        index.insert(61, 60, "b");
        CHECK(index.path(60, 'C').size() < 2000);
    }
    SECTION("a parent that is gone leaves a shorter path") {
        index.remove(40);
        CHECK(index.path(41, 'C') == "C:\\notepad.exe");
    }
}

TEST_CASE("names are matched without regard to case, also outside ASCII", "[search]") {
    CHECK(index::contains_word("Report.TXT", "report"));
    CHECK(index::contains_word("Report.TXT", ".txt"));
    CHECK(index::contains_word("aab", "ab"));
    CHECK(!index::contains_word("Report.TXT", "reports"));
    CHECK(!index::contains_word("a", "ab"));
    CHECK(index::contains_word("anything", ""));
    const std::string russian = to_utf8(L"\x041E\x0442\x0447\x0451\x0442.docx"); // "Отчёт.docx"
    CHECK(index::contains_word(russian, to_utf8(L"\x043E\x0442\x0447")));
    CHECK(index::lower(russian) == to_utf8(L"\x043E\x0442\x0447\x0451\x0442.docx"));
    CHECK(index::split_words("  Hello\tWORLD \n") == std::vector<std::string>{"hello", "world"});
    CHECK(index::split_words(" \t ").empty());
}

TEST_CASE("a search finds every word and ranks programs first", "[search]") {
    index::Index index = small_drive();
    index.insert(70, kRootRecord, "ProgramData");
    index.insert(71, 70, "Start Menu");
    index.insert(72, 71, "Programs");
    index.insert(73, 72, "Notepad.lnk");
    index.insert(74, 31, "notepad settings.lnk");
    index.insert(75, 40, "WinSxS");
    index.insert(76, 75, "notepad.exe");
    index.insert(77, 31, "my notepad notes.txt");

    const auto hits = index.query(words("NOTEPAD"), 'C');
    REQUIRE(hits.total == 5);
    REQUIRE(hits.paths.size() == 5);
    CHECK(hits.paths[0] == "C:\\ProgramData\\Start Menu\\Programs\\Notepad.lnk");
    CHECK(hits.paths[1] == "C:\\Users\\me\\notepad settings.lnk");
    CHECK(hits.paths[2] == "C:\\Windows\\notepad.exe");
    CHECK(hits.paths[3] == "C:\\Windows\\WinSxS\\notepad.exe"); // the component store after the real one
    CHECK(hits.paths[4] == "C:\\Users\\me\\my notepad notes.txt");

    CHECK(index.query(words("notes my"), 'C').paths == std::vector<std::string>{"C:\\Users\\me\\my notepad notes.txt"});
    CHECK(index.query(words("nothing-like-this"), 'C').total == 0);
    CHECK(index.query({}, 'C').total == 0);
    CHECK(index::Index().query(words("a"), 'C').total == 0);

    SECTION("an answer holds at most a hundred paths and still counts all") {
        for (std::uint64_t i = 0; i < 2500; ++i) {
            index.insert(1000 + i, 31, "bulk-" + std::to_string(i) + ".dat");
        }
        const auto many = index.query(words("bulk"), 'C');
        CHECK(many.total == 2500);
        CHECK(many.paths.size() == index::kShown);
        CHECK(many.paths[0] == "C:\\Users\\me\\bulk-0.dat"); // the shortest names first
    }
    SECTION("answers of several drives merge into one ranking") {
        std::vector<std::string> merged = {"D:\\tools\\notepad.exe", "C:\\notes\\notepad.txt", "C:\\Users\\me\\Desktop\\Notepad.lnk"};
        const auto typed = words("notepad");
        index::sort_ranked(merged, typed);
        CHECK(merged == std::vector<std::string>{"C:\\Users\\me\\Desktop\\Notepad.lnk", "D:\\tools\\notepad.exe", "C:\\notes\\notepad.txt"});
    }
}

TEST_CASE("an index survives being saved and loaded, and damage is refused", "[search]") {
    index::Index index = small_drive();
    index.apply({33, 31, index::kReasonRenameNew, "renamed notes.txt"}); // leaves a dead name behind
    index.remove(41);
    const auto bytes = index.snapshot(0x1122334455667788ULL, 4242);

    auto loaded = index::Index::load(bytes);
    REQUIRE(loaded);
    CHECK(loaded.value().journal_id == 0x1122334455667788ULL);
    CHECK(loaded.value().usn == 4242);
    CHECK(loaded.value().index.live() == index.live());
    CHECK(loaded.value().index.path(33, 'C') == "C:\\Users\\me\\renamed notes.txt");
    CHECK(!loaded.value().index.get(41));
    loaded.value().index.insert(90, 31, "after.txt"); // a loaded index goes on working
    CHECK(loaded.value().index.query(words("after"), 'C').total == 1);

    SECTION("every cut is refused") {
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            CHECK(!index::Index::load(std::span(bytes).first(cut)));
        }
        auto longer = bytes;
        longer.push_back(0);
        CHECK(!index::Index::load(longer));
    }
    SECTION("a snapshot of another version says so") {
        auto other = bytes;
        other[4] = 2;
        const auto result = index::Index::load(other);
        REQUIRE(!result);
        CHECK(result.error().message.find(L'2') != std::wstring::npos);
    }
    SECTION("a name that points outside, a wrong count and broken UTF-8 are refused") {
        const std::size_t header = 48, slot = 12;
        auto bad = bytes;
        bad[header + 30 * slot + 4] = 0xFF; // record 30's name offset
        bad[header + 30 * slot + 5] = 0xFF;
        CHECK(!index::Index::load(bad));
        bad = bytes;
        bad[40] ^= 1; // the number of live entries
        CHECK(!index::Index::load(bad));
        bad = bytes;
        bad.back() = 0xC3; // a lead byte with nothing after it
        CHECK(!index::Index::load(bad));
    }
    SECTION("flipping any single byte never crashes") {
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            auto flipped = bytes;
            flipped[i] ^= 0x80;
            if (auto result = index::Index::load(flipped)) {
                (void)result.value().index.query(words("e"), 'C');
            }
        }
    }
}

TEST_CASE("a search answer travels as text", "[search]") {
    index::Hits hits;
    hits.total = 1234;
    hits.paths = {"C:\\a b.txt", "C:\\bad\nname.txt", to_utf8(L"D:\\\x0444\x0430\x0439\x043B")};
    const std::string text = index::to_reply(hits);
    const auto back = index::from_reply(text);
    REQUIRE(back);
    CHECK(back.value().total == 1234);
    CHECK(back.value().paths == std::vector<std::string>{"C:\\a b.txt", to_utf8(L"D:\\\x0444\x0430\x0439\x043B")}); // the name with a line break is left out

    CHECK(index::from_reply("0\n").value().paths.empty());
    CHECK(!index::from_reply(""));
    CHECK(!index::from_reply("12"));
    CHECK(!index::from_reply("x\nC:\\a\n"));
    CHECK(!index::from_reply("99999999999999999999\n"));
}

TEST_CASE("pipe frames carry a version and refuse what they do not know", "[search][pipe]") {
    const pipe::Frame frame{pipe::Kind::search, "report 2026"};
    const auto bytes = pipe::encode(frame);
    REQUIRE(bytes.size() == pipe::kHeaderBytes + 11);
    CHECK(pipe::decode(bytes, pipe::kMaxRequest).value() == frame);
    CHECK(pipe::decode(pipe::encode({pipe::Kind::reply, ""}), 0).value() == pipe::Frame{pipe::Kind::reply, ""});

    SECTION("another protocol version is named, not guessed at") {
        auto newer = bytes;
        newer[4] = 2;
        const auto result = pipe::decode(newer, pipe::kMaxRequest);
        REQUIRE(!result);
        CHECK(result.error().message.find(L'2') != std::wstring::npos);
    }
    SECTION("a wrong start, a length over the limit and a cut are refused") {
        auto bad = bytes;
        bad[0] = 'X';
        CHECK(!pipe::decode(bad, pipe::kMaxRequest));
        CHECK(!pipe::decode(bytes, 10));
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            CHECK(!pipe::decode(std::span(bytes).first(cut), pipe::kMaxRequest));
        }
        bad = bytes;
        bad.push_back('!');
        CHECK(!pipe::decode(bad, pipe::kMaxRequest));
        bad = bytes;
        bad[11] = 0x7F; // announces two gigabytes
        CHECK(!pipe::payload_length(bad, pipe::kMaxReply));
    }
    CHECK(pipe::search_pipe(L'D') == L"\\\\.\\pipe\\wincpp-search-D");
}

TEST_CASE("a question goes over a pipe and its answer comes back", "[search][pipe][system]") {
    const std::wstring name = L"\\\\.\\pipe\\wincpp-test-" + test::unique_name();
    CHECK(!pipe::ask(name, {pipe::Kind::search, "x"}, false).value()); // no server: nothing, and no error

    auto server = pipe::Server::create(name, L"");
    REQUIRE(server);
    CHECK(!pipe::Server::create(name, L"")); // a second server of the same name is refused

    index::Index index = small_drive();
    std::jthread serving([&server, &index] {
        for (int i = 0; i < 3; ++i) {
            server.value().serve_one([&index](const pipe::Frame& request) {
                if (request.kind != pipe::Kind::search) {
                    return pipe::Frame{pipe::Kind::error, "only searches"};
                }
                return pipe::Frame{pipe::Kind::reply, index::to_reply(index.query(index::split_words(request.payload), 'C'))};
            });
        }
    });

    const auto first = pipe::ask(name, {pipe::Kind::search, "NOTE"}, false);
    REQUIRE(first);
    REQUIRE(first.value());
    REQUIRE(first.value()->kind == pipe::Kind::reply);
    const auto hits = index::from_reply(first.value()->payload);
    REQUIRE(hits);
    CHECK(hits.value().total == 2);
    CHECK(hits.value().paths == std::vector<std::string>{"C:\\Windows\\notepad.exe", "C:\\Users\\me\\notes.txt"});

    const auto second = pipe::ask(name, {pipe::Kind::reply, "?"}, false); // the same server answers the next client
    REQUIRE(second);
    REQUIRE(second.value());
    CHECK(second.value()->kind == pipe::Kind::error);

    // a pipe made by an ordinary user is not believed; an elevated test run owns its pipe as an administrator
    const auto trusted = pipe::ask(name, {pipe::Kind::search, "note"}, true);
    if (is_elevated()) {
        CHECK(trusted);
    } else {
        CHECK(!trusted); // the refused connection was the server's third client
    }
    CHECK(!pipe::ask(name, {pipe::Kind::search, std::string(pipe::kMaxRequest + 1, 'a')}, false));
}

TEST_CASE("only a real SID gets into a pipe's access list", "[search][pipe][system]") {
    const std::wstring name = L"\\\\.\\pipe\\wincpp-test-" + test::unique_name();
    CHECK(!pipe::Server::create(name, L"S-1-1-0)(A;;GA;;;WD")); // an attempt to add "everyone, everything"
    CHECK(!pipe::Server::create(name, L"everyone"));
    CHECK(pipe::Server::create(name, L"S-1-5-32-545"));
}

TEST_CASE("a search inside files is told from a search by name", "[search][content]") {
    using content::parse, content::Query;
    CHECK(!parse("report"));
    CHECK(!parse("text:"));
    CHECK(!parse("text:   *.md"));
    CHECK(!parse("context: x"));
    const auto plain = parse("  TEXT: Hello World ");
    REQUIRE(plain);
    CHECK(plain->phrase == "hello world");
    CHECK(plain->extensions == content::default_extensions());
    CHECK(!plain->folder);

    CHECK(parse("text:todo *.CPP *.h") == Query{"todo", {"cpp", "h"}, std::nullopt});
    CHECK(parse(R"(text:fix me *.rs D:\My Code\proj\)") == Query{"fix me", {"rs"}, std::string(R"(D:\My Code\proj)")});
    CHECK(parse(R"(text:x C:\)")->folder == std::string(R"(C:\)"));
    // "c:\" inside a word is part of the phrase, and a bad extension is too
    CHECK(parse(R"(text:abc:\x)")->phrase == R"(abc:\x)");
    CHECK(parse("text:find *.a/b")->phrase == "find *.a/b");
    CHECK(!parse("text:*.md")); // extensions alone are no phrase
}

TEST_CASE("a request for a list of files is checked before the server uses it", "[search][content]") {
    using content::parse_list_request, content::ListRequest;
    const std::vector<std::string> extensions = {"md", "txt"};
    CHECK(content::list_request(R"(C:\Users\Me)", extensions) == "C:\\Users\\Me\nmd,txt");
    CHECK(parse_list_request("C:\\Users\\Me\\\nMD, txt,,") == ListRequest{"c:\\users\\me\\", {"md", "txt"}});
    CHECK(parse_list_request("d:\ncpp") == ListRequest{"d:\\", {"cpp"}});
    CHECK(!parse_list_request("C:\\Users"));                   // no extensions line
    CHECK(!parse_list_request("C:\\Users\n"));
    CHECK(!parse_list_request("C:\\Users\n*,a b,../x"));
    CHECK(!parse_list_request("Users\\Me\ntxt"));              // not on a drive
    CHECK(!parse_list_request("C:Users\ntxt"));
    CHECK(!parse_list_request("C:\\Users\\..\\Windows\ntxt")); // steps out again
    CHECK(!parse_list_request("\ntxt"));
    CHECK(!parse_list_request(""));
}

TEST_CASE("the index lists the files of a folder by extension", "[search][content]") {
    index::Index index = small_drive();
    index.insert(50, 31, "todo.MD");
    index.insert(51, 31, "sub");
    index.insert(52, 51, "deep.txt");
    index.insert(53, 40, "win.txt");
    index.insert(54, 31, "no-extension");
    const std::vector<std::string> extensions = {"txt", "md"};
    auto listed = index.files_under("c:\\users\\me\\", extensions, 'C', 1 << 20);
    std::sort(listed.paths.begin(), listed.paths.end());
    CHECK(listed.total == 4);
    CHECK(listed.paths == std::vector<std::string>{"C:\\Users\\me\\Report.TXT", "C:\\Users\\me\\notes.txt", "C:\\Users\\me\\sub\\deep.txt", "C:\\Users\\me\\todo.MD"});
    CHECK(index.files_under("c:\\users\\m\\", extensions, 'C', 1 << 20).total == 0); // "m" is not "me"
    CHECK(index.files_under("c:\\", extensions, 'C', 1 << 20).total == 5);
    const auto cut = index.files_under("c:\\", extensions, 'C', 30);
    CHECK(cut.total == 5);
    CHECK(cut.paths.size() == 1); // only what fits is sent, and the total says there is more
}

TEST_CASE("a phrase is found in texts of several encodings and never in binaries", "[search][content]") {
    using content::holds;
    CHECK(holds("First line\r\nTODO: Fix this\r\n", "todo: fix"));
    CHECK(!holds("First line", "second"));
    CHECK(holds("\xEF\xBB\xBFHello", "hello"));
    const std::string russian = to_utf8(L"\x041F\x0440\x0438\x0432\x0435\x0442, \x041C\x0438\x0440"); // "Привет, Мир"
    CHECK(holds(russian, index::lower(to_utf8(L"\x043C\x0438\x0440"))));
    const std::wstring wide = L"UTF-16 Text \x041C\x0438\x0440";
    std::string utf16 = "\xFF\xFE";
    utf16.append(reinterpret_cast<const char*>(wide.data()), wide.size() * 2);
    CHECK(holds(utf16, "utf-16 text"));
    CHECK(holds(utf16, index::lower(to_utf8(L"\x043C\x0438\x0440"))));
    CHECK(holds(utf16 + "x", "text")); // an odd byte at the end is ignored
    CHECK(!holds(std::string("MZ\0\0binary with hello inside", 28), "hello"));
    CHECK(holds("caf\xE9 menu", "menu")); // a single-byte text: its plain letters still match
    CHECK(!holds("", "x"));
    CHECK(!holds("text", ""));
}

TEST_CASE("folders nobody means are left out of a search inside files", "[search][content]") {
    using content::skipped;
    CHECK(skipped("C:\\src\\proj\\.git\\config", false));
    CHECK(skipped("C:\\src\\proj\\Node_Modules\\x\\readme.md", false));
    CHECK(!skipped("C:\\Users\\me\\AppData\\Roaming\\notes.txt", false)); // named on purpose: searched as asked
    CHECK(skipped("C:\\Users\\me\\AppData\\Roaming\\notes.txt", true));
    CHECK(!skipped("C:\\Users\\me\\gitignore.txt", true));
}

TEST_CASE("a phrase is found in a text of another single-byte code page", "[search][content]") {
    // Windows-1251 "Привет, мир"
    CHECK(content::holds("\xCF\xF0\xE8\xE2\xE5\xF2, \xEC\xE8\xF0", index::lower(to_utf8(L"\x043F\x0440\x0438\x0432\x0435\x0442"))));
    CHECK(!content::holds("\xCF\xF0\xE8\xE2\xE5\xF2", "privet"));
}

TEST_CASE("a word is found at every place of a name of every length", "[search]") {
    // the fast comparison looks at sixteen places at once and at the rest one by one: both, and the seam between
    for (std::size_t length = 1; length <= 70; ++length) {
        for (const std::string_view word : {"q", "qz", "needle", "a-long-word-of-24-bytes!"}) {
            for (std::size_t at = 0; at + word.size() <= length; ++at) {
                std::string name(length, 'x');
                std::string upper(word);
                std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
                name.replace(at, word.size(), at % 2 == 0 ? upper : std::string(word));
                INFO(name << " / " << word);
                REQUIRE(index::contains_word(name, word));
                name[at + word.size() - 1] = '_'; // all but the last byte
                REQUIRE(!index::contains_word(name, word));
            }
        }
    }
    CHECK(!index::contains_word("[", "{")); // bytes that differ only in the bit that tells A from a
    CHECK(!index::contains_word("report@", "report`"));
}

TEST_CASE("names outside ASCII are searched as before", "[search]") {
    CHECK(index::contains_word("\xE6\x97\xA5\xE6\x9C\xAC Report.TXT", "report"));
    CHECK(index::contains_word("\xC3\x84rger.txt", "\xC3\xA4rger")); // a capital A with dots, asked for in small letters
    CHECK(!index::contains_word("Report.txt", "\xC3\xA4"));
    CHECK(!index::contains_word("\xE6\x97\xA5\xE6\x9C\xAC.txt", "report"));
    // the two letters outside ASCII whose small form Windows may put inside it: whatever it does, the answer is its own
    for (const std::string name : {"\xE2\x84\xAA" "elvin.txt", "\xC4\xB0stanbul.txt"}) {
        for (const std::string word : {"kelvin", "istanbul", "elvin", "stanbul"}) {
            CHECK(index::contains_word(name, word) == (index::lower(name).find(word) != std::string::npos));
        }
    }
    index::Index made;
    made.insert(5, 5, "root");
    made.insert(6, 5, "\xE6\x97\xA5\xE6\x9C\xAC Notes.TXT");
    made.insert(7, 5, "\xC3\x84rger.lnk");
    made.insert(8, 5, "notes.exe");
    const std::vector<std::string> notes = {"notes"}, anger = {"\xC3\xA4rger"};
    CHECK(made.query(notes, 'C').total == 2);
    CHECK(made.query(notes, 'C').paths.front().ends_with("notes.exe")); // a program before a text file
    CHECK(made.query(anger, 'C').total == 1);
}

TEST_CASE("a word is found at every place of names of every length", "[search][index]") {
    // the index compares 16 or 32 places at once and reads past a short name into the next one: every length around
    // those widths, the word at the start, in the middle and at the very end, and names that only nearly hold it
    wincpp::index::Index index;
    std::vector<std::string> names;
    std::uint64_t record = 100;
    const std::string word = "needle", near_miss = "needlf";
    for (std::size_t length = 1; length <= 80; ++length) {
        for (std::size_t at = 0; at + word.size() <= length; ++at) {
            std::string name(length, 'x');
            name.replace(at, word.size(), (at % 2 == 0) ? "NeEdLe" : word); // capitals count as small letters
            names.push_back(name);
            name.replace(at, word.size(), near_miss);
            names.push_back(name);
        }
        names.push_back(std::string(length, 'n')); // the first letter everywhere, the word nowhere
        names.push_back(std::string(length, 'e')); // the last letter everywhere
    }
    names.push_back("needl");  // the word cut off where the next name begins with its last letter
    names.push_back("e tail");
    for (const std::string& name : names) {
        index.insert(record++, 5, name);
    }
    for (const std::string& typed : {std::string("needle"), std::string("n"), std::string("xn"), std::string("ex"), std::string("needlex"), std::string("e t"),
             std::string(40, 'x'), std::string("needle x")}) {
        const std::vector<std::string> words = wincpp::index::split_words(typed);
        std::size_t expected = 0;
        for (const std::string& name : names) {
            bool all = true;
            for (const std::string& one : words) {
                all = all && wincpp::index::contains_word(name, one);
            }
            expected += all ? 1 : 0;
        }
        INFO(typed);
        CHECK(index.query(words, 'C').total == expected);
    }
    // asked from several threads at once, as the servers of several drives do: the workers are shared
    std::vector<std::size_t> totals(6, 0);
    {
        std::vector<std::jthread> asking;
        for (std::size_t i = 0; i < totals.size(); ++i) {
            asking.emplace_back([&index, &totals, i] {
                const std::vector<std::string> words = {"needle"};
                for (int run = 0; run < 50; ++run) {
                    totals[i] = index.query(words, 'C').total;
                }
            });
        }
    }
    const std::vector<std::string> words = {"needle"};
    const std::size_t alone = index.query(words, 'C').total;
    CHECK(alone > 1000);
    for (const std::size_t total : totals) {
        CHECK(total == alone);
    }
}

// Not part of a normal run: wincpp-tests "[.bench]" with WINCPP_BENCH_NAMES naming a file of "record<TAB>parent<TAB>name"
// lines (the names of a real drive) prints how long a question takes.
TEST_CASE("how long a question to a drive's index takes", "[.bench]") {
    char* file = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&file, &length, "WINCPP_BENCH_NAMES") != 0 || file == nullptr) {
        SKIP("WINCPP_BENCH_NAMES is not set");
    }
    std::ifstream in(file, std::ios::binary);
    free(file);
    wincpp::index::Index index;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t one = line.find('\t'), two = line.find('\t', one + 1);
        if (two != std::string::npos) {
            index.insert(std::stoull(line.substr(0, one)), std::stoull(line.substr(one + 1, two - one - 1)), std::string_view(line).substr(two + 1));
        }
    }
    index.shrink();
    for (const char* typed : {"notepad", "report 2024", "zzqqxxnotthere", "a"}) {
        const std::vector<std::string> words = wincpp::index::split_words(typed);
        std::vector<double> ms;
        std::size_t total = 0;
        for (int run = 0; run < 15; ++run) {
            const auto start = std::chrono::steady_clock::now();
            const wincpp::index::Hits hits = index.query(words, 'C');
            const std::string reply = wincpp::index::to_reply(hits);
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            total = hits.total + reply.size() * 0;
        }
        std::sort(ms.begin(), ms.end());
        std::printf("%-16s %8zu names  %7zu hits  middle %6.2f ms  best %6.2f ms\n", typed, index.live(), total, ms[ms.size() / 2], ms.front());
    }
}
