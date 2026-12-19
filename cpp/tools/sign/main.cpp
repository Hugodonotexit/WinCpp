// wincpp-sign: the owner's tool for releases. It never ships with an install.
//   wincpp-sign keygen <secret-key-file> <public-key-file>   makes a key pair; existing files are not written over
//   wincpp-sign manifest <release-folder> <version>          writes manifest.txt for the folder's exes ("v0.5.4")
//   wincpp-sign sign <secret-key-file> <manifest.txt>        writes manifest.sig next to the manifest
//   wincpp-sign verify <public-key-file> <manifest.txt>      checks manifest.sig the way an install will
// The public key goes into the build as WINCPP_UPDATE_KEY. The secret key stays with the owner, off this machine's
// build folders: whoever has it can sign an update for every install.
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "update.h"

using namespace wincpp;

namespace {

int fail(std::wstring_view message) {
    write_err(std::wstring(message) + L"\n");
    return 1;
}

std::filesystem::path signature_of(const std::filesystem::path& manifest) {
    std::filesystem::path out = manifest;
    out.replace_extension(L".sig");
    return out;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    const std::vector<std::wstring_view> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    if (args.size() != 3) {
        write_err(std::wstring(t(Text::sign_usage)) + L"\n");
        return 2;
    }
    const std::filesystem::path first(args[1]), second(args[2]);
    if (args[0] == L"keygen") {
        std::error_code ec;
        if (std::filesystem::exists(first, ec) || std::filesystem::exists(second, ec)) {
            return fail(t(Text::sign_key_exists)); // a key that signed releases must never be lost to a slip
        }
        const update::KeyPair pair = update::make_key();
        if (!write_file_atomic(first, pair.secret_hex + "\n") || !write_file_atomic(second, pair.public_hex + "\n")) {
            return fail(t(Text::sign_cannot_write));
        }
        write_out(tf<Text::sign_key_made>(second.native(), to_wide(pair.public_hex)) + L"\n");
        return 0;
    }
    if (args[0] == L"manifest") {
        const auto text = update::make_manifest(first, to_utf8(args[2]));
        if (!text) {
            return fail(tf<Text::sign_no_manifest>(text.error().message));
        }
        if (!write_file_atomic(first / L"manifest.txt", text.value())) {
            return fail(t(Text::sign_cannot_write));
        }
        write_out(to_wide(text.value()));
        return 0;
    }
    const auto key = read_file(first), manifest = read_file(second);
    if (!key || !key.value() || !manifest || !manifest.value()) {
        return fail(t(Text::sign_cannot_read));
    }
    if (args[0] == L"sign") {
        const auto signature = update::sign(*manifest.value(), *key.value());
        if (!signature) {
            return fail(signature.error().message);
        }
        if (!write_file_atomic(signature_of(second), signature.value() + "\n")) {
            return fail(t(Text::sign_cannot_write));
        }
        write_out(signature_of(second).native() + L"\n");
        return 0;
    }
    if (args[0] == L"verify") {
        const auto signature = read_file(signature_of(second));
        if (!signature || !signature.value()) {
            return fail(t(Text::sign_cannot_read));
        }
        const auto checked = update::verify(*manifest.value(), *signature.value(), *key.value());
        if (!checked) {
            return fail(checked.error().message);
        }
        write_out(tf<Text::sign_verified>(to_wide(checked.value().version), checked.value().files.size()) + L"\n");
        return 0;
    }
    write_err(std::wstring(t(Text::sign_usage)) + L"\n");
    return 2;
}
