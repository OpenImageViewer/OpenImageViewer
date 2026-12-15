#include <catch2/catch_session.hpp>

#include <LLUtils/PlatformUtility.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <stdlib.h>
#include <vector>

namespace
{
    bool WriteCapture(const char* fileName, const char* value)
    {
        if (fileName == nullptr || value == nullptr)
            return false;

        const std::filesystem::path destination(fileName);
        const auto temporary = destination.string() + ".tmp";
        std::ofstream output(temporary, std::ios::binary);
        output << value;
        output.flush();
        if (!output.good())
            return false;
        output.close();

        std::error_code error;
        std::filesystem::rename(temporary, destination, error);
        return !error;
    }

    std::string QuoteDesktopArgument(std::string_view value)
    {
        std::string quoted{"\""};
        for (const char character : value)
        {
            if (character == '\\' || character == '"')
                quoted.push_back('\\');
            if (character == '%')
                quoted.push_back('%');
            quoted.push_back(character);
        }
        quoted.push_back('"');
        return quoted;
    }

    bool ConfigureTestUriHandler(const std::filesystem::path& root)
    {
        const auto dataHome   = root / "data";
        const auto configHome = root / "config";
        const auto apps       = dataHome / "applications";
        std::filesystem::create_directories(apps);
        std::filesystem::create_directories(configHome);

        std::ofstream desktopFile(apps / "oiv-shell-command-test.desktop");
        desktopFile << "[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=OIViewer Shell Command Test Handler\n"
                    << "Exec=" << QuoteDesktopArgument(LLUtils::PlatformUtility::GetExePath())
                    << " --capture-uri %u\n"
                       "NoDisplay=true\n"
                       "Terminal=false\n"
                       "MimeType=x-scheme-handler/https;\n";
        desktopFile.close();
        if (!desktopFile)
            return false;

        std::ofstream mimeApps(configHome / "mimeapps.list");
        mimeApps << "[Default Applications]\n"
                    "x-scheme-handler/https=oiv-shell-command-test.desktop;\n";
        mimeApps.close();
        if (!mimeApps)
            return false;

        const auto dataHomeString   = dataHome.string();
        const auto configHomeString = configHome.string();
        const auto rootString       = root.string();
        return setenv("XDG_DATA_HOME", dataHomeString.c_str(), 1) == 0 &&
               setenv("XDG_CONFIG_HOME", configHomeString.c_str(), 1) == 0 &&
               setenv("OIV_SHELL_COMMAND_TEST_ROOT", rootString.c_str(), 1) == 0 &&
               setenv("GIO_USE_PORTALS", "0", 1) == 0;
    }

    int RunChildCapture(int argumentCount, char** arguments)
    {
        if (argumentCount >= 3 && std::string_view(arguments[1]) == "--capture-uri")
        {
            const char* destination = std::getenv("OIV_SHELL_COMMAND_TEST_URI_CAPTURE");
            return WriteCapture(destination, arguments[2]) ? 0 : 2;
        }

        if (argumentCount == 2)
        {
            const char* destination = std::getenv("OIV_SHELL_COMMAND_TEST_ARGUMENT_CAPTURE");
            if (destination != nullptr)
                return WriteCapture(destination, arguments[1]) ? 0 : 2;
        }
        return -1;
    }
}  // namespace

int main(int argumentCount, char** arguments)
{
    const int childResult = RunChildCapture(argumentCount, arguments);
    if (childResult >= 0)
        return childResult;

    auto rootTemplate = (std::filesystem::temp_directory_path() / "oiv-shell-command-tests-XXXXXX").string();
    std::vector<char> rootBuffer(rootTemplate.begin(), rootTemplate.end());
    rootBuffer.push_back('\0');
    const char* rootName = mkdtemp(rootBuffer.data());
    if (rootName == nullptr)
        return 2;

    const std::filesystem::path root(rootName);
    std::error_code ignored;
    if (!ConfigureTestUriHandler(root))
    {
        std::filesystem::remove_all(root, ignored);
        return 2;
    }

    const int result = Catch::Session().run(argumentCount, arguments);
    std::filesystem::remove_all(root, ignored);
    return result;
}
