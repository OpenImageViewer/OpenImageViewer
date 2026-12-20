#include <catch2/catch_test_macros.hpp>

#include "Helpers/ShellCommandHandler.h"

#include <gio/gio.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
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

}  // namespace

TEST_CASE("Linux new-window command passes a path as one child argument")
{
    const auto captureFile     = TestRoot() / "new-window-argument.txt";
    const std::string filePath = (TestRoot() / "image with spaces; and $ signs.jpg").string();
    TemporaryEnvironmentVariable capture("OIV_SHELL_COMMAND_TEST_ARGUMENT_CAPTURE", captureFile.string());

    const auto request = MakeRequest("newWindow");
    const auto result  = OIV::ShellCommandHandler::Execute(request, filePath);

    CHECK(result == request.displayName);
    CHECK(WaitForCapturedValue(captureFile) == filePath);
}
