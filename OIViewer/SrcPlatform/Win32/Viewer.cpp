#include "Viewer.h"

#include "FileWatcherWin32.h"
#include "Resource.h"
#include "StartupPlacement.h"
#include "ViewerPlatformState.h"

#include <LLUtils/Exception.h>
#include <LLUtils/PlatformUtility.h>
#include <OIVAppCore/ViewCommandPolicy.h>

#include <Windows.h>

#include <LWS/Win32/WindowExtensions.hpp>

#include <algorithm>
#include <cmath>

namespace OIV
{
    namespace Win32
    {
        std::optional<LWS::Point> ResolveMaximizedStartupPosition(const std::vector<LWS::MonitorDesc>& monitors,
                                                                  const SavedWindowPlacement& placement)
        {
            if (!placement.position || !std::isfinite(placement.positionScale) || placement.positionScale <= 0)
                return std::nullopt;
            const double x = placement.position->x * placement.positionScale;
            const double y = placement.position->y * placement.positionScale;
            const bool workAreaExists = std::ranges::any_of(monitors, [x, y](const auto& monitor)
            {
                const auto first = monitor.workRect.GetCorner(LLUtils::TopLeft);
                const auto last  = monitor.workRect.GetCorner(LLUtils::BottomRight);
                return x >= first.x && x < last.x && y >= first.y && y < last.y;
            });
            const auto primary = std::ranges::find_if(monitors, [](const auto& monitor) { return monitor.primary; });
            if (!workAreaExists || primary == monitors.end() || primary->contentScale.x < 1.0)
                return std::nullopt;
            // LWS interprets top-level creation coordinates at the system DPI.
            const auto scale = primary->contentScale.x;
            return LWS::Point{static_cast<int32_t>(std::round(x / scale)),
                              static_cast<int32_t>(std::round(y / scale))};
        }
    }  // namespace Win32

    void Viewer::PrepareStartupPlacement(LWS::WindowConfig& config)
    {
        config.position.reset();
        if (!fLayout.mainMaximized || config.parent)
            return;

        const auto monitors = fPlatform.GetMonitors(true);
        if (monitors)
            config.position = Win32::ResolveMaximizedStartupPosition(*monitors, fLayout.main);
        if (!config.position)
            config.showState = LWS::WindowShowState::Restored;
    }

    void Viewer::RestoreStartupPlacement()
    {
        if (fLayout.main.position)
            fHasRestoredMainPosition = RestoreWindowPlacement(fWindow.GetWindow(), {.position = fLayout.main.position},
                                                              fLayout.main.positionScale) == LWS::Result::Success;
    }

    LWS::WindowShowState Viewer::GetMainWindowShowState() const
    {
        const auto& window = fWindow.GetWindow();
        // WM_MOVE may arrive before WM_SIZE publishes the new LWS show state.
        if (const auto hwnd = LWS::Win32::GetHwnd(window))
        {
            if (IsIconic(*hwnd))
                return LWS::WindowShowState::Minimized;
            if (IsZoomed(*hwnd))
                return LWS::WindowShowState::Maximized;
        }
        return window.GetReportedShowState();
    }

    void Viewer::CaptureMaximizedMainWindowPlacement()
    {
        // LWS reports the normal position while maximized. Keep the restored client size.
        const auto placement       = CaptureWindowPlacement(fWindow.GetWindow(), fLayout.main.positionScale);
        fLayout.main.position      = placement.position;
        fLayout.main.positionScale = placement.positionScale;
    }

    std::unique_ptr<IFileWatcher> CreateViewerFileWatcher()
    {
        return std::make_unique<Win32::FileWatcherWin32>();
    }

    void Viewer::InitializePlatformState()
    {
        fRawInputState.reset(new RawInputState(*this));
    }

    void Viewer::RawInputStateDeleter::operator()(RawInputState* state) const noexcept
    {
        delete state;
    }

    void Viewer::InitializeRenderer(const RendererOptions& rendering)
    {
        const auto canvasHandle = LWS::Win32::GetHwnd(fWindow.GetCanvasWindow());
        if (!canvasHandle.has_value())
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to obtain the canvas window handle");
        auto created  = CreateRenderer({reinterpret_cast<LWS::Handle>(*canvasHandle), nullptr},
                                       fUserDirectories.GeneratedCache(), rendering);
        fRenderer     = std::move(created.renderer);
        fRendererType = created.type;
    }

    WindowSizeDecision Viewer::GetWindowSizeDecision(const CommandManager::CommandArgs& args) const
    {
        const auto& window = fWindow.GetWindow();
        const HWND handle  = *LWS::Win32::GetHwnd(window);
        RECT windowRect{};
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if (!GetWindowRect(handle, &windowRect) ||
            !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor))
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to obtain window sizing geometry");

        // LWS publishes native DPI before dispatching geometry changes and supplies legacy fallbacks.
        const auto dpi = LWS::Win32::GetDpi(window);
        if (!dpi)
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to obtain window DPI");
        const double scale   = *dpi / 96.0;
        const auto toLogical = [scale](LLUtils::PointI32 point)
        {
            return LLUtils::PointI32{static_cast<int32_t>(std::lround(point.x / scale)),
                                     static_cast<int32_t>(std::lround(point.y / scale))};
        };
        const auto topLeft     = toLogical({monitor.rcWork.left, monitor.rcWork.top});
        const auto bottomRight = toLogical({monitor.rcWork.right, monitor.rcWork.bottom});
        const auto position    = toLogical({windowRect.left, windowRect.top});
        const auto size        = window.GetClientAreaMetrics().logical;
        return ViewCommandPolicy::DecideWindowSize(args, {size.x, size.y}, position,
                                                   {topLeft.x, topLeft.y, bottomRight.x, bottomRight.y});
    }

}  // namespace OIV
