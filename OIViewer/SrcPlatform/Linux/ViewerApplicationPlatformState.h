#pragma once
#include "ViewerApplication.h"
#include "StatusNotifierItem.h"

namespace OIV
{
    struct ViewerApplication::NativeWindowState
    {
        std::unique_ptr<StatusNotifierItem> notificationItem;
    };
}  // namespace OIV
