// The mods of the user, alive in the search card: one thread that owns every mod and runs their blocks one after
// another, so a slow mod delays other mods and never the card. Mods are the ".lua" files in %APPDATA%\WinCpp\mods.
#pragma once
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include <windows.h>

#include "mods.h"

namespace wincpp::launcher::modhost {

struct Hit {
    std::size_t mod = 0;
    mods::Row row;
};

std::filesystem::path mods_folder();
/// Starts the thread and loads the mods. `changed` is posted to `main` whenever the set of shortcuts is new.
void start(HWND main, UINT changed);
/// False when a mod is still busy (it may sit in a message box): the thread is then left to end with the process.
bool stop();
/// Looks whether the folder's files changed, and loads the mods again if so. Returns at once.
void refresh();
/// What the mods offer for the typed text. Waits at most `wait`: mods that are busy offer nothing this time.
std::vector<Hit> rows(const std::string& typed, std::chrono::milliseconds wait);
/// Runs a command row. Returns at once.
void run(const Hit& hit);
/// The shortcuts of all mods, in the order hotkey() counts them.
std::vector<mods::Hotkey> hotkeys();
void hotkey(std::size_t number);

/// News for the on() blocks of the mods. Each returns at once; while the mods are busy only the latest news of a
/// kind is kept, and news that repeats the last one is dropped. Mods that do not listen cost nothing.
void clipboard_changed();
void window_changed(const std::wstring& title, const std::wstring& program);
void battery_changed(int percent, bool charging);
/// Whether any loaded mod listens for the event: the card does not watch what nobody wants to hear of.
bool listens(mods::Event event);

/// The abbreviations of all mods' expand(), in the order expand() counts them. The card watches the keyboard for
/// them, and only while there are any.
std::vector<std::wstring> abbreviations();
/// Abbreviation `number` was typed: its mod gives the text, and the abbreviation is replaced by it. Returns at once.
void expand(std::size_t number);

/// Opens what a mod's open() or a mod's row names, after the same check: a page, a folder or a document.
bool open_target(const std::string& target);

/// Puts text on the clipboard.
void copy_text(const std::wstring& text);

/// "--mods": the window that lists the mods with their state, allows one, and installs reviewed ones.
int show_mods_window();

/// "--check <file>": loads the mod without letting it reach anything, and says what it registers or why it fails.
int check(const std::wstring& file);

} // namespace wincpp::launcher::modhost
