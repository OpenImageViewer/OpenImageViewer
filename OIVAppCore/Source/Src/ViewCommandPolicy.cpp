#include <LLUtils/StringDefs.h>
#include <OIVAppCore/ViewCommandPolicy.h>

#include <LLUtils/MathUtil.h>
#include <LLUtils/StringUtility.h>

#include <cstdlib>
#include <algorithm>
#include <iomanip>
#include <cmath>
#include <sstream>
#include <string_view>

namespace OIV
{
    namespace
    {
        enum class KeyboardCommandBindingKind
        {
            Other,
            AnimationSpeed,
            SubImageNavigation
        };

        KeyboardCommandBindingKind ClassifyKeyboardCommandBinding(std::string_view commandGroup)
        {
            if (commandGroup == "AnimationSpeedUp" || commandGroup == "AnimationSpeedDown")
                return KeyboardCommandBindingKind::AnimationSpeed;
            if (commandGroup == "NextSubImage" || commandGroup == "PreviousSubImage")
                return KeyboardCommandBindingKind::SubImageNavigation;
            return KeyboardCommandBindingKind::Other;
        }

        bool ShouldExecuteKeyboardCommandBinding(KeyboardCommandBindingKind kind, bool hasAnimationSpeed,
                                                 bool hasSubImageNavigation, bool isAnimationFrame)
        {
            if (!hasAnimationSpeed || !hasSubImageNavigation)
                return true;
            if (isAnimationFrame)
                return kind != KeyboardCommandBindingKind::SubImageNavigation;
            return kind != KeyboardCommandBindingKind::AnimationSpeed;
        }
    }  // namespace

    int32_t WindowWorkingArea::Width() const
    {
        return right - left;
    }

    int32_t WindowWorkingArea::Height() const
    {
        return bottom - top;
    }

    ZoomCommand ViewCommandPolicy::ParseZoom(const CommandManager::CommandArgs& args, CommandInputSource inputSource)
    {
        const std::string cx = args.GetArgValue("cx");
        const std::string cy = args.GetArgValue("cy");
        return ZoomCommand{std::atof(args.GetArgValue("val").c_str()), cx.empty() ? -1 : std::atoi(cx.c_str()),
                           cy.empty() ? -1 : std::atoi(cy.c_str()), inputSource};
    }

    LLUtils::native_string_type ViewCommandPolicy::FormatZoomResult(double scale)
    {
        LLUtils::native_stringstream stream;
        stream << "<textcolor=#ff8930>Zoom <textcolor=#7672ff>(" << std::fixed << std::setprecision(2) << scale * 100.0
               << "%)";
        return stream.str();
    }

    PanCommand ViewCommandPolicy::ParsePan(const CommandManager::CommandArgs& args, CommandInputSource inputSource)
    {
        PanCommand command;
        const std::string direction = args.GetArgValue("direction");

        if (direction == "up")
            command.direction = PanDirection::Up;
        else if (direction == "down")
            command.direction = PanDirection::Down;
        else if (direction == "left")
            command.direction = PanDirection::Left;
        else if (direction == "right")
            command.direction = PanDirection::Right;

        command.amount      = std::atof(args.GetArgValue("amount").c_str());
        command.inputSource = inputSource;
        return command;
    }

    double ViewCommandPolicy::ResolvePanOffsetAmount(const PanCommand& command, bool invertKeyboardPanning)
    {
        double amount = command.amount;
        switch (command.direction)
        {
            case PanDirection::Up:
            case PanDirection::Left:
                break;
            case PanDirection::Down:
            case PanDirection::Right:
                amount = -amount;
                break;
            case PanDirection::None:
                amount = 0.0;
                break;
        }
        if (command.inputSource == CommandInputSource::Keyboard && invertKeyboardPanning)
            amount = -amount;
        return amount;
    }

    bool ViewCommandPolicy::IsRepeatableKeyboardCommand(const std::string& commandGroup)
    {
        return commandGroup == "PanUp" || commandGroup == "PanDown" || commandGroup == "PanLeft" ||
               commandGroup == "PanRight" || commandGroup == "ZoomIn" || commandGroup == "ZoomOut" ||
               commandGroup == "IncreaseGamma" || commandGroup == "DecreaseGamma" ||
               commandGroup == "IncreaseExposure" || commandGroup == "Decrease Exposure" ||
               commandGroup == "IncreaseOffset" || commandGroup == "DecreaseOffset" ||
               commandGroup == "IncreaseSaturation" || commandGroup == "DecreaseSaturation" ||
               commandGroup == "ImageFilterNext" || commandGroup == "ImageFilterPrevious" ||
               commandGroup == "NextImageInFolder" || commandGroup == "PreviousImageInFolder" ||
               commandGroup == "NextSubImage" || commandGroup == "PreviousSubImage" ||
               commandGroup == "AnimationSpeedUp" || commandGroup == "AnimationSpeedDown";
    }

    std::vector<std::string> ViewCommandPolicy::ResolveKeyboardCommandBindings(std::vector<std::string> commandGroups,
                                                                                bool isAnimationFrame, bool repeat)
    {
        bool hasAnimationSpeed = false;
        bool hasSubImageNavigation = false;
        for (const auto& command : commandGroups)
        {
            const auto kind = ClassifyKeyboardCommandBinding(command);
            hasAnimationSpeed |= kind == KeyboardCommandBindingKind::AnimationSpeed;
            hasSubImageNavigation |= kind == KeyboardCommandBindingKind::SubImageNavigation;
        }
        std::erase_if(commandGroups, [&](const std::string& command)
                      { return !ShouldExecuteKeyboardCommandBinding(ClassifyKeyboardCommandBinding(command),
                                                                    hasAnimationSpeed, hasSubImageNavigation,
                                                                    isAnimationFrame) ||
                               (repeat && !IsRepeatableKeyboardCommand(command)); });
        return commandGroups;
    }

    LLUtils::native_string_type ViewCommandPolicy::FormatPanResult(const std::string& displayName, double amount)
    {
        LLUtils::native_stringstream stream;
        stream << "<textcolor=#00ff00>" << LLUtils::StringUtility::ToNativeString(displayName)
               << "<textcolor=#7672ff> (" << amount << " pixels)";
        return stream.str();
    }

    PlacementAction ViewCommandPolicy::ParsePlacement(const CommandManager::CommandArgs& args)
    {
        const std::string command = args.GetArgValue("cmd");

        if (command == "originalSize")
            return PlacementAction::OriginalSize;
        if (command == "fitToScreen")
            return PlacementAction::FitToScreen;
        if (command == "center")
            return PlacementAction::Center;

        return PlacementAction::None;
    }

    LLUtils::native_string_type ViewCommandPolicy::FormatPlacementResult(const std::string& displayName)
    {
        return LLUTILS_TEXT("<textcolor=#00ff00>") + LLUtils::StringUtility::ToNativeString(displayName);
    }

    NavigationCommand ViewCommandPolicy::ParseNavigation(const CommandManager::CommandArgs& args)
    {
        const std::string amount = args.GetArgValue("amount");
        return NavigationCommand{amount == "start" ? FolderFileList::IndexStart
                                 : amount == "end" ? FolderFileList::IndexEnd
                                                   : std::stoi(amount),
                                 args.GetArgValue("subimage") == "true"};
    }

    FolderFileList::index_type ViewCommandPolicy::NextSubImageIndex(FolderFileList::index_type selected,
                                                                    FolderFileList::index_type amount,
                                                                    FolderFileList::index_type count)
    {
        if (count <= 0)
            return 0;

        return LLUtils::Math::Modulu<FolderFileList::index_type>(selected + amount, count);
    }

    WindowSizeDecision ViewCommandPolicy::DecideWindowSize(const CommandManager::CommandArgs& args,
                                                           LLUtils::PointI32 currentWindowSize,
                                                           LLUtils::PointI32 currentPosition,
                                                           WindowWorkingArea workingArea)
    {
        const std::string sizeType = args.GetArgValue("size_type");
        if (sizeType == "fullscreen")
            return {WindowSizeMode::Fullscreen};
        if (sizeType == "multifullscreen")
            return {WindowSizeMode::MultiFullscreen};
        if (sizeType != "absolute" && sizeType != "relative")
            return {};

        const double width  = std::stod(args.GetArgValue("width"));
        const double height = std::stod(args.GetArgValue("height"));

        // Let the window system account for the containing monitor, DPI, and window decorations.
        if (sizeType == "relative" && width == 100.0 && height == 100.0)
            return {WindowSizeMode::Maximized};

        int32_t finalWidth  = 0;
        int32_t finalHeight = 0;

        if (sizeType == "absolute")
        {
            finalWidth  = static_cast<int32_t>(std::round(width));
            finalHeight = static_cast<int32_t>(std::round(height));
        }
        else
        {
            finalWidth  = static_cast<int32_t>(std::round(width * workingArea.Width() / 100.0));
            finalHeight = static_cast<int32_t>(std::round(height * workingArea.Height() / 100.0));
        }

        finalWidth  = std::min(workingArea.Width(), finalWidth);
        finalHeight = std::min(workingArea.Height(), finalHeight);

        const LLUtils::PointI32 windowNewSize{finalWidth, finalHeight};
        auto displacedPos = currentPosition - (windowNewSize - currentWindowSize) / 2;

        displacedPos.x = std::clamp<int32_t>(displacedPos.x, workingArea.left, workingArea.right - windowNewSize.x);
        displacedPos.y = std::clamp<int32_t>(displacedPos.y, workingArea.top, workingArea.bottom - windowNewSize.y);

        return {WindowSizeMode::Windowed, windowNewSize, displacedPos};
    }
}  // namespace OIV
