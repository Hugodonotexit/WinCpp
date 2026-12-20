// How wincpp-shell tells that the WinCpp taskbar and desktop stand in place of the Windows ones: each marks its
// window with a property while it does. A preview of either has no mark.
#pragma once

namespace wincpp::shellmarks {

inline constexpr wchar_t kTaskbarClass[] = L"WinCppTaskbar";
inline constexpr wchar_t kTaskbarMark[] = L"WinCppReplaces"; // set by wincpp-taskbar --replace
inline constexpr wchar_t kDesktopClass[] = L"WinCppDesktop";
inline constexpr wchar_t kDesktopMark[] = L"WinCppCovers"; // set by wincpp-desktop --desktop

} // namespace wincpp::shellmarks
