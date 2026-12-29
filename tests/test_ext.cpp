#include <catch2/catch_test_macros.hpp>

#include <fstream>

#include <windows.h>

#include <shellapi.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/ui/style.h>

#include "extcore.h"
#include "extstore.h"
#include "helpers.h"

using namespace wincpp;
using namespace wincpp::ext;
namespace fs = std::filesystem;

namespace {

const std::string kHead = "version=1\n[extension]\nid=image-tools\nname=Image tools\nrelease=1.2.0\n";
const std::string kMenu = "[menu.half]\nname=Make half as big\nrun=tools/half.exe --by 2\nfiles=.png .JPG folder\n";

void put(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::wstring trouble(const std::string& text) {
    const auto read = parse(text, L"m");
    return read ? L"" : read.error().message;
}

} // namespace

TEST_CASE("an extension's manifest", "[ext]") {
    const auto read = parse(kHead + "about=Works on pictures\nauthor=A. Person\nneeds=0.3\ncolour=new key\n" + kMenu +
                                "[look.night]\nname=Night\nbase=win11-dark\nbackground=#101010\nline=#202020\nhover=#303030\nactive=#404040\naccent=#00AAFF\ntext=#ffffff\ndim=#a0a0a0\n"
                                "[widget.load]\nname=Load\nrun=load.ps1\nevery=30\nclick=tools\\half.exe\n[sound.later]\nname=unknown here\n",
        L"m");
    REQUIRE(read);
    const Extension& one = read.value();
    CHECK(one.id == "image-tools");
    CHECK(one.name == L"Image tools");
    CHECK(one.release == L"1.2.0");
    CHECK(one.needs == "0.3");
    CHECK(one.runs_programs());
    REQUIRE(one.menu.size() == 1);
    CHECK(one.menu[0].run == Command{L"tools\\half.exe", L"--by 2"});
    CHECK(one.menu[0].kinds == std::vector<std::wstring>{L".png", L".jpg", L"folder"});
    REQUIRE(one.looks.size() == 1);
    CHECK(one.looks[0].palette == "#101010 #202020 #303030 #404040 #00aaff #ffffff #a0a0a0");
    CHECK(ui::parse_palette(one.looks[0].palette));
    REQUIRE(one.widgets.size() == 1);
    CHECK(one.widgets[0].every == 30);
    CHECK(one.widgets[0].click == Command{L"tools\\half.exe", L""});
}

TEST_CASE("a manifest with a mistake names the place", "[ext]") {
    CHECK(trouble(kHead + kMenu).empty());
    CHECK(trouble(kHead + "[menu.half]\nname=a\nrun=half.exe\nfiles=* folder\n").empty());
    CHECK_FALSE(trouble(kHead).empty()); // adds nothing
    CHECK(trouble("version=1\n[extension]\nid=../up\nname=a\nrelease=1\n" + kMenu).find(L"[extension] id") != std::wstring::npos);
    CHECK(trouble("version=1\n[extension]\nid=ab\nrelease=1\n" + kMenu).find(L"[extension] name") != std::wstring::npos);
    CHECK_FALSE(trouble("version=2\n[extension]\nid=ab\nname=a\nrelease=1\n" + kMenu).empty());
    CHECK(trouble(kHead + "[menu.half]\nname=a\nrun=..\\half.exe\nfiles=*\n").find(L"[menu.half] run") != std::wstring::npos);
    CHECK(trouble(kHead + "[menu.half]\nname=a\nrun=half.exe\nfiles=png\n").find(L"[menu.half] files") != std::wstring::npos);
    CHECK(trouble(kHead + "[widget.up]\nname=a\nrun=up.exe\nevery=1\n").find(L"[widget.up] every") != std::wstring::npos);
    CHECK(trouble(kHead + "[look.night]\nname=a\nbase=win11-dark\nbackground=red\n").find(L"[look.night] background") != std::wstring::npos);
    CHECK(trouble(kHead + "[package]\nzip=https://github.com/a/b/releases/download/1/x.zip\nsha256=12\n").find(L"sha256") != std::wstring::npos);
    CHECK_FALSE(trouble(std::string(kMaxManifest + 1, '#')).empty());
    std::string many = kHead;
    for (std::size_t i = 0; i <= kMaxParts; ++i) {
        many += "[widget.w" + std::to_string(i) + "]\nname=a\nrun=a.exe\n";
    }
    CHECK_FALSE(trouble(many).empty());
}

TEST_CASE("an extension's id is a safe folder name", "[ext]") {
    CHECK(good_id("image-tools"));
    CHECK(good_id("a1"));
    for (const char* const bad : {"", "a", "Image", "1a", "a-", "a.b", "a/b", "a b", "con", "nul", "com1"}) {
        CHECK_FALSE(good_id(bad));
    }
    CHECK_FALSE(good_id(std::string(41, 'a')));
}

TEST_CASE("a program of an extension stays in its folder", "[ext]") {
    CHECK(parse_command("a.exe") == Command{L"a.exe", L""});
    CHECK(parse_command("bin/a.PS1  -x \"y z\"") == Command{L"bin\\a.PS1", L"-x \"y z\""});
    for (const char* const bad : {"", "a", "a.bat", "a.dll", "C:\\a.exe", "\\a.exe", "\\\\server\\a.exe", "..\\a.exe", "b\\..\\..\\a.exe", "b\\\\a.exe", "%TEMP%\\a.exe", "a.exe:b.exe", "nul\\a.exe", "\"a.exe\"", ".exe"}) {
        INFO(bad);
        CHECK_FALSE(parse_command(bad));
    }
}

TEST_CASE("which files a menu command is for", "[ext]") {
    const MenuCommand pictures{"a", L"a", {}, {L".png", L"folder"}}, all{"b", L"b", {}, {L"*"}};
    CHECK(is_for(pictures, L"Me.PNG", false));
    CHECK(is_for(pictures, L"any", true));
    CHECK_FALSE(is_for(pictures, L"png", false));
    CHECK_FALSE(is_for(pictures, L"a.png.txt", false));
    CHECK(is_for(all, L"no ending", false));
    CHECK_FALSE(is_for(all, L"a folder.png", true));
}

TEST_CASE("what a widget shows of its program's line", "[ext]") {
    CHECK(widget_line("  12\t%\r") == L"12 %");
    CHECK(widget_line(" \t ").empty());
    CHECK(widget_line(std::string(100, 'x')).size() == 32);
    CHECK(widget_line(std::string(31, 'x') + "\xF0\x9F\x98\x80").size() == 31); // not half of the last character
}

TEST_CASE("where an extension comes from", "[ext]") {
    CHECK(parse_origin("some-one/tools") == Origin{"some-one", "tools", ""});
    CHECK(parse_origin(" some-one/tools@v1.2 ") == Origin{"some-one", "tools", "v1.2"});
    CHECK(parse_origin("https://github.com/some-one/tools.git") == Origin{"some-one", "tools", ""});
    CHECK(parse_origin("github.com/some-one/tools/") == Origin{"some-one", "tools", ""});
    CHECK(parse_origin("https://github.com/some-one/tools/tree/feature/x?tab=readme#top") == Origin{"some-one", "tools", "feature/x"});
    CHECK(parse_origin("https://GitHub.com/some-one/tools/releases/tag/v2") == Origin{"some-one", "tools", "v2"});
    for (const char* const bad : {"", "tools", "a/b/c", "https://example.com/a/b", "http://github.com.example.com/a/b", "a/..", "../b", "a/b@../../c", "a/b@x y", "https://github.com/a/b/issues", "a b/c"}) {
        INFO(bad);
        CHECK_FALSE(parse_origin(bad));
    }
    CHECK(origin_text({"a", "b", "v1"}) == "a/b@v1");
    CHECK(is_commit("0123456789abcdef0123456789abcdef01234567"));
    CHECK_FALSE(is_commit("0123456789abcdef0123456789abcdef0123456"));
    const Origin mine{"Some-One", "tools", ""};
    CHECK(package_belongs("https://github.com/some-one/tools/releases/download/v1/a.zip", mine));
    CHECK_FALSE(package_belongs("https://github.com/other/tools/releases/download/v1/a.zip", mine));
    CHECK_FALSE(package_belongs("https://github.com/some-one/tools/releases/download/../../../../other/x.zip", mine));
    CHECK_FALSE(package_belongs("http://github.com/some-one/tools/releases/download/v1/a.zip", mine));
}

TEST_CASE("what the store says", "[ext]") {
    const std::string commit(40, 'a'), start = "version=1\n[extension]\nid=tools\n";
    const auto good = parse_listing(start + "repository=some-one/tools\ncommit=" + commit + "\n", "tools", L"store");
    REQUIRE(good);
    REQUIRE(good.value());
    CHECK(good.value()->origin == Origin{"some-one", "tools", ""});
    CHECK(good.value()->commit == commit);
    const auto unknown = parse_listing(start, "tools", L"store");
    REQUIRE(unknown);
    CHECK_FALSE(unknown.value());
    CHECK_FALSE(parse_listing(start, "other", L"store"));
    CHECK_FALSE(parse_listing("<html>", "tools", L"store"));
    CHECK_FALSE(parse_listing(start + "repository=some-one/tools\ncommit=main\n", "tools", L"store"));
    CHECK_FALSE(parse_listing(start + "repository=some-one/tools@v1\ncommit=" + commit, "tools", L"store"));
    CHECK_FALSE(parse_listing(start + "repository=https://example.com/a\ncommit=" + commit, "tools", L"store"));
}

TEST_CASE("a link says only which extension", "[ext]") {
    CHECK(parse_link(L"--link \"wincpp:extension/image-tools\"") == "image-tools");
    for (const wchar_t* const bad : {L"", L"--link", L"--link \"wincpp:extension/\"", L"--link \"wincpp:extension/", L"--link \"wincpp:extension/a/b\"", L"--link \"wincpp:extension/ab\" --yes \"\"",
             L"--link \"wincpp:extension/C:\\x\"", L"--link \"wincpp:extension/some-one/tools\"", L"--link \"wincpp:remove/ab\"", L"wincpp:extension/ab"}) {
        CHECK_FALSE(parse_link(bad));
    }
}

TEST_CASE("a program of an extension gets its arguments as they are", "[ext]") {
    const std::vector<std::wstring> paths{L"C:\\with space\\", L"C:\\a & b %TEMP%.png", L"say \"hi\\\""};
    const std::wstring line = command_line(L"C:\\ext dir", {L"a.exe", L"--by 2"}, paths);
    int count = 0;
    const wil::unique_hlocal_ptr<wchar_t*[]> args(CommandLineToArgvW(line.c_str(), &count));
    REQUIRE(count == 6);
    CHECK(std::wstring(args[0]) == L"C:\\ext dir\\a.exe");
    CHECK(std::wstring(args[2]) == L"2");
    for (std::size_t i = 0; i < paths.size(); ++i) {
        CHECK(args[i + 3] == paths[i]);
    }
    const std::wstring script = command_line(L"C:\\x", {L"a.ps1", L""});
    CHECK(script.find(L"\\WindowsPowerShell\\v1.0\\powershell.exe\" ") != std::wstring::npos);
    CHECK(script.ends_with(L"-File \"C:\\x\\a.ps1\""));
}

TEST_CASE("an extension from a folder is installed, switched, replaced and removed", "[ext][system]") {
    const test::TempDir temp;
    const fs::path source = temp.path / L"source", root = temp.path / L"extensions";
    CHECK_FALSE(prepare(root, source.native())); // no such folder, and no repository's name
    put(source / kManifestName, kHead + kMenu);
    {
        const auto missing = prepare(root, source.native());
        REQUIRE_FALSE(missing);
        CHECK(missing.error().message.find(L"tools\\half.exe") != std::wstring::npos);
    }
    put(source / L"tools" / L"half.exe", "one");
    put(source / L".git" / L"config", "not ours to copy");
    {
        auto ready = prepare(root, source.native());
        REQUIRE(ready);
        CHECK(installed(root).empty()); // nothing before the yes
        REQUIRE(install(root, ready.value()));
    }
    CHECK_FALSE(fs::exists(root / L".new"));
    CHECK_FALSE(fs::exists(root / L"image-tools" / L".git"));
    auto all = installed(root);
    REQUIRE(all.size() == 1);
    CHECK(all[0].trouble.empty());
    CHECK(all[0].on);
    CHECK(all[0].extension.name == L"Image tools");

    REQUIRE(switch_on(root, "image-tools", false));
    CHECK_FALSE(installed(root)[0].on);
    CHECK_FALSE(switch_on(root, "other", true));

    put(source / L"tools" / L"half.exe", "two");
    {
        auto again = newer(root, installed(root)[0]);
        REQUIRE(again);
        REQUIRE(again.value());
        REQUIRE(install(root, *again.value()));
    }
    CHECK(read_file(root / L"image-tools" / L"tools" / L"half.exe").value() == "two");
    CHECK_FALSE(installed(root)[0].on); // what the user switched off stays off

    const fs::path other = temp.path / L"other"; // the same id from somewhere else
    fs::copy(source, other, fs::copy_options::recursive);
    {
        auto taken = prepare(root, other.native());
        REQUIRE(taken);
        CHECK_FALSE(install(root, taken.value()));
    }
    CHECK(installed(root)[0].from.ends_with("source"));

    Installed listed = installed(root)[0]; // the note keeps that the store named it
    CHECK_FALSE(listed.store);
    listed.store = true;
    REQUIRE(write_note(root, listed));
    CHECK(installed(root)[0].store);
    REQUIRE(switch_on(root, "image-tools", true));
    CHECK(installed(root)[0].store);

    put(root / L"image-tools" / kManifestName, "version=1\n");
    CHECK_FALSE(installed(root)[0].trouble.empty());
    REQUIRE(ext::remove(root, "image-tools"));
    CHECK(installed(root).empty());
    CHECK(fs::is_empty(root));
}

TEST_CASE("the colours of a look as text", "[ext]") {
    const std::string text = "#101112 #202122 #303132 #404142 #0a0b0c #ffffff #a0a1a2";
    const auto palette = ui::parse_palette(text);
    REQUIRE(palette);
    CHECK(ui::palette_text(*palette) == text);
    CHECK_FALSE(ui::parse_palette(""));
    CHECK_FALSE(ui::parse_palette(text + " "));
    CHECK_FALSE(ui::parse_palette(text.substr(0, text.size() - 1)));
    CHECK_FALSE(ui::parse_palette("#10111g #202122 #303132 #404142 #0a0b0c #ffffff #a0a1a2"));
}
