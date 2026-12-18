// What a program's file says about it: its description ("Google Chrome" for chrome.exe) and its icon. Files are
// read on a worker thread, so a slow disk never stalls the table; the window hears when something new is known.
#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include <windows.h>

#include <commctrl.h>

#include "procs.h"

namespace wincpp::taskmgr {

class AppInfos {
public:
    /// `owner` gets `message` (posted) when files have been read; it then calls collect().
    AppInfos(HWND owner, UINT message);
    ~AppInfos();
    AppInfos(const AppInfos&) = delete;
    AppInfos& operator=(const AppInfos&) = delete;

    /// Fills `path`, `user` and `description` of each process from what is known and asks the worker for the rest.
    void fill(std::span<Proc> procs);
    /// Takes over what the worker has read. True when anything came.
    bool collect();
    /// The small icons, for the list view; index 0 is the icon of a program without one.
    HIMAGELIST icons() const noexcept;
    /// The icon index of a file; 0 when it is not known (yet).
    int icon(const std::wstring& path) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace wincpp::taskmgr
