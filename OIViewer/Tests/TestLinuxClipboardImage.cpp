#if defined(OIVIEWER_PLATFORM_LINUX)
    #include <catch2/catch_test_macros.hpp>

    #include "SrcPlatform/Linux/ClipboardImage.h"

    #include <gtk/gtk.h>

    #include <array>
    #include <algorithm>
    #include <cstddef>
    #include <span>

TEST_CASE("Linux clipboard image decoding accepts valid images and rejects malformed data", "[clipboard][linux]")
{
    GdkPixbuf* source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 2, 2);
    REQUIRE(source != nullptr);
    auto* pixels = gdk_pixbuf_get_pixels(source);
    std::fill_n(pixels, gdk_pixbuf_get_byte_length(source), 0x7f);

    gchar* encoded = nullptr;
    gsize encodedSize = 0;
    GError* error = nullptr;
    REQUIRE(gdk_pixbuf_save_to_buffer(source, &encoded, &encodedSize, "png", &error, nullptr) != FALSE);
    REQUIRE(error == nullptr);
    g_object_unref(source);

    const auto image = OIV::LinuxClipboard::DecodeImage(
        std::span(reinterpret_cast<const std::byte*>(encoded), encodedSize));
    REQUIRE(image != nullptr);
    REQUIRE(image->GetWidth() == 2);
    REQUIRE(image->GetHeight() == 2);
    REQUIRE_FALSE(OIV::LinuxClipboard::DecodeImage(
        std::span(reinterpret_cast<const std::byte*>(encoded), encodedSize), 1));
    g_free(encoded);

    constexpr std::array malformed{std::byte{'n'}, std::byte{'o'}, std::byte{'t'}, std::byte{'i'},
                                    std::byte{'m'}, std::byte{'a'}, std::byte{'g'}, std::byte{'e'}};
    REQUIRE_FALSE(OIV::LinuxClipboard::DecodeImage(malformed));
}
#endif
