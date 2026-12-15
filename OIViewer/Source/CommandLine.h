#pragma once

#include <RendererDiscovery.h>
#include <LLUtils/StringDefs.h>
#include <filesystem>
#include <optional>
#include <variant>

namespace OIV
{
    enum class ResizeRenderingMode
    {
        Immediate,
        Deferred,
    };

    struct CommandLineParameters
    {
        std::optional<LLUtils::native_string_type> inputPath;
        RendererOptions rendering;
        std::optional<ResizeRenderingMode> resizeRendering;
        bool profileThumbnailScroll{};
        bool profileThumbnailScrollBarDrag{};
        std::filesystem::path profileThumbnailScrollMarker;
    };

    // Output text is UTF-8; platform entry points handle console encoding.
    struct CommandLineExit
    {
        int exitCode = 0;
        std::string standardOutput;
        std::string standardError;
    };

    using CommandLineParseResult = std::variant<CommandLineParameters, CommandLineExit>;
    // Native argv is UTF-16 on Windows and UTF-8 on Linux; positional tokens form one path.
    // Help, version, and parse errors return text and exit status without initializing graphics.
    CommandLineParseResult ParseCommandLine(int argc, const LLUtils::native_char_type* const* argv);
    bool ShouldForwardInput(const CommandLineParameters& parameters);
}  // namespace OIV
