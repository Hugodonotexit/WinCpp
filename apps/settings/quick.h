// Windows' small settings: switches, short lists and levels that are one registry value or one call of
// SystemParametersInfo each. The table in quick.cpp says what each is called, which page and group it is on, and how
// it is read and written; all of them belong to the signed-in user.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <wincpp/text.h>

#include "setmodel.h"

namespace wincpp::settings {

/// One of the values of a list. Its name is `text`, or `plain` where it reads the same in every language, or a
/// number of days.
struct Option {
    int value = 0;
    std::optional<Text> text{};
    const wchar_t* plain = nullptr;
    bool days = false;
};
std::wstring option_name(const Option& option);

/// The settings of `page` as rows, under the names of their groups; what this PC does not have is left out. The ids
/// run from `first`.
std::vector<Row> quick_rows(Page page, unsigned first);
std::size_t quick_count() noexcept;
/// What a click on row `index` changes. A list opens at the pointer. The value is the Windows error code, 0 on success and
/// when nothing was picked.
unsigned long quick_clicked(std::size_t index, void* owner_window, int x, int y);
/// A level was moved to `level`, 0..1.
unsigned long quick_slid(std::size_t index, float level);
std::wstring quick_name(std::size_t index);

/// Name and page of each, for the search box.
struct QuickPlace {
    Text name;
    Page page;
};
std::vector<QuickPlace> quick_places();

/// A text value under HKEY_CURRENT_USER; nothing when it is not there.
std::optional<std::wstring> user_text(const std::wstring& key, const wchar_t* name);
unsigned long set_user_text(const std::wstring& key, const wchar_t* name, const std::wstring& value);

} // namespace wincpp::settings
