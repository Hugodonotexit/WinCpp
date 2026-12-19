#include "modreview.h"

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "update.h"

#ifndef WINCPP_MODS_URL
#define WINCPP_MODS_URL ""
#endif

namespace wincpp::launcher::modreview {

namespace {

constexpr wchar_t kReviewed[] = L"reviewed.txt", kSignature[] = L"reviewed.sig", kAllowed[] = L"allowed.txt";

std::string bytes_of(const std::filesystem::path& path) {
    const auto bytes = read_file(path);
    return bytes && bytes.value() ? *bytes.value() : std::string();
}

Result<void> write_allowed(const std::filesystem::path& folder, const mods::Listed& allowed) {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    return write_file_atomic(folder / kAllowed, mods::format_listed(allowed, mods::kAllowedHead));
}

} // namespace

State load(const std::filesystem::path& folder) {
    State out;
    const std::string key = update::built_in().key_hex;
    out.has_key = !key.empty();
    const std::string reviewed = bytes_of(folder / kReviewed);
    if (out.has_key && !reviewed.empty() && update::signed_by(reviewed, bytes_of(folder / kSignature), key)) {
        if (auto list = mods::parse_listed(reviewed, mods::kReviewedHead)) {
            out.reviewed = std::move(*list);
        }
    }
    if (auto list = mods::parse_listed(bytes_of(folder / kAllowed), mods::kAllowedHead)) {
        out.allowed = std::move(*list);
    }
    out.stamp = mods::format_listed(out.reviewed, mods::kReviewedHead) + mods::format_listed(out.allowed, mods::kAllowedHead);
    return out;
}

bool is_allowed(const State& state, const std::string& file_name, const std::string& sha) {
    return mods::review_of(state.allowed, file_name, sha) == mods::Review::reviewed;
}

Result<void> allow(const std::filesystem::path& folder, const std::string& file_name, const std::string& sha) {
    State state = load(folder);
    state.allowed.insert_or_assign(file_name, sha);
    return write_allowed(folder, state.allowed);
}

Result<void> withdraw(const std::filesystem::path& folder, const std::string& file_name) {
    State state = load(folder);
    state.allowed.erase(file_name);
    return write_allowed(folder, state.allowed);
}

std::wstring catalogue() {
    return to_wide(WINCPP_MODS_URL);
}

Result<void> refresh(const std::filesystem::path& folder) {
    const std::string key = update::built_in().key_hex;
    if (catalogue().empty() || key.empty()) {
        return Error{std::wstring(t(Text::mods_no_catalogue))};
    }
    const auto list = update::fetch(catalogue() + L"/reviewed.txt", 256U << 10);
    if (!list) {
        return list.error();
    }
    const auto signature = update::fetch(catalogue() + L"/reviewed.sig", 1024);
    if (!signature) {
        return signature.error();
    }
    if (!update::signed_by(list.value(), signature.value(), key) || !mods::parse_listed(list.value(), mods::kReviewedHead)) {
        return Error{std::wstring(t(Text::mods_bad_list))};
    }
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (const auto done = write_file_atomic(folder / kSignature, signature.value()); !done) {
        return done;
    }
    return write_file_atomic(folder / kReviewed, list.value());
}

Result<void> install(const std::filesystem::path& folder, const State& state, const std::string& file_name) {
    const auto listed = state.reviewed.find(file_name);
    if (catalogue().empty() || listed == state.reviewed.end() || !mods::mod_name(file_name)) {
        return Error{std::wstring(t(Text::mods_no_catalogue))};
    }
    std::wstring address = catalogue() + L"/";
    for (const char c : file_name) {
        address += c == ' ' ? std::wstring(L"%20") : std::wstring(1, static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    const auto bytes = update::fetch(address, 1U << 20);
    if (!bytes) {
        return bytes.error();
    }
    if (sha_of(bytes.value()) != listed->second) {
        return Error{std::wstring(t(Text::mods_bad_file))}; // not the text that was reviewed
    }
    return write_file_atomic(folder / to_wide(file_name), bytes.value());
}

std::string sha_of(std::string_view bytes) {
    return update::sha256_hex(bytes);
}

} // namespace wincpp::launcher::modreview
