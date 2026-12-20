#include <wincpp/livewall.h>

#include <algorithm>
#include <charconv>

#include <wincpp/utf16.h>

namespace wincpp::livewall {

namespace {

constexpr std::string_view kSection = "desktop";

int even(std::int64_t v) noexcept {
    return static_cast<int>(std::max<std::int64_t>(v & ~std::int64_t{1}, 2));
}

} // namespace

Choice read(const Config& config) {
    Choice out;
    out.video = to_wide(config.get(kSection, "video").value_or(""));
    out.fit = config.get(kSection, "video_fit").value_or("0") == "1";
    out.pause = config.get(kSection, "video_pause").value_or("1") != "0";
    const std::string speed = config.get(kSection, "video_speed").value_or("");
    int number = 0;
    if (const auto r = std::from_chars(speed.data(), speed.data() + speed.size(), number); r.ec == std::errc() && r.ptr == speed.data() + speed.size()) {
        out.speed = std::clamp(number, 25, 200);
    }
    return out;
}

void write(Config& config, const Choice& choice) {
    config.set(kSection, "video", to_utf8(choice.video));
    config.set(kSection, "video_fit", choice.fit ? "1" : "0");
    config.set(kSection, "video_pause", choice.pause ? "1" : "0");
    config.set(kSection, "video_speed", std::to_string(std::clamp(choice.speed, 25, 200)));
}

bool is_video(const std::filesystem::path& file) {
    static constexpr std::wstring_view kKinds[] = {L".mp4", L".m4v", L".mov", L".mkv", L".webm", L".avi", L".wmv"};
    const std::wstring kind = file.extension().native();
    return std::any_of(std::begin(kKinds), std::end(kKinds), [&](std::wstring_view k) { return iequals(k, kind); });
}

Box fill_crop(int picture_w, int picture_h, int w, int h) noexcept {
    if (picture_w <= 0 || picture_h <= 0 || w <= 0 || h <= 0) {
        return {};
    }
    const int crop_w = static_cast<int>(std::min<std::int64_t>(static_cast<std::int64_t>(picture_h) * w / h, picture_w));
    const int crop_h = static_cast<int>(std::min<std::int64_t>(static_cast<std::int64_t>(picture_w) * h / w, picture_h));
    return {(picture_w - crop_w) / 2, (picture_h - crop_h) / 2, std::max(crop_w, 1), std::max(crop_h, 1)};
}

Box fit_inside(int picture_w, int picture_h, int w, int h) noexcept {
    if (picture_w <= 0 || picture_h <= 0 || w <= 0 || h <= 0) {
        return {};
    }
    const int fit_w = static_cast<int>(std::min<std::int64_t>(static_cast<std::int64_t>(picture_w) * h / picture_h, w));
    const int fit_h = static_cast<int>(std::min<std::int64_t>(static_cast<std::int64_t>(picture_h) * w / picture_w, h));
    return {(w - fit_w) / 2, (h - fit_h) / 2, std::max(fit_w, 1), std::max(fit_h, 1)};
}

Box decode_size(int picture_w, int picture_h, int w, int h, int limit) noexcept {
    if (picture_w <= 0 || picture_h <= 0 || w <= 0 || h <= 0 || limit <= 0) {
        return {};
    }
    // the scale that makes the frame cover the screen: the bigger of the two sides' needs, as a fraction n / d
    std::int64_t n = w, d = picture_w;
    if (static_cast<std::int64_t>(h) * picture_w > static_cast<std::int64_t>(w) * picture_h) {
        n = h;
        d = picture_h;
    }
    std::int64_t out_w = picture_w * n / d, out_h = picture_h * n / d;
    if (const std::int64_t longer = std::max(out_w, out_h); longer > limit) {
        out_w = out_w * limit / longer;
        out_h = out_h * limit / longer;
    }
    return {0, 0, even(out_w), even(out_h)};
}

bool frame_due(std::int64_t at, std::int64_t shown) noexcept {
    return at < shown || at - shown >= kTicks / kMaxRate;
}

std::int64_t due_after(std::int64_t at, int speed) noexcept {
    return std::max<std::int64_t>(at, 0) * 100 / std::clamp(speed, 25, 200);
}

bool covers(const Box& window, const Box& screen) noexcept {
    return screen.w > 0 && screen.h > 0 && window.x <= screen.x && window.y <= screen.y && window.x + window.w >= screen.x + screen.w
        && window.y + window.h >= screen.y + screen.h;
}

} // namespace wincpp::livewall
