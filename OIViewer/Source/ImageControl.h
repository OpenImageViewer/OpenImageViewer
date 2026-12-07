#pragma once
#include "ImageList.h"
#include <LLUtils/Event.h>
#include <LWSUI/Containers.hpp>
#include <LWSUI/Primitives.hpp>

namespace OIV
{
    // Virtualized sidebar rows share the main window's UI host and input routing.
    class ImageControl final : public LWSUI::Panel
    {
      public:

        ImageControl();
        bool Focusable() const override { return true; }
        ImageList& GetImageList();
        void SetSmoothScroll(bool enabled);
        void RefreshScrollInfo();
        LLUtils::Event<void(double, bool&)> AltWheel;

      protected:

        LWSUI::Size OnMeasure(LWSUI::Size available) override { return available; }
        void OnArrange() override;
        void OnRender(LWSUI::Canvas& canvas) override;
        bool OnPreviewInput(const LWSUI::Input& input) override;
        bool OnInput(const LWSUI::Input& input) override;

      private:

        bool HandleSelectionKey(const LWSUI::Input& input);
        ImageList fImageList;
        bool fSmoothScroll = true;
        LWSUI::ScrollBar* fScrollBar{};
        ImageList::ChangedEvent::Subscription fImageListSubscription;
        LWSUI::ConnectionSet fConnections;
    };
}  // namespace OIV
