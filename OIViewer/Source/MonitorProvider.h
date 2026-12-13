#pragma once

#include <LLUtils/Event.h>

#include <LWS/Platform.hpp>

namespace OIV
{
    // Polls the window's current monitor when viewer operations need refreshed metrics.
    class MonitorProvider
    {
      public:

        using ChangeEvent = LLUtils::Event<void(const LWS::MonitorDesc&)>;
        ChangeEvent Changed;
        void UpdateFromWindow(LWS::Window& window);

      private:

        LWS::MonitorDesc fMonitorDesc{};
    };
}  // namespace OIV
