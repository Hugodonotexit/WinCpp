// The asking side of a search inside files: gets the candidate files from the drive's index server and reads them
// here, as the user.
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <wincpp/content.h>
#include <wincpp/result.h>

namespace wincpp::search {

struct InFiles {
    std::vector<std::wstring> paths; // files that hold the phrase, most recently changed first; at most content::kMaxHits
    std::size_t read = 0;            // how many files were opened
    std::size_t known = 0;           // how many were not: an earlier search showed they cannot hold the phrase
    bool cut = false;                // the server's list was too long to send whole
};
/// Nothing: no index server runs for the folder's drive. `alive` turning false stops the reading early.
Result<std::optional<InFiles>> find_in_files(const content::Query& query, const std::function<bool()>& alive);

} // namespace wincpp::search
