#include <LLUtils/StringDefs.h>
#include <OIVAppCore/AppSettingsPolicy.h>

#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>

namespace
{
    // Share complete-number and finite-value checks across large-image and animation settings.
    // Callers retain their own range rules and leave existing settings unchanged on conversion failure.
    std::optional<double> ParseFiniteFloat(const LLUtils::native_string_type& value)
    {
        std::optional<double> result;
        try
        {
            size_t end          = 0;
            const double number = std::stod(value, &end);
            if (end == value.size() && std::isfinite(number))
                result = number;
        }
        catch (const std::invalid_argument&)
        {
        }
        catch (const std::out_of_range&)
        {
        }
        return result;
    }
}  // namespace

namespace OIV
{
    int64_t AppSettingsPolicy::ParseIntegral(const LLUtils::native_string_type& value)
    {
        return std::stoll(value);
    }

    double AppSettingsPolicy::ParseFloat(const LLUtils::native_string_type& value)
    {
        return std::stod(value);
    }

    bool AppSettingsPolicy::ParseBool(const LLUtils::native_string_type& value)
    {
        return value == LLUTILS_TEXT("true");
    }

    AppSettingsPolicy::Action AppSettingsPolicy::ParseAction(const LLUtils::native_string_type& key,
                                                             const LLUtils::native_string_type& value)
    {
        const bool isWorkFactor        = key == LLUTILS_TEXT("viewsettings/large_image/screenspaceworkfactorlog2");
        const bool isDelay             = key == LLUTILS_TEXT("viewsettings/large_image/screenspacedelayms");
        const bool isPixelBufferTarget = key ==
                                         LLUTILS_TEXT("viewsettings/large_image/screenspacepixelbuffertargetbytes");
        const bool isTexelThreshold = key == LLUTILS_TEXT("viewsettings/large_image/screenspacetexelthresholdpixels");
        if (isWorkFactor || isDelay || isPixelBufferTarget || isTexelThreshold ||
            key == LLUTILS_TEXT("viewsettings/large_image/screenspacezoomtolerance"))
        {
            Action action;
            if (isPixelBufferTarget)
            {
                // Parse bytes directly as an integer so large values keep their exact precision.
                try
                {
                    size_t end          = 0;
                    const int64_t bytes = std::stoll(value, &end);
                    if (end == value.size() && bytes > 0)
                        action = {ActionType::ScreenSpacePixelBufferTargetBytes, 0.0, bytes};
                }
                catch (const std::invalid_argument&)
                {
                }
                catch (const std::out_of_range&)
                {
                }
            }
            else if (const auto number = ParseFiniteFloat(value))
            {
                if (isDelay)
                {
                    // Zero disables the timer. Idle refinement requires positive whole milliseconds.
                    if (*number >= 1.0 && *number <= std::numeric_limits<uint32_t>::max() &&
                        std::trunc(*number) == *number)
                        action = {ActionType::ScreenSpaceDelayMs, 0.0, static_cast<int64_t>(*number)};
                }
                else
                {
                    // Convert log2 once at the configuration boundary. Each +1 doubles the work budget.
                    const double effective = isWorkFactor ? std::exp2(*number) : *number;
                    if (std::isfinite(effective) &&
                        ((isWorkFactor || isTexelThreshold) ? effective > 0.0 : effective >= 0.0))
                        action = {isWorkFactor       ? ActionType::ScreenSpaceWorkFactor
                                  : isTexelThreshold ? ActionType::ScreenSpaceTexelThresholdPixels
                                                     : ActionType::ScreenSpaceZoomTolerance,
                                  effective};
                }
            }
            return action;
        }

        if (key == LLUTILS_TEXT("viewsettings/maxzoom"))
            return {ActionType::MaxZoom, ParseFloat(value)};
        if (key == LLUTILS_TEXT("system/windowsmouseinputsource"))
        {
            if (value == LLUTILS_TEXT("true"))
                return {ActionType::InfinitePanning, 0.0, 0, true};
            if (value == LLUTILS_TEXT("false"))
                return {ActionType::InfinitePanning, 0.0, 0, false};
            return {};
        }
        if (key == LLUTILS_TEXT("system/loglevel"))
        {
            Action action{.type = ActionType::LogLevel};
            if (value == LLUTILS_TEXT("trace"))
                action.logLevel = LLUtils::LogLevel::Trace;
            else if (value == LLUTILS_TEXT("debug"))
                action.logLevel = LLUtils::LogLevel::Debug;
            else if (value == LLUTILS_TEXT("info"))
                action.logLevel = LLUtils::LogLevel::Info;
            else if (value == LLUTILS_TEXT("warning"))
                action.logLevel = LLUtils::LogLevel::Warning;
            else if (value == LLUTILS_TEXT("error"))
                action.logLevel = LLUtils::LogLevel::Error;
            else if (value == LLUTILS_TEXT("critical"))
                action.logLevel = LLUtils::LogLevel::Critical;
            else if (value == LLUTILS_TEXT("off"))
                action.logLevel = LLUtils::LogLevel::Off;
            else
                action.type = ActionType::None;
            return action;
        }
        if (key == LLUTILS_TEXT("viewsettings/imagemargins/x"))
            return {ActionType::ImageMarginX, ParseFloat(value)};
        if (key == LLUTILS_TEXT("viewsettings/imagemargins/y"))
            return {ActionType::ImageMarginY, ParseFloat(value)};
        if (key == LLUTILS_TEXT("viewsettings/minimagesize"))
            return {ActionType::MinImageSize, ParseFloat(value)};
        if (key == LLUTILS_TEXT("viewsettings/slideshowinterval"))
            return {ActionType::SlideshowInterval, 0.0, ParseIntegral(value)};
        if (key == LLUTILS_TEXT("viewsettings/quickbrowsedelay"))
            return {ActionType::QuickBrowseDelay, 0.0, ParseIntegral(value)};
        if (key == LLUTILS_TEXT("input/wheelzoomsensitivity"))
        {
            if (const auto percent = ParseFiniteFloat(value); percent && *percent >= 10.0 && *percent <= 400.0)
                return {ActionType::MouseWheelZoomSensitivity, *percent / 100.0};
            return {};
        }
        if (key == LLUTILS_TEXT("input/keyboardzoomsensitivity"))
        {
            if (const auto percent = ParseFiniteFloat(value); percent && *percent >= 10.0 && *percent <= 400.0)
                return {ActionType::KeyboardZoomSensitivity, *percent / 100.0};
            return {};
        }
        if (key == LLUTILS_TEXT("input/invertkeyboardpanning"))
            return {ActionType::InvertKeyboardPanning, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/thumbnailpadding"))
        {
            const auto count = ParseIntegral(value);
            return count >= 0 && count <= 32 ? Action{ActionType::ThumbnailPadding, 0.0, count} : Action{};
        }
        if (key == LLUTILS_TEXT("viewsettings/cachethumbnails"))
            return {ActionType::ThumbnailCache, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/thumbnailalphablending"))
            return {ActionType::ThumbnailAlphaBlending, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/thumbnailmaxwidth"))
        {
            const auto width = ParseIntegral(value);
            return width >= 32 && width <= 512 && width % 16 == 0 ? Action{ActionType::ThumbnailMaxWidth, 0.0, width}
                                                                  : Action{};
        }
        if (key == LLUTILS_TEXT("viewsettings/thumbnailminzoom"))
        {
            const auto percent = ParseIntegral(value);
            return percent >= 25 && percent <= 400 && percent % 5 == 0
                       ? Action{ActionType::ThumbnailMinZoom, 0.0, percent}
                       : Action{};
        }
        if (key == LLUTILS_TEXT("viewsettings/thumbnailmaxzoom"))
        {
            const auto percent = ParseIntegral(value);
            return percent >= 25 && percent <= 400 && percent % 5 == 0
                       ? Action{ActionType::ThumbnailMaxZoom, 0.0, percent}
                       : Action{};
        }
        if (key == LLUTILS_TEXT("viewsettings/thumbnailsmoothscroll"))
            return {ActionType::ThumbnailSmoothScroll, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/sidebarsmoothscroll"))
            return {ActionType::SidebarSmoothScroll, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/thumbnailshowwhenempty"))
            return {ActionType::ThumbnailShowWhenEmpty, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/thumbnailsnaptomain"))
            return {ActionType::ThumbnailSnapToMain, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("viewsettings/generateoffscreen"))
            return {ActionType::ThumbnailGenerateOffscreen, 0.0, 0, ParseBool(value)};
        if (key == LLUTILS_TEXT("animation/minframeintervalms") ||
            key == LLUTILS_TEXT("animation/slowframeintervalms") || key == LLUTILS_TEXT("animation/slowspeedpercent"))
        {
            // Accept integer and floating JSON spellings, but require whole milliseconds for intervals.
            Action action;
            if (const auto number = ParseFiniteFloat(value); number && *number > 0.0)
            {
                if (key == LLUTILS_TEXT("animation/slowspeedpercent"))
                {
                    if (*number <= 100.0)
                        action = {ActionType::AnimationSlowSpeedPercent, *number};
                }
                else if (*number <= SequencerPolicy::MaxTimerIntervalMs && std::trunc(*number) == *number)
                {
                    action = {key == LLUTILS_TEXT("animation/minframeintervalms")
                                  ? ActionType::AnimationMinFrameInterval
                                  : ActionType::AnimationSlowFrameInterval,
                              0.0, static_cast<int64_t>(*number)};
                }
            }
            return action;
        }
        const auto thumbwheelSetting = [&](ActionType type, double minimum, double maximum) -> Action
        {
            if (const auto number = ParseFiniteFloat(value); number && *number >= minimum && *number <= maximum)
                return {type, *number};
            return {};
        };
        if (key == LLUTILS_TEXT("resizedialog/thumbwheelstartspeed"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelStartSpeed, 0.1, 100);
        if (key == LLUTILS_TEXT("resizedialog/thumbwheelmaximumspeed"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelMaximumSpeed, 100, 32000);
        if (key == LLUTILS_TEXT("resizedialog/thumbwheelacceleration"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelAcceleration, 0.1, 2);
        if (key == LLUTILS_TEXT("resizedialog/thumbwheeldeadzone"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelDeadZone, 0, 25);
        if (key == LLUTILS_TEXT("resizedialog/thumbwheeldragsensitivity"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelDragSensitivity, 0.1, 4);
        if (key == LLUTILS_TEXT("resizedialog/thumbwheelfinemodemultiplier"))
            return thumbwheelSetting(ActionType::ResizeDialogThumbwheelFineModeMultiplier, 0.01, 1);
        if (key == LLUTILS_TEXT("autoscroll/deadzoneradius"))
            return {ActionType::AutoScrollDeadZoneRadius, 0.0, ParseIntegral(value)};
        if (key == LLUTILS_TEXT("autoscroll/speedfactorin"))
            return {ActionType::AutoScrollSpeedFactorIn, ParseFloat(value)};
        if (key == LLUTILS_TEXT("autoscroll/speedfactorout"))
            return {ActionType::AutoScrollSpeedFactorOut, ParseFloat(value)};
        if (key == LLUTILS_TEXT("autoscroll/speedfactorrange"))
            return {ActionType::AutoScrollSpeedFactorRange, 0.0, ParseIntegral(value)};
        if (key == LLUTILS_TEXT("autoscroll/maxspeed"))
            return {ActionType::AutoScrollMaxSpeed, 0.0, ParseIntegral(value)};

        if (key == LLUTILS_TEXT("filesystem/deletedfileremovalmode"))
        {
            const ParsedSetting<DeletedFileRemovalMode> mode = ParseDeletedFileRemovalMode(value);
            if (mode.valid)
            {
                Action action{ActionType::DeletedFileRemovalMode};
                action.deletedFileRemovalMode = mode.value;
                return action;
            }
            return {};
        }

        if (key == LLUTILS_TEXT("filesystem/modifiedfilereloadmode"))
        {
            const ParsedSetting<FileReloadMode> mode = ParseFileReloadMode(value);
            if (mode.valid)
            {
                Action action{ActionType::FileReloadMode};
                action.fileReloadMode = mode.value;
                return action;
            }
            return {};
        }

        if (key == LLUTILS_TEXT("system/reloadsettingsfileifchanged"))
            return {ActionType::ReloadSettingsFileIfChanged, 0.0, 0, ParseBool(value)};

        if (key == LLUTILS_TEXT("files/defaultsortmode"))
        {
            const ParsedSetting<FileSorter::SortType> sortType = ParseSortType(value);
            if (sortType.valid)
            {
                Action action{ActionType::DefaultSortMode};
                action.sortType = sortType.value;
                return action;
            }
            return {};
        }

        if (const ParsedSetting<FileSorter::SortType> sortDirectionTarget = ParseSortDirectionTarget(key);
            sortDirectionTarget.valid)
        {
            Action action{ActionType::SortDirection};
            action.sortType      = sortDirectionTarget.value;
            action.sortDirection = ParseSortDirection(value);
            return action;
        }

        if (const ParsedSetting<uint32_t> backgroundColorIndex = ParseBackgroundColorIndex(key);
            backgroundColorIndex.valid)
        {
            Action action{ActionType::BackgroundColor};
            action.backgroundColorIndex = backgroundColorIndex.value;
            action.textValue            = value;
            return action;
        }

        if (key == LLUTILS_TEXT("imagesettings/biggestsubimage"))
            return {ActionType::BiggestSubImageOnLoad, 0.0, 0, ParseBool(value)};

        return {};
    }

    bool AppSettingsPolicy::StageAnimationSetting(const Action& action, SequencerPolicy::Settings& settings)
    {
        auto candidate = settings;
        bool handled   = true;
        switch (action.type)
        {
            case ActionType::AnimationMinFrameInterval:
                candidate.minFrameIntervalMs = static_cast<uint32_t>(action.integralValue);
                break;
            case ActionType::AnimationSlowFrameInterval:
                candidate.slowFrameIntervalMs = static_cast<uint32_t>(action.integralValue);
                break;
            case ActionType::AnimationSlowSpeedPercent:
                candidate.slowSpeedPercent = action.floatValue;
                break;
            default:
                handled = false;
                break;
        }
        if (handled && candidate.IsValid())
            settings = candidate;
        return handled;
    }

    ParsedSetting<DeletedFileRemovalMode> AppSettingsPolicy::ParseDeletedFileRemovalMode(
        const LLUtils::native_string_type& value)
    {
        if (value == LLUTILS_TEXT("always"))
            return {true, DeletedFileRemovalMode::Always};
        if (value == LLUTILS_TEXT("externally"))
            return {true, DeletedFileRemovalMode::DeletedExternally};
        if (value == LLUTILS_TEXT("internally"))
            return {true, DeletedFileRemovalMode::DeletedInternally};
        if (value == LLUTILS_TEXT("none"))
            return {true, DeletedFileRemovalMode::None};

        return {};
    }

    ParsedSetting<FileReloadMode> AppSettingsPolicy::ParseFileReloadMode(const LLUtils::native_string_type& value)
    {
        if (value == LLUTILS_TEXT("none"))
            return {true, FileReloadMode::None};
        if (value == LLUTILS_TEXT("confirmation"))
            return {true, FileReloadMode::Confirmation};
        if (value == LLUTILS_TEXT("autoforeground"))
            return {true, FileReloadMode::AutoForeground};
        if (value == LLUTILS_TEXT("autobackground"))
            return {true, FileReloadMode::AutoBackground};

        return {};
    }

    ParsedSetting<FileSorter::SortType> AppSettingsPolicy::ParseSortType(const LLUtils::native_string_type& value)
    {
        if (value == LLUTILS_TEXT("name"))
            return {true, FileSorter::SortType::Name};
        if (value == LLUTILS_TEXT("date"))
            return {true, FileSorter::SortType::Date};
        if (value == LLUTILS_TEXT("extension"))
            return {true, FileSorter::SortType::Extension};

        return {};
    }

    FileSorter::SortDirection AppSettingsPolicy::ParseSortDirection(const LLUtils::native_string_type& value)
    {
        return value == LLUTILS_TEXT("ascending") ? FileSorter::SortDirection::Ascending
                                                  : FileSorter::SortDirection::Descending;
    }

    ParsedSetting<FileSorter::SortType> AppSettingsPolicy::ParseSortDirectionTarget(
        const LLUtils::native_string_type& key)
    {
        if (key == LLUTILS_TEXT("files/sortbynamedirection"))
            return {true, FileSorter::SortType::Name};
        if (key == LLUTILS_TEXT("files/sortbydatedirection"))
            return {true, FileSorter::SortType::Date};
        if (key == LLUTILS_TEXT("files/sortbyextensiondirection"))
            return {true, FileSorter::SortType::Extension};

        return {};
    }

    ParsedSetting<uint32_t> AppSettingsPolicy::ParseBackgroundColorIndex(const LLUtils::native_string_type& key)
    {
        if (key == LLUTILS_TEXT("displaysettings/backgroundcolor1"))
            return {true, 0};
        if (key == LLUTILS_TEXT("displaysettings/backgroundcolor2"))
            return {true, 1};

        return {};
    }
}  // namespace OIV
