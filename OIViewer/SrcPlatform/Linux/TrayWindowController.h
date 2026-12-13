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

        static void ToggleVisibility(LWS::Window& window, const std::string& activationToken)
        {
            if (!window.IsVisible() || window.GetShowState() == LWS::WindowShowState::Minimized)
            {
                // Map the viewer before asking the compositor to activate its surface.
                std::ignore = window.SetVisible(true);
                std::ignore = window.RequestShowState(LWS::WindowShowState::Restored);
                if (activationToken.empty())
                    std::ignore = window.RequestActivation();
                else
                    std::ignore = window.RequestActivation(activationToken);
            }
            else
            {
                std::ignore = window.SetVisible(false);
            }
        }
    };
}  // namespace OIV::Linux
