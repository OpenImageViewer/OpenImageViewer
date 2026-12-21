#include <catch2/catch_test_macros.hpp>
#include <OIVAppCore/ImageResidencyCache.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>

namespace
{
    struct TemporaryDirectory
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-multi-image-thumbnail-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        ~TemporaryDirectory()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };
}  // namespace

TEST_CASE("Thumbnail generation selects a suitable image from a multi-size icon", "[oiviewer][thumbnail][multi-image]")
{
    const auto viewerRoot = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR).parent_path().parent_path();
    const auto iconPath   = viewerRoot / "AppIcons" / "OIVIcon.ico";
    REQUIRE(std::filesystem::exists(iconPath));

    TemporaryDirectory temp;
    OIV::ImageResidencyCache residency(temp.path / "Thumbnails");
    const auto thumbnail =
        residency.requestResidencyAsync(iconPath.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();

    REQUIRE(thumbnail);
    CHECK(thumbnail->GetWidth() > 16);
    CHECK(thumbnail->GetHeight() > 16);
}

TEST_CASE("Thumbnail cache folder files load directly as thumbnails", "[oiviewer][thumbnail][cache-folder]")
{
    const auto viewerRoot = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR).parent_path().parent_path();
    const auto sourcePath = viewerRoot / "Resources" / "resize-picture.png";
    REQUIRE(std::filesystem::exists(sourcePath));

    TemporaryDirectory temp;
    const auto cacheDirectory = temp.path / "Thumbnails";
    OIV::ImageResidencyCache residency(cacheDirectory);
    const auto originalThumbnail =
        residency.requestResidencyAsync(sourcePath.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();
    REQUIRE(originalThumbnail);

    const auto cachedFile = std::ranges::find_if(std::filesystem::directory_iterator(cacheDirectory),
                                                 std::filesystem::directory_iterator{},
                                                 [](const auto& entry) { return entry.path().extension() == ".webp"; });
    REQUIRE(cachedFile != std::filesystem::directory_iterator{});
    CHECK(residency.getThumbnailCacheFilePath(sourcePath.native()) == cachedFile->path());
    const auto folderThumbnail =
        residency.requestResidencyAsync(cachedFile->path().native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();

    REQUIRE(folderThumbnail);
    CHECK(folderThumbnail->GetWidth() == originalThumbnail->GetWidth());
    CHECK(folderThumbnail->GetHeight() == originalThumbnail->GetHeight());
}
