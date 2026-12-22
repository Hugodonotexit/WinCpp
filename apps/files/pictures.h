// The pictures of the icon views: a photo's or a video's own small picture, or a file's icon in that size, as the
// shell gives them. They are made on a thread of their own, the newest wish first: scrolling past a thousand photos
// asks for all of them, and those in sight now matter most.
#pragma once
#include <cstdint>
#include <string>

#include <windows.h>

namespace wincpp::files::pictures {

struct Picture {
    HBITMAP bitmap = nullptr; // 32 bits, colours times alpha; owned by the store
    int width = 0, height = 0;
};

/// `ready` is posted to `window` when pictures have come.
void start(HWND window, UINT ready);
/// Ends the thread; a picture it is at work on is waited for.
void stop();
/// Another folder is shown: what is still asked for is not wanted any more, and the pictures go.
void forget();
/// The picture of `path` for a square of `size` pixels; nothing while it is being made, or when there is none. A file
/// written since (`written`) gets a new one. Good until the next take(), forget() or stop().
const Picture* get(const std::wstring& path, std::uint64_t written, int size);
/// On `ready`: takes over what has come. True when there is something new to draw.
bool take();
/// Draws it in the middle of `box`, `faint` for a hidden file.
void draw(HDC dc, const Picture& picture, const RECT& box, bool faint);

} // namespace wincpp::files::pictures
