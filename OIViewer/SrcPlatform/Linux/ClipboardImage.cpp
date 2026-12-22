#include "ClipboardImage.h"

#include <gtk/gtk.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unistd.h>

namespace OIV::LinuxClipboard
{
    namespace
    {
        std::optional<uint64_t> ReadCgroupValue(const std::filesystem::path& path)
        {
            std::ifstream file(path);
            std::string text;
            uint64_t value{};
            if (!(file >> text))
                return std::nullopt;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc{} && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
        }

        std::optional<uint64_t> GetCgroupAvailableBytes()
        {
            std::ifstream memberships("/proc/self/cgroup");
            std::string line;
            while (std::getline(memberships, line))
            {
                const size_t firstColon = line.find(':');
                const size_t secondColon = line.find(':', firstColon + 1);
                if (firstColon == std::string::npos || secondColon == std::string::npos)
                    continue;

                const std::string_view controllers(line.data() + firstColon + 1, secondColon - firstColon - 1);
                const bool unified = controllers.empty();
                const bool memoryController = controllers == "memory" || controllers.starts_with("memory,") ||
                                              controllers.ends_with(",memory") || controllers.find(",memory,") !=
                                                                                     std::string_view::npos;
                if (!unified && !memoryController)
                    continue;

                const auto root = std::filesystem::path(unified ? "/sys/fs/cgroup" : "/sys/fs/cgroup/memory");
                const std::string_view membershipPath(line.data() + secondColon + 1,
                                                      line.size() - secondColon - 1);
                auto directory = root / (membershipPath.starts_with('/') ? membershipPath.substr(1) : membershipPath);
                uint64_t available = std::numeric_limits<uint64_t>::max();
                while (directory == root || directory.string().starts_with(root.string() + "/"))
                {
                    const auto limit = ReadCgroupValue(directory / (unified ? "memory.max" : "memory.limit_in_bytes"));
                    const auto usage = ReadCgroupValue(directory / (unified ? "memory.current" : "memory.usage_in_bytes"));
                    if (limit && usage)
                        available = std::min(available, *limit > *usage ? *limit - *usage : 0);
                    if (directory == root)
                        break;
                    directory = directory.parent_path();
                }
                if (available != std::numeric_limits<uint64_t>::max())
                    return available;
            }
            return std::nullopt;
        }

        uint64_t GetClipboardPixelLimit()
        {
            constexpr uint64_t fallbackLimit = 64 * 1024 * 1024;
            const long availablePages = sysconf(_SC_AVPHYS_PAGES);
            const long pageSize = sysconf(_SC_PAGESIZE);
            uint64_t availableBytes = std::numeric_limits<uint64_t>::max();
            if (availablePages > 0 && pageSize > 0)
                availableBytes = static_cast<uint64_t>(availablePages) * static_cast<uint64_t>(pageSize);

            if (const auto cgroupAvailableBytes = GetCgroupAvailableBytes())
                availableBytes = std::min(availableBytes, *cgroupAvailableBytes);
            if (availableBytes == std::numeric_limits<uint64_t>::max())
                return fallbackLimit;

            // Reserve at least seven eighths of currently available memory for the app and system.
            constexpr uint64_t peakBytesPerPixel = 8;
            return availableBytes / (8 * peakBytesPerPixel);
        }

        IMCodec::ImageSharedPtr CreateImageFromPixbuf(GdkPixbuf* pixbuf)
        {
            if (pixbuf == nullptr || gdk_pixbuf_get_colorspace(pixbuf) != GDK_COLORSPACE_RGB ||
                gdk_pixbuf_get_bits_per_sample(pixbuf) != 8)
            {
                return nullptr;
            }

            const int width    = gdk_pixbuf_get_width(pixbuf);
            const int height   = gdk_pixbuf_get_height(pixbuf);
            const int channels = gdk_pixbuf_get_n_channels(pixbuf);
            if (width <= 0 || height <= 0 || (channels != 3 && channels != 4))
                return nullptr;

            const int sourceRowStride = gdk_pixbuf_get_rowstride(pixbuf);
            if (sourceRowStride <= 0)
                return nullptr;

            const size_t targetPitch = static_cast<size_t>(width) * static_cast<size_t>(channels);
            const size_t sourcePitch = static_cast<size_t>(sourceRowStride);
            if (targetPitch > std::numeric_limits<uint32_t>::max() || sourcePitch < targetPitch ||
                static_cast<size_t>(height) > std::numeric_limits<size_t>::max() / targetPitch)
            {
                return nullptr;
            }

            using namespace IMCodec;
            auto imageItem                           = std::make_shared<ImageItem>();
            imageItem->itemType                      = ImageItemType::Image;
            imageItem->descriptor.width              = static_cast<uint32_t>(width);
            imageItem->descriptor.height             = static_cast<uint32_t>(height);
            imageItem->descriptor.rowPitchInBytes    = static_cast<uint32_t>(targetPitch);
            imageItem->descriptor.texelFormatStorage = channels == 4 ? TexelFormat::I_R8_G8_B8_A8
                                                                     : TexelFormat::I_R8_G8_B8;
            imageItem->descriptor.texelFormatDecompressed = imageItem->descriptor.texelFormatStorage;
            imageItem->data.Allocate(static_cast<size_t>(height) * imageItem->descriptor.rowPitchInBytes);

            const auto* sourcePixels = reinterpret_cast<const std::byte*>(gdk_pixbuf_get_pixels(pixbuf));
            if (sourcePixels == nullptr)
                return nullptr;
            for (int row = 0; row < height; ++row)
            {
                std::memcpy(imageItem->data.data() + static_cast<size_t>(row) * targetPitch,
                            sourcePixels + static_cast<size_t>(row) * sourcePitch, targetPitch);
            }
            return std::make_shared<Image>(imageItem, ImageItemType::Unknown);
        }
    }  // namespace

    IMCodec::ImageSharedPtr DecodeImage(std::span<const std::byte> encodedImage)
    {
        return DecodeImage(encodedImage, GetClipboardPixelLimit());
    }

    IMCodec::ImageSharedPtr DecodeImage(std::span<const std::byte> encodedImage, uint64_t maxPixels)
    {
        if (encodedImage.empty())
            return nullptr;

        GError* error = nullptr;
        GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
        struct DecodeLimitState
        {
            uint64_t maxPixels;
            bool exceeded{};
        } limits{maxPixels};
        g_signal_connect(
            loader, "size-prepared",
            G_CALLBACK(+[](GdkPixbufLoader* imageLoader, int width, int height, gpointer state)
            {
                auto& decodeLimits = *static_cast<DecodeLimitState*>(state);
                decodeLimits.exceeded = width <= 0 || height <= 0 ||
                                        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) >
                                            decodeLimits.maxPixels;
                if (decodeLimits.exceeded)
                    gdk_pixbuf_loader_set_size(imageLoader, 1, 1);
            }),
            &limits);
        const gboolean wrote = gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(encodedImage.data()),
                                                       encodedImage.size(), &error);
        const gboolean closed = wrote != FALSE ? gdk_pixbuf_loader_close(loader, &error) : FALSE;
        GdkPixbuf* pixbuf = wrote != FALSE && closed != FALSE ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
        auto image = limits.exceeded ? nullptr : CreateImageFromPixbuf(pixbuf);
        g_object_unref(loader);
        if (error != nullptr)
            g_error_free(error);
        return image;
    }
}  // namespace OIV::LinuxClipboard
