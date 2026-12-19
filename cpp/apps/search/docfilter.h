// PDF and old Office documents through the filters Windows ships for its own indexer (IFilter). A filter parses
// whatever file it is given, so it runs in a process of its own: this same exe started with "--filter-text <path>".
// One that crashes or hangs on a broken document takes nothing with it.
#pragma once
#include <chrono>
#include <optional>
#include <string>

namespace wincpp::search {

inline constexpr std::wstring_view kFilterArgument = L"--filter-text";

/// Call first in the program's entry: a value means this process was the filter and must exit with it.
std::optional<int> serve_filter();
/// The document's text as UTF-8. Empty: the filter crashed, hung or found no text. Nothing: it could not be read.
std::optional<std::string> filtered_text(const std::wstring& path);
/// What filtered_text does with a command line of its own; apart for the tests.
std::optional<std::string> run_apart(const std::wstring& exe, std::wstring command, std::chrono::milliseconds limit);

} // namespace wincpp::search
