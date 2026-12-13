#pragma once
#include "ViewerApplication.h"
#include "ContextMenu.h"
#include <LWS/NotificationIconGroup.hpp>

namespace OIV
{
    struct ViewerApplication::NativeWindowState
    {
        explicit NativeWindowState(LWS::PlatformContext& platform) : notificationIcons(platform) {}

        enum class TrayCommand
        {
            Quit
        };

        LWS::NotificationIconGroup notificationIcons;
        LWS::NotificationIconGroup::NotificationIconEvent::Subscription notificationSubscription;
        std::shared_ptr<ContextMenu<TrayCommand>> notificationMenu;
    };
}  // namespace OIV
