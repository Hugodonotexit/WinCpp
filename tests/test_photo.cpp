#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

#include <wincodec.h>

#include <wincpp/files.h>

#include "helpers.h"
#include "image.h"

using namespace wincpp;
using Bytes = std::vector<std::uint8_t>;

namespace {

std::uint32_t crc(const Bytes& data) {
    std::uint32_t c = ~0u;
    for (const std::uint8_t byte : data) {
        c ^= byte;
        for (int i = 0; i < 8; ++i) {
            c = (c & 1) != 0 ? 0xEDB8'8320u ^ (c >> 1) : c >> 1;
        }
    }
    return ~c;
}

void big_endian(Bytes& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void chunk(Bytes& out, const char* type, const Bytes& data) {
    big_endian(out, static_cast<std::uint32_t>(data.size()));
    Bytes body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    big_endian(out, crc(body));
}

/// A 2x1 PNG, left pixel opaque red, right pixel fully transparent. Built by hand (a stored deflate block): no image file needed.
Bytes tiny_png() {
    const Bytes raw{0, 255, 0, 0, 255, 0, 0, 0, 0}; // filter 0, red opaque, transparent
    std::uint32_t a = 1, b = 0; // Adler-32
    for (const std::uint8_t x : raw) {
        a = (a + x) % 65521;
        b = (b + a) % 65521;
    }
    Bytes z{0x78, 0x01, 0x01, static_cast<std::uint8_t>(raw.size()), 0, static_cast<std::uint8_t>(~raw.size()), 0xFF};
    z.insert(z.end(), raw.begin(), raw.end());
    big_endian(z, (b << 16) | a);
    Bytes png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    chunk(png, "IHDR", {0, 0, 0, 2, 0, 0, 0, 1, 8, 6, 0, 0, 0});
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

Bytes px(std::uint8_t v) {
    return {v, v, v, 255};
}

Bytes join(const Bytes& a, const Bytes& b) {
    Bytes out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

} // namespace

TEST_CASE("a png is decoded and its transparency lands on the background", "[photo][system]") {
    const photo::ComScope com(false);
    const test::TempDir dir;
    const Bytes png = tiny_png();
    test::write_text(dir.path / L"t.png", std::string(png.begin(), png.end()));
    const auto image = photo::decode(dir.path / L"t.png", {10, 20, 30});
    REQUIRE(image);
    CHECK(image.value().w == 2);
    CHECK(image.value().h == 1);
    CHECK(image.value().bgra == Bytes{0, 0, 255, 255, 10, 20, 30, 255}); // opaque red, then the background as given (B, G, R)
}

TEST_CASE("what is no picture is an error, not a crash", "[photo][system]") {
    const photo::ComScope com(false);
    const test::TempDir dir;
    test::write_text(dir.path / L"bad.png", "this is not a picture");
    CHECK_FALSE(photo::decode(dir.path / L"bad.png", {0, 0, 0}));
    const auto missing = photo::decode(dir.path / L"missing.jpg", {0, 0, 0});
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message == system_text(ERROR_FILE_NOT_FOUND)); // in words, not a number
}

TEST_CASE("shrinking keeps the colour and the size", "[photo][system]") {
    const photo::ComScope com(false);
    photo::Image image{64, 48, {}};
    for (int i = 0; i < 64 * 48; ++i) {
        image.bgra.insert(image.bgra.end(), {40, 120, 200, 255});
    }
    const auto out = photo::scaled(image, 16, 12);
    REQUIRE(out);
    REQUIRE(out->size() == 16 * 12 * 4);
    bool flat = true;
    for (std::size_t i = 0; i < out->size(); ++i) {
        flat = flat && std::abs(int((*out)[i]) - int(image.bgra[i % 4])) <= 1;
    }
    CHECK(flat);
    CHECK_FALSE(photo::scaled(image, 0, 12));
    CHECK_FALSE(photo::scaled(photo::Image{4, 4, Bytes(3)}, 2, 2)); // fewer pixels than the size says
}

TEST_CASE("a quarter turn moves the corners", "[photo]") {
    const photo::Image row{2, 1, join(px(1), px(2))}; // one row: 1 2
    const photo::Image right = photo::turned(row, true);
    CHECK(right.w == 1);
    CHECK(right.h == 2);
    CHECK(right.bgra == join(px(1), px(2))); // turned right, the row stands up: 1 on top
    CHECK(photo::turned(row, false).bgra == join(px(2), px(1))); // turned left: 2 on top
    const photo::Image back = photo::turned(right, false);
    CHECK(back.w == 2);
    CHECK(back.bgra == row.bgra);
}

TEST_CASE("the scaled copy is only of the same picture at the same size", "[photo]") {
    photo::ScaledCache cache;
    CHECK(cache.get(0, 0, 0).empty());
    cache.set(1, 1024, 1024, {1, 2, 3, 4});
    CHECK(cache.get(1, 1024, 1024).size() == 4);
    CHECK(cache.get(2, 1024, 1024).empty()); // the next picture of the folder has the same size
    CHECK(cache.get(1, 640, 480).empty()); // a zoom or a resize
    cache.clear();
    CHECK(cache.get(1, 1024, 1024).empty());
}

TEST_CASE("exif orientations map to the transform that undoes them", "[photo]") {
    CHECK(photo::exif_transform(1) == WICBitmapTransformRotate0);
    CHECK(photo::exif_transform(3) == WICBitmapTransformRotate180);
    CHECK(photo::exif_transform(6) == WICBitmapTransformRotate90);
    CHECK(photo::exif_transform(8) == WICBitmapTransformRotate270);
    CHECK(photo::exif_transform(2) == WICBitmapTransformFlipHorizontal);
    CHECK(photo::exif_transform(0) == WICBitmapTransformRotate0);
    CHECK(photo::exif_transform(99) == WICBitmapTransformRotate0);
}

TEST_CASE("pictures are known by their extension", "[photo]") {
    CHECK(photo::is_picture(L"C:\\a\\b.JPG"));
    CHECK(photo::is_picture(L"x.webp"));
    CHECK_FALSE(photo::is_picture(L"x.txt"));
    CHECK_FALSE(photo::is_picture(L"jpg"));
}
