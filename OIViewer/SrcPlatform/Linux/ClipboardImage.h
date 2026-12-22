#pragma once

#include <Image.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace OIV::LinuxClipboard
{
    IMCodec::ImageSharedPtr DecodeImage(std::span<const std::byte> encodedImage);
    IMCodec::ImageSharedPtr DecodeImage(std::span<const std::byte> encodedImage, uint64_t maxPixels);
}
