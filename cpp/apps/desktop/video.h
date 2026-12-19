// The video wallpaper's frames: a thread decodes the file with Media Foundation, round and round, and hands the
// window one picture at a time. No sound: a wallpaper is silent.
//
// With a graphics card the frames never leave it: they are decoded and scaled there and copied into one texture
// that the window's own device opens (shared()). Without one, or when the window cannot draw that texture
// (memory_only()), each frame is copied to memory and frame() hands it over.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

namespace wincpp::desktop {

class Video {
public:
    /// Frames are decoded large enough to cover `width` x `height`. Each new one is announced by posting
    /// `message` to `window`, one at a time: the next comes only after frame() took the last.
    Video(std::wstring file, int speed, int width, int height, HWND window, UINT message);
    ~Video();
    Video(const Video&) = delete;
    Video& operator=(const Video&) = delete;

    /// A paused video keeps its last frame and decodes nothing.
    void pause(bool on);
    /// The texture that holds the newest frame and its size; null while the frames come through memory. A new
    /// handle is a new texture (the video's size changed). To be called for every announced frame.
    HANDLE shared(int& width, int& height);
    /// From now on the frames come through memory.
    void memory_only() { memory_only_ = true; }
    /// Hands the newest frame to `use`: 32-bit pixels, blue first, top row first. False before the first frame,
    /// and while the frames stay on the graphics card.
    bool frame(const std::function<void(const std::uint8_t* pixels, int width, int height)>& use);
    /// The file could not be played: no frame will come.
    bool failed() const noexcept { return failed_; }

private:
    void work();
    bool wait(DWORD ms); // false: asked to stop

    std::wstring file_;
    int speed_, width_, height_;
    HWND window_;
    UINT message_;
    wil::unique_event_nothrow wake_; // set to stop or to end a pause
    std::atomic<bool> stop_{false}, paused_{false}, failed_{false}, announced_{false}, memory_only_{false};
    HANDLE shared_ = nullptr;          // under lock_
    std::mutex lock_;
    std::vector<std::uint8_t> pixels_; // under lock_
    int frame_w_ = 0, frame_h_ = 0;    // under lock_
    std::thread thread_;
};

} // namespace wincpp::desktop
