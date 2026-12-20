// Pictures for the photo viewer: decoding through WIC (any format Windows has a codec for), scaling, quarter turns.
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::photo {

/// Top-down opaque BGRA.
struct Image {
    int w = 0, h = 0;
    std::vector<std::uint8_t> bgra;
};

/// Whether the file's extension is one the viewer shows (jpg, png, webp, heic, ...).
bool is_picture(const std::filesystem::path& file);

/// EXIF orientation (1..8) -> the WICBitmapTransformOptions that make the picture upright.
int exif_transform(unsigned orientation) noexcept;

/// Starts COM on this thread for as long as the object lives. Every thread that decodes or scales needs one.
class ComScope {
public:
    explicit ComScope(bool single_threaded);
    ~ComScope();
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    bool started_ = false;
};

/// The picture upright (by its EXIF orientation), transparent pixels composited over `background` (B, G, R).
/// The error message is the Windows error code: the caller puts it into its own sentence.
Result<Image> decode(const std::filesystem::path& file, std::array<std::uint8_t, 3> background);

/// `image` scaled to w x h with WIC's high-quality cubic filter (Fant on a Windows without it): a big photo shown
/// small stays sharp and smooth, where GDI's halftone leaves it soft and jagged.
std::optional<std::vector<std::uint8_t>> scaled(const Image& image, int w, int h);

/// `image` turned a quarter clockwise or counter-clockwise: for a photo the camera saved the wrong way up.
Image turned(const Image& image, bool clockwise);

/// The picture scaled down to the size it is shown at, kept only while it is still the same picture at that size.
/// A new picture of the same size (a folder of 1024x1024 shots) must not be drawn from the previous one's pixels.
class ScaledCache {
public:
    /// The pixels for picture number `shot` shown at w x h, if that is exactly what was stored last; empty otherwise.
    std::span<const std::uint8_t> get(unsigned shot, int w, int h) const noexcept;
    void set(unsigned shot, int w, int h, std::vector<std::uint8_t> pixels);
    void clear() noexcept;

private:
    bool valid_ = false;
    unsigned shot_ = 0;
    int w_ = 0, h_ = 0;
    std::vector<std::uint8_t> pixels_;
};

} // namespace wincpp::photo
