#include <catch2/catch_test_macros.hpp>

#include "Helpers/ShellCommandHandler.h"

#include <gio/gio.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace
{
    class TemporaryEnvironmentVariable
    {
      public:

        TemporaryEnvironmentVariable(const char* name, const std::string& value) : fName(name)
        {
            REQUIRE(g_setenv(fName.c_str(), value.c_str(), TRUE));
        }

        ~TemporaryEnvironmentVariable() { g_unsetenv(fName.c_str()); }

      private:

        std::string fName;
    };

    std::filesystem::path TestRoot()
    {
        return std::filesystem::path(std::getenv("OIV_SHELL_COMMAND_TEST_ROOT"));
    }

    std::string WaitForCapturedValue(const std::filesystem::path& captureFile)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (std::filesystem::exists(captureFile))
            {
                std::ifstream input(captureFile, std::ios::binary);
                return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return {};
    }

    OIV::CommandManager::CommandRequest MakeRequest(const std::string& command)
    {
        return {.displayName = "Test shell command",
                .commandName = "cmd_shell",
                .args        = OIV::CommandManager::CommandArgs::FromString("cmd=" + command)};
    }

    OIV::ViewerImage MakeLocatedImage()
    {
        auto item                    = std::make_shared<IMCodec::ImageItem>();
        item->itemType               = IMCodec::ImageItemType::Image;
        item->descriptor.width       = 1;
        item->descriptor.height      = 1;
        auto metadata                = std::make_shared<IMCodec::ItemMetaData>();
        metadata->exifData.latitude  = 31.25;
        metadata->exifData.longitude = 34.75;
        return {.pixels   = std::make_shared<IMCodec::Image>(item, IMCodec::ImageItemType::Unknown),
                .metadata = std::move(metadata)};
    }
}  // namespace

TEST_CASE("Linux new-window command passes a path as one child argument")
{
    const auto captureFile     = TestRoot() / "new-window-argument.txt";
    const std::string filePath = (TestRoot() / "image with spaces; and $ signs.jpg").string();
    TemporaryEnvironmentVariable capture("OIV_SHELL_COMMAND_TEST_ARGUMENT_CAPTURE", captureFile.string());

    const auto request = MakeRequest("newWindow");
    const auto result  = OIV::ShellCommandHandler::Execute(request, filePath, nullptr);

    CHECK(result == request.displayName);
    CHECK(WaitForCapturedValue(captureFile) == filePath);
}

TEST_CASE("Linux Google Maps command launches the formatted EXIF URI through the selected handler")
{
    const auto captureFile = TestRoot() / "google-maps-uri.txt";
    TemporaryEnvironmentVariable capture("OIV_SHELL_COMMAND_TEST_URI_CAPTURE", captureFile.string());
    const auto request = MakeRequest("openWithGoogleMaps");
    const auto image   = MakeLocatedImage();

    const auto result = OIV::ShellCommandHandler::Execute(request, {}, &image);

    CHECK(result == request.displayName);
    CHECK(WaitForCapturedValue(captureFile) == "https://www.google.com/maps/place/@31.25,34.75,300m/data=!3m1!1e3");
}
