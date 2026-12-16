#include <catch2/catch_test_macros.hpp>

#ifdef OIV_TEST_PLATFORM_LINUX
    #include "Helpers/ShellCommandHandler.h"

TEST_CASE("Google Maps shell command reports missing image location on Linux")
{
    const OIV::CommandManager::CommandRequest request{
        .displayName = "Open location in Google Maps",
        .commandName = "cmd_shell",
        .args        = OIV::CommandManager::CommandArgs::FromString("cmd=openWithGoogleMaps")};

    const auto result = OIV::ShellCommandHandler::Execute(request, {}, nullptr);

    CHECK(result == "No geo location data found");
}
#endif
