#pragma once

#include <LWS/Bitmap.hpp>
#include <LWS/Timer.hpp>
#include <LWSUI/TileView.hpp>
#include <LLUtils/Event.h>
#include <LLUtils/StringDefs.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace OIV
{
    class Viewer;

    class ThumbnailControl final : public LWSUI::TileView
    {
      public:

        enum class ResidencyIndicator
        {
            Hidden,
            Resident,
            Loading
        };

        using Viewport = LWSUI::TileViewViewport;

        ThumbnailControl();
        bool Focusable() const override { return true; }
        void SetFiles(std::vector<LLUtils::native_string_type> files);
        void SetThumbnail(size_t index, LWS::BitmapSharedPtr bitmap);
        void SetAlphaBlending(bool enabled);
        void ClearThumbnails();
        [[nodiscard]] bool HasThumbnail(size_t index) const { return index < fBitmaps.size() && fBitmaps[index]; }
        [[nodiscard]] const LWS::BitmapSharedPtr& Thumbnail(size_t index) const { return fBitmaps[index]; }
        void SetResidencyIndicator(size_t index, ResidencyIndicator indicator);
        void AdvanceLoadingAnimation();
        void SetActiveFile(const LLUtils::native_string_type& file, bool ensureVisible = true);
        void SetDisplayScale(float scale);
        void SetDisplayZoomRange(float minimum, float maximum);
        bool HandleNavigationKey(const LWSUI::Input& input);
        [[nodiscard]] const std::vector<LLUtils::native_string_type>& Files() const { return fFiles; }
        [[nodiscard]] float DisplayScale() const { return fDisplayScale; }
        LLUtils::Event<void(size_t)> SelectionChanged;
        LLUtils::Event<void(float)> DisplayScaleChanged;

      protected:

        void OnRender(LWSUI::Canvas& canvas) override;
        bool OnPreviewInput(const LWSUI::Input& input) override;
        bool OnInput(const LWSUI::Input& input) override;
        void OnAttach() override;
        void OnDetach() override;
        void RenderItem(LWSUI::Canvas& canvas, const LWSUI::TileViewItem& item) override;
        bool ItemHitTest(const LWSUI::TileViewItem& item, float x, float y) const override;
        bool BeginItemDrag(size_t index) override;

      private:

        friend class Viewer;

        using FileContextMenuProvider =
            std::function<std::vector<LWSUI::ContextMenuItem>(const LLUtils::native_string_type&)>;

        void SetFileContextMenuProvider(FileContextMenuProvider provider)
        {
            fFileContextMenuProvider = std::move(provider);
        }

        void SetPopOutMenuAction(std::string label, std::function<void()> action)
        {
            fPopOutMenuLabel  = std::move(label);
            fPopOutAction     = std::move(action);
        }

        LWSUI::ContextMenuItem CreatePopOutMenuItem();

        void DispatchProfileScrollBarInput(double value, bool begin, bool end);
        void DispatchProfileWheelInput(float steps);
        void ShowZoomOverlay();
        LWS::BitmapSharedPtr GetOpaqueBitmap(const LWS::BitmapSharedPtr& bitmap);
        [[nodiscard]] float ScaledItemWidth() const { return ItemWidth * fDisplayScale; }
        [[nodiscard]] float ScaledItemHeight() const { return ItemHeight * fDisplayScale; }
        [[nodiscard]] float ScaledGap() const { return Gap * fDisplayScale; }
        static constexpr float ItemWidth = 112, ItemHeight = 96, Gap = 6;
        struct OpaqueBitmapCacheEntry
        {
            LLUtils::Color background;
            LWS::BitmapSharedPtr bitmap;
        };
        std::vector<LLUtils::native_string_type> fFiles;
        FileContextMenuProvider fFileContextMenuProvider;
        std::string fPopOutMenuLabel = "Open thumbnails in a separate window";
        std::function<void()> fPopOutAction;
        std::vector<std::string> fDisplayNames;
        std::vector<LWS::BitmapSharedPtr> fBitmaps;
        std::vector<LWS::BitmapSharedPtr> fOpaqueBitmaps;
        std::map<LWS::BitmapSharedPtr, OpaqueBitmapCacheEntry, std::owner_less<LWS::BitmapSharedPtr>> fOpaqueBitmapCache;
        LWS::BitmapSharedPtr fCheckerboardBitmap;
        LLUtils::Color fCheckerboardLight{}, fCheckerboardDark{};
        std::vector<ResidencyIndicator> fResidencyIndicators;
        float fDisplayScale = 1.f, fMinimumDisplayScale = .5f, fMaximumDisplayScale = 2.f;
        float fLoadingPhase = 0;
        bool fAlphaBlending = true;
        bool fShowZoomOverlay{};
        std::string fZoomOverlayText;
        std::unique_ptr<LWS::Timer> fZoomOverlayTimer;
        LWSUI::Event<void(size_t)>::Connection fItemActivatedConnection;
    };
}  // namespace OIV
