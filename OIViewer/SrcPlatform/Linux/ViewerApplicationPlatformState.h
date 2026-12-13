#pragma once
#include "ViewerApplication.h"
#include "StatusNotifierItem.h"

namespace OIV
{
    struct ViewerApplication::NativeWindowState
    {
        std::unique_ptr<StatusNotifierItem> notificationItem;
        std::shared_ptr<int> trayLifetime;
    };
}  // namespace OIV
