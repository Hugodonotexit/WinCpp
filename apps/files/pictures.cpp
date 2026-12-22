#include "pictures.h"

#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <shobjidl.h>

#include <wil/com.h>
#include <wil/resource.h>

namespace wincpp::files::pictures {

namespace {

constexpr std::size_t kMostBytes = std::size_t{128} << 20; // of all pictures kept: then they start over
constexpr std::size_t kMostWishes = 600;                   // more than a screen holds: older ones were scrolled past

struct Wish {
    std::wstring key, path;
    int size = 0;
    unsigned folder = 0;
};
struct Kept {
    wil::unique_hbitmap bitmap;
    Picture picture;
};
struct Made {
    std::wstring key;
    unsigned folder = 0;
    Kept kept;
};

struct Store {
    std::map<std::wstring, std::optional<Kept>> known; // the window's thread only; nothing: asked for
    std::size_t bytes = 0;
    HWND window = nullptr;
    UINT ready = 0;
    std::mutex lock; // what follows is shared with the thread
    std::condition_variable_any wake;
    std::vector<Wish> wishes; // the newest last
    std::vector<Made> made;
    unsigned folder = 0;
    std::jthread worker;
};
Store s;

/// The shell's picture as one of ours, top row first. A photo's picture may come with an empty alpha: it is solid. An
/// icon's may come with its colours not yet multiplied by alpha, as a colour above its alpha tells.
Kept copy_of(HBITMAP from) {
    Kept out;
    BITMAP facts = {};
    if (GetObjectW(from, sizeof(facts), &facts) == 0 || facts.bmWidth <= 0 || facts.bmHeight == 0) {
        return out;
    }
    const int width = facts.bmWidth, height = std::abs(facts.bmHeight);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    const wil::unique_hdc dc(CreateCompatibleDC(nullptr));
    wil::unique_hbitmap bitmap(CreateDIBSection(dc.get(), &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!bitmap || GetDIBits(dc.get(), from, 0, static_cast<UINT>(height), bits, &info, DIB_RGB_COLORS) == 0) {
        return out;
    }
    auto* pixels = static_cast<std::uint32_t*>(bits);
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (std::none_of(pixels, pixels + count, [](std::uint32_t p) { return (p >> 24) != 0; })) {
        std::for_each(pixels, pixels + count, [](std::uint32_t& p) { p |= 0xFF000000U; });
    } else if (std::any_of(pixels, pixels + count, [](std::uint32_t p) { return std::max({p & 0xFF, (p >> 8) & 0xFF, (p >> 16) & 0xFF}) > (p >> 24); })) {
        std::for_each(pixels, pixels + count, [](std::uint32_t& p) {
            const std::uint32_t alpha = p >> 24;
            const auto part = [&p, alpha](int shift) { return (((p >> shift) & 0xFF) * alpha + 127) / 255 << shift; };
            p = (alpha << 24) | part(16) | part(8) | part(0);
        });
    }
    out.picture = {bitmap.get(), width, height};
    out.bitmap = std::move(bitmap);
    return out;
}

Kept make(const Wish& wish) {
    wil::com_ptr_nothrow<IShellItemImageFactory> item;
    wil::unique_hbitmap bitmap;
    if (FAILED(SHCreateItemFromParsingName(wish.path.c_str(), nullptr, IID_PPV_ARGS(&item))) || FAILED(item->GetImage({wish.size, wish.size}, SIIGBF_RESIZETOFIT, &bitmap)) || !bitmap) {
        return {};
    }
    return copy_of(bitmap.get());
}

void work(std::stop_token stop) {
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    for (;;) {
        Wish wish;
        {
            std::unique_lock guard(s.lock);
            if (!s.wake.wait(guard, stop, [] { return !s.wishes.empty(); })) {
                return;
            }
            wish = std::move(s.wishes.back());
            s.wishes.pop_back();
        }
        Kept kept = make(wish);
        bool first = false;
        {
            const std::lock_guard guard(s.lock);
            if (wish.folder != s.folder) {
                continue;
            }
            first = s.made.empty(); // the message under way takes the others with it
            s.made.push_back({std::move(wish.key), wish.folder, std::move(kept)});
        }
        if (first) {
            PostMessageW(s.window, s.ready, 0, 0);
        }
    }
}

} // namespace

void start(HWND window, UINT ready) {
    s.window = window;
    s.ready = ready;
}

void stop() {
    s.worker = {};
    s.known.clear();
    s.made.clear();
}

void forget() {
    s.known.clear();
    s.bytes = 0;
    const std::lock_guard guard(s.lock);
    ++s.folder;
    s.wishes.clear();
    s.made.clear();
}

const Picture* get(const std::wstring& path, std::uint64_t written, int size) {
    const std::wstring key = std::to_wstring(size) + L'|' + std::to_wstring(written) + L'|' + path;
    if (const auto found = s.known.find(key); found != s.known.end()) {
        return found->second && found->second->picture.bitmap != nullptr ? &found->second->picture : nullptr;
    }
    s.known.emplace(key, std::nullopt);
    {
        const std::lock_guard guard(s.lock);
        s.wishes.push_back({key, path, size, s.folder});
        if (s.wishes.size() > kMostWishes) {
            s.known.erase(s.wishes.front().key); // asked for again when it is in sight again
            s.wishes.erase(s.wishes.begin());
        }
    }
    if (!s.worker.joinable()) {
        s.worker = std::jthread(work); // most windows never show an icon view
    }
    s.wake.notify_one();
    return nullptr;
}

bool take() {
    std::vector<Made> made;
    {
        const std::lock_guard guard(s.lock);
        made.swap(s.made);
    }
    for (Made& one : made) {
        const std::size_t bytes = static_cast<std::size_t>(one.kept.picture.width) * static_cast<std::size_t>(one.kept.picture.height) * 4;
        if (s.bytes + bytes > kMostBytes) {
            std::erase_if(s.known, [](const auto& known) { return known.second.has_value(); });
            s.bytes = 0;
        }
        s.bytes += bytes;
        s.known.insert_or_assign(std::move(one.key), std::optional<Kept>(std::move(one.kept)));
    }
    return !made.empty();
}

void draw(HDC dc, const Picture& picture, const RECT& box, bool faint) {
    const wil::unique_hdc from(CreateCompatibleDC(dc));
    const auto before = wil::SelectObject(from.get(), picture.bitmap);
    const int x = (box.left + box.right - picture.width) / 2, y = (box.top + box.bottom - picture.height) / 2;
    AlphaBlend(dc, x, y, picture.width, picture.height, from.get(), 0, 0, picture.width, picture.height, {AC_SRC_OVER, 0, static_cast<BYTE>(faint ? 128 : 255), AC_SRC_ALPHA});
}

} // namespace wincpp::files::pictures
