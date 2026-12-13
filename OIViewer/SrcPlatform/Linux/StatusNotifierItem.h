#pragma once

#include <LWS/Bitmap.hpp>
#include <LWS/Platform.hpp>
#include <TrayTypes.h>

#include <functional>
#include <memory>
#include <string>

namespace OIV
{
    class StatusNotifierItem final
    {
      public:

        using ActivateHandler     = std::function<void(std::string)>;
        using QuitHandler         = std::function<void()>;
        using MenuActionHandler   = std::function<void(TrayMenuAction)>;
        using AvailabilityHandler = std::function<void(bool)>;

        StatusNotifierItem(LWS::PlatformContext& platform, LWS::BitmapSharedPtr icon, ActivateHandler activateHandler,
                           QuitHandler quitHandler, MenuActionHandler menuActionHandler,
                           AvailabilityHandler availabilityHandler);
        ~StatusNotifierItem();

        StatusNotifierItem(const StatusNotifierItem&)            = delete;
        StatusNotifierItem& operator=(const StatusNotifierItem&) = delete;

        [[nodiscard]] bool IsAvailable() const;
        void UpdateViewState(const TrayViewState& state);

      private:

        class Impl;
        std::unique_ptr<Impl> fImpl;
    };
}  // namespace OIV
