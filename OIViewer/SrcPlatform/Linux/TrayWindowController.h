#pragma once

#include <LWS/Window.hpp>

#include <string>
#include <utility>

namespace OIV::Linux
{
    class TrayWindowController final
    {
      public:

        template <typename RequestQuit>
        static bool Close(LWS::Window& window, bool closeToTray, bool trayAvailable, RequestQuit&& requestQuit)
        {
            if (closeToTray && trayAvailable && window.SetVisible(false) == LWS::Result::Success)
                return true;
            std::forward<RequestQuit>(requestQuit)();
            return false;
        }

        static bool ToggleVisibility(LWS::Window& window, const std::string& activationToken)
        {
            if (window.IsVisible() && window.GetRequestedShowState() != LWS::WindowShowState::Minimized)
            {
                std::ignore = window.SetVisible(false);
                return false;
            }
            if (window.SetVisible(true) != LWS::Result::Success)
                return false;
            // Clear our own minimize request before activation. Wayland cannot report
            // whether the compositor has applied it.
            if (window.GetRequestedShowState() == LWS::WindowShowState::Minimized)
                std::ignore = window.RequestShowState(LWS::WindowShowState::Restored);
            std::ignore = window.RequestActivation(activationToken);
            return true;
        }
    };
}  // namespace OIV::Linux
