// Which mods the owner reviewed and which the user allowed, as they lie in the mods folder, and the catalogue the
// reviewed mods come from. The reviewed list counts only with the owner's signature, checked at every reading, so a
// program that writes into the folder cannot make a mod "reviewed".
#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include <wincpp/result.h>

#include "modcore.h"

namespace wincpp::launcher::modreview {

struct State {
    mods::Listed reviewed, allowed;
    bool has_key = false; // this build was given the owner's public key
    std::string stamp;    // changes whenever one of the lists does
};
State load(const std::filesystem::path& folder);
/// "Is this very file one the user allowed?"
bool is_allowed(const State& state, const std::string& file_name, const std::string& sha);
Result<void> allow(const std::filesystem::path& folder, const std::string& file_name, const std::string& sha);
Result<void> withdraw(const std::filesystem::path& folder, const std::string& file_name);

/// The address the reviewed list and its mods are fetched from (WINCPP_MODS_URL). Empty: this build has no catalogue.
std::wstring catalogue();
/// Fetches the reviewed list with its signature and keeps both in the folder. Nothing is kept unless the signature is good.
Result<void> refresh(const std::filesystem::path& folder);
/// Fetches a reviewed mod and puts it into the folder, if its bytes are the reviewed ones.
Result<void> install(const std::filesystem::path& folder, const State& state, const std::string& file_name);

std::string sha_of(std::string_view bytes);

} // namespace wincpp::launcher::modreview
