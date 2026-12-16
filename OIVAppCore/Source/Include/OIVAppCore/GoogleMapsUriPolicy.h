#pragma once

#include <LLUtils/StringDefs.h>
#include <OIVAppCore/ViewerImage.h>

#include <limits>
#include <locale>
#include <optional>

namespace OIV
{
    class GoogleMapsUriPolicy
    {
      public:

        // Both platform launchers use this policy so missing GPS fields and URI formatting stay consistent.
        [[nodiscard]] static std::optional<LLUtils::native_string_type> BuildUri(const ViewerImage* image)
        {
            if (image == nullptr || image->pixels == nullptr || image->metadata == nullptr)
                return std::nullopt;

            const auto& exifData = image->metadata->exifData;
            if (exifData.latitude == std::numeric_limits<double>::max() ||
                exifData.longitude == std::numeric_limits<double>::max())
                return std::nullopt;

            LLUtils::native_stringstream uri;
            uri.imbue(std::locale::classic());
            uri << LLUTILS_TEXT("https://www.google.com/maps/place/@") << exifData.latitude
                << static_cast<LLUtils::native_char_type>(',') << exifData.longitude
                << LLUTILS_TEXT(",300m/data=!3m1!1e3");
            return uri.str();
        }
    };
}  // namespace OIV
