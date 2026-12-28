#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/utf16.h>

#include "helpers.h"
#include "update.h"

using namespace wincpp;
namespace fs = std::filesystem;

namespace {

const std::string kEmptySha = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
const std::string kGood = "wincpp-manifest 1\nversion v0.5.4\n" + kEmptySha + " wincpp-files.exe\n" + kEmptySha + " Task manager.exe\n";

std::string bytes_of(const fs::path& path) {
    const auto bytes = read_file(path);
    return bytes && bytes.value() ? *bytes.value() : std::string("<missing>");
}

fs::path fresh_dir(const wchar_t* name) {
    const fs::path dir = fs::temp_directory_path() / (std::wstring(L"wincpp-update-test-") + name + L"-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("hex and SHA-256 are what the manifest needs", "[update]") {
    const std::uint8_t bytes[] = {0x00, 0x0f, 0xa5, 0xff};
    CHECK(update::hex(bytes) == "000fa5ff");
    CHECK(update::unhex("000FA5ff") == std::vector<std::uint8_t>{0x00, 0x0f, 0xa5, 0xff});
    CHECK(!update::unhex("abc"));
    CHECK(!update::unhex("zz"));
    CHECK(update::sha256_hex("") == kEmptySha);
    CHECK(update::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST_CASE("versions compare as numbers, and an older release is a rollback", "[update]") {
    using update::Action, update::parse_version, update::version_action;
    CHECK(parse_version("v0.5.4") == std::vector<std::uint64_t>{0, 5, 4});
    CHECK(parse_version(" v1.10.0\n") == std::vector<std::uint64_t>{1, 10, 0});
    CHECK(*parse_version("v0.10.0") > *parse_version("v0.9.9"));
    for (const char* bad : {"", "0.5.4", "v", "v1.", "v1..2", "v1.x", "v-1", "v1.2.3.4.5.6.7.8.9", "v99999999999999999999999"}) {
        INFO(bad);
        CHECK(!parse_version(bad));
    }
    const std::vector<std::uint64_t> v1 = {0, 5, 3}, v2 = {0, 5, 4}, v3 = {0, 6, 0};
    CHECK(version_action(v2, std::nullopt, std::nullopt) == Action::proceed);
    CHECK(version_action(v2, v1, v1) == Action::proceed);
    CHECK(version_action(v2, v2, v2) == Action::up_to_date);
    CHECK(version_action(v2, v3, v1) == Action::rollback);
    CHECK(version_action(v2, v1, v3) == Action::rollback);       // a newer installer is not taken down either
    CHECK(version_action(v2, std::nullopt, v2) == Action::up_to_date);
    CHECK(version_action(v2, v1, v2) == Action::proceed);        // the installer was replaced, another file was not: taken up again
}

TEST_CASE("only plain exe names may stand in a manifest", "[update]") {
    CHECK(update::safe_name("wincpp-files.exe"));
    CHECK(update::safe_name("Task manager.EXE"));
    for (const char* bad : {"", ".exe", "a.dll", "..\\evil.exe", "a/b.exe", "a\\b.exe", "a..exe", " lead.exe", "C:evil.exe", "a%20b.exe", "a.exe ", "x.exe\n"}) {
        INFO(bad);
        CHECK(!update::safe_name(bad));
    }
}

TEST_CASE("a manifest counts only with the owner's signature", "[update]") {
    const update::KeyPair owner = update::make_key(), stranger = update::make_key();
    REQUIRE(owner.public_hex.size() == 64);
    REQUIRE(owner.public_hex != stranger.public_hex);
    const auto signature = update::sign(kGood, owner.secret_hex);
    REQUIRE(signature);

    const auto good = update::verify(kGood, signature.value() + "\n", owner.public_hex + "\r\n");
    REQUIRE(good);
    CHECK(good.value().version == "v0.5.4");
    CHECK(good.value().files == std::vector<std::pair<std::string, std::string>>{{kEmptySha, "wincpp-files.exe"}, {kEmptySha, "Task manager.exe"}});

    CHECK(!update::verify(kGood + " ", signature.value(), owner.public_hex)); // one byte more
    std::string other = kGood;
    other[other.size() - 6] = 'x';
    CHECK(!update::verify(other, signature.value(), owner.public_hex));
    CHECK(!update::verify(kGood, signature.value(), stranger.public_hex));
    CHECK(!update::verify(kGood, update::sign(kGood, stranger.secret_hex).value(), owner.public_hex));
    CHECK(!update::verify(kGood, "", owner.public_hex));
    CHECK(!update::verify(kGood, "zz", owner.public_hex));
    CHECK(!update::verify(kGood, signature.value(), ""));
    CHECK(!update::verify(kGood, signature.value(), "00"));
    CHECK(!update::sign(kGood, "not a key"));
    CHECK(update::signed_by("any list", update::sign("any list", owner.secret_hex).value(), owner.public_hex));
    CHECK(!update::signed_by("any list.", update::sign("any list", owner.secret_hex).value(), owner.public_hex));
    CHECK(!update::signed_by("any list", "", owner.public_hex));

    // signed by the owner but malformed: refused whole
    for (const std::string& bad : {std::string("winrust-manifest 1\nversion v1.0.0\n"), std::string("wincpp-manifest 2\nversion v1.0.0\n"), std::string("wincpp-manifest 1\n"),
             std::string("wincpp-manifest 1\nversion 1.0\n"), std::string("wincpp-manifest 1\nversion v1.0.0\nabc wincpp-files.exe\n"),
             "wincpp-manifest 1\nversion v1.0.0\n" + kEmptySha + " ..\\evil.exe\n", "wincpp-manifest 1\nversion v1.0.0\n" + kEmptySha + "  two-spaces.exe\n", std::string()}) {
        INFO(bad);
        CHECK(!update::verify(bad, update::sign(bad, owner.secret_hex).value(), owner.public_hex));
    }
}

TEST_CASE("exes are swapped all or none", "[update]") {
    const fs::path dir = fresh_dir(L"swap");
    const auto put = [&dir](const wchar_t* name, const char* text) {
        std::ofstream(dir / name, std::ios::binary) << text;
        return dir / name;
    };
    const fs::path fresh = put(L"fresh.bin", "new");
    const fs::path a = put(L"a.exe", "old a"), b = put(L"b.exe", "old b");

    const fs::path both[] = {a, b};
    REQUIRE(update::swap_all(fresh, both));
    CHECK(bytes_of(a) == "new");
    CHECK(bytes_of(b) == "new");
    CHECK(bytes_of(dir / L"a.exe.old") == "old a"); // what a running program would still hold open
    CHECK(!fs::exists(dir / L"a.exe.new"));

    // a second update while the first ".old" cannot be deleted (it is open, like a running exe)
    {
        const wil::unique_hfile held(CreateFileW((dir / L"a.exe.old").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        REQUIRE(held);
        const fs::path newer = put(L"newer.bin", "newer");
        REQUIRE(update::swap_all(newer, std::span<const fs::path>(&a, 1)));
        CHECK(bytes_of(a) == "newer");
        CHECK(bytes_of(dir / L"a.exe.old") == "old a");
    }

    // one target is missing: nothing changes, and nothing is left staged
    const fs::path c = put(L"c.exe", "old c"), missing = dir / L"missing.exe";
    const fs::path mixed[] = {c, missing};
    CHECK(!update::swap_all(fresh, mixed));
    CHECK(bytes_of(c) == "old c");
    CHECK(!fs::exists(dir / L"c.exe.new"));
    CHECK(!fs::exists(dir / L"missing.exe.new"));
    CHECK(!fs::exists(missing));
    CHECK(!update::swap_all(dir / L"no-such-file", std::span<const fs::path>(&c, 1)));
    CHECK(bytes_of(c) == "old c");

    update::sweep(dir);
    std::size_t leftovers = 0;
    for (const auto& entry : fs::directory_iterator(dir)) {
        leftovers += entry.path().native().find(L".old") != std::wstring::npos ? 1U : 0U;
    }
    CHECK(leftovers == 0);
    CHECK(bytes_of(a) == "newer"); // the sweep takes only leftovers
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("a release folder becomes a manifest that verifies", "[update]") {
    const fs::path dir = fresh_dir(L"manifest");
    std::ofstream(dir / L"wincpp-b.exe", std::ios::binary) << "abc";
    std::ofstream(dir / L"wincpp-a.exe", std::ios::binary);
    std::ofstream(dir / L"notes.txt", std::ios::binary) << "not released";
    const auto text = update::make_manifest(dir, "v1.2.3");
    REQUIRE(text);
    CHECK(text.value() == "wincpp-manifest 1\nversion v1.2.3\n" + kEmptySha + " wincpp-a.exe\nba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad wincpp-b.exe\n");
    const update::KeyPair owner = update::make_key();
    CHECK(update::verify(text.value(), update::sign(text.value(), owner.secret_hex).value(), owner.public_hex));
    CHECK(!update::make_manifest(dir, "1.2.3"));
    CHECK(!update::make_manifest(dir / L"empty-or-missing", "v1.2.3"));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("a kept download counts only with its hash, and other versions are dropped", "[update]") {
    const fs::path dir = fresh_dir(L"kept");
    for (const wchar_t* name : {L"v1.2.3", L"v1.2.4", L"other"}) {
        fs::create_directories(dir / name);
        std::ofstream(dir / name / L"wincpp-a.exe", std::ios::binary) << "abc";
    }
    const fs::path file = dir / L"v1.2.4" / L"wincpp-a.exe";
    CHECK(update::kept_file(file, update::sha256_hex("abc")) == "abc");
    CHECK(!update::kept_file(file, kEmptySha));
    CHECK(!update::kept_file(dir / L"missing.exe", kEmptySha));
    update::drop_other_versions(dir, "v1.2.4");
    CHECK(!fs::exists(dir / L"v1.2.3"));
    CHECK(fs::exists(file));
    CHECK(fs::exists(dir / L"other")); // not named after a version: not ours
    update::drop_other_versions(dir, "");
    CHECK(!fs::exists(dir / L"v1.2.4"));
    update::drop_other_versions(dir / L"missing", "");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("a build knows the address and key it was given, does not update without them, and never fetches plain http", "[update]") {
    CHECK(update::built_in().base_url == to_wide(WINCPP_TEST_UPDATE_URL)); // update-source.cmake or -D; both may be empty
    CHECK(update::built_in().key_hex == WINCPP_TEST_UPDATE_KEY);
    const fs::path dir = fresh_dir(L"run");
    CHECK(!update::run({}, dir, true));
    CHECK(!update::run({L"https://example.invalid/x", ""}, dir, true));
    CHECK(!update::download({}, dir, dir / L"cache", [](const update::Outcome&) {}));
    CHECK(!update::fetch(L"http://example.com/manifest.txt", 1024));
    CHECK(!update::fetch(L"file:///C:/Windows/win.ini", 1024));
    CHECK(!update::fetch(L"not an address", 1024));
    CHECK(update::parse_version(update::own_version()));
    std::error_code ec;
    fs::remove_all(dir, ec);
}
