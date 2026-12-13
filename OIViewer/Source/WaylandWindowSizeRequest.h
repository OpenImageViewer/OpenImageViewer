#pragma once

#include <LWS/Window.hpp>
#include <optional>

namespace OIV
{
    // A restored Wayland configure can arrive with the compositor's previous size after a client size request.
    // Keep that request until the window is restored, then return one corrective size request if needed.
    class WaylandWindowSizeRequest final
    {
      public:

        void Set(LWS::LogicalSize size) { fRequestedSize = size; }
        void Reset() { fRequestedSize.reset(); }
        bool IsPending() const { return fRequestedSize.has_value(); }

        std::optional<LWS::LogicalSize> OnClientAreaSizeChanged(LWS::WindowMode mode,
                                                                 LWS::WindowShowState showState,
                                                                 LWS::LogicalSize configuredSize)
        {
            if (!fRequestedSize || mode != LWS::WindowMode::Windowed ||
                showState != LWS::WindowShowState::Restored)
                return std::nullopt;

            const LWS::LogicalSize requested = *fRequestedSize;
            fRequestedSize.reset();
            if (configuredSize.x != requested.x || configuredSize.y != requested.y)
                return requested;
            return std::nullopt;
        }

      private:

        std::optional<LWS::LogicalSize> fRequestedSize;
    };
}  // namespace OIV
