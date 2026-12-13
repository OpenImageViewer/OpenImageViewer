#include "ThumbnailControl.h"
#include <LWSUI/Canvas.hpp>
#include <LWSUI/UIHost.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <LLUtils/StringUtility.h>

namespace OIV
{
    namespace
    {
        LWS::BitmapSharedPtr MakeOpaqueBitmap(const LWS::BitmapSharedPtr& bitmap, LLUtils::Color background)
        {
            const auto pixels = bitmap->GetBuffer();
            const auto* data  = reinterpret_cast<const uint8_t*>(pixels.pixels.data());
            for (uint32_t y = 0; y < pixels.height; ++y)
                for (uint32_t x = 0; x < pixels.width; ++x)
                    if (data[static_cast<size_t>(y) * pixels.rowPitch + static_cast<size_t>(x) * 4 + 3] != 255)
                    {
                        background.A() = 255;
                        return bitmap->resize(static_cast<int>(pixels.width), static_cast<int>(pixels.height),
                                              background);
                    }
            return bitmap;
        }

        LWS::BitmapSharedPtr CreateCheckerboardBitmap(LLUtils::Color light, LLUtils::Color dark)
        {
            constexpr uint32_t width = 86, height = 62, tileSize = 6;
            std::array<std::byte, width * height * 4> pixels{};
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const auto& color = ((x / tileSize + y / tileSize) % 2) ? dark : light;
                    const auto alpha  = color.A();
                    auto* pixel       = pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
                    pixel[0]          = static_cast<std::byte>((static_cast<uint16_t>(color.B()) * alpha + 127) / 255);
                    pixel[1]          = static_cast<std::byte>((static_cast<uint16_t>(color.G()) * alpha + 127) / 255);
                    pixel[2]          = static_cast<std::byte>((static_cast<uint16_t>(color.R()) * alpha + 127) / 255);
                    pixel[3]          = static_cast<std::byte>(alpha);
                }
            return std::make_shared<LWS::Bitmap>(LWS::BitmapBuffer{
                .pixels   = pixels,
                .format   = LWS::BitmapPixelFormat::Bgra8Premultiplied,
                .rowOrder = LWS::BitmapRowOrder::TopDown,
                .width    = width,
                .height   = height,
                .rowPitch = width * 4,
            });
        }
    }  // namespace

    ThumbnailControl::ThumbnailControl()
    {
        SetTileMetrics({ItemWidth, ItemHeight}, Gap, 3);
        SetContextMenuProvider(
            [this](LWSUI::Control&, const LWSUI::ContextMenuRequest& request)
            {
                if (const auto index = ItemIndexAtPosition(request.x, request.y); index && *index < fFiles.size())
                {
                    if (fFileContextMenuProvider)
                    {
                        auto items = fFileContextMenuProvider(fFiles[*index]);
                        if (!items.empty())
                            items.push_back(LWSUI::ContextMenuItem::Separator());
                        items.push_back(LWSUI::ContextMenuItem{
                            .label = "Open thumbnails in a separate window",
                            .action = [this](LWSUI::Control&)
                            {
                                if (Host())
                                    Host()->Post(Handle(), [this](LWSUI::Control&) { PopOutRequested.Raise(); });
                            }});
                        return items;
                    }
                    return std::vector<LWSUI::ContextMenuItem>{};
                }
                return std::vector<LWSUI::ContextMenuItem>{LWSUI::ContextMenuItem{
                    .label = "Open thumbnails in a separate window",
                    .action = [this](LWSUI::Control&)
                    {
                        if (Host())
                            Host()->Post(Handle(), [this](LWSUI::Control&) { PopOutRequested.Raise(); });
                    }}};
            });
        fItemActivatedConnection = ItemActivated.Connect(
            [this](size_t index)
            {
                if (index < fFiles.size())
                    SelectionChanged.Raise(index);
            });
    }

    void ThumbnailControl::SetFiles(std::vector<LLUtils::native_string_type> files)
    {
        if (files == fFiles)
            return;
        fFiles = std::move(files);
        fDisplayNames.clear();
        fDisplayNames.reserve(fFiles.size());
        for (const auto& file : fFiles)
            fDisplayNames.push_back(
                LLUtils::StringUtility::ConvertString<std::string>(std::filesystem::path(file).filename().native()));
        fBitmaps.assign(fFiles.size(), {});
        fOpaqueBitmaps.assign(fFiles.size(), {});
        fOpaqueBitmapCache.clear();
        fResidencyIndicators.assign(fFiles.size(), ResidencyIndicator::Hidden);
        SetItemCount(fFiles.size(), true);
    }

    void ThumbnailControl::SetThumbnail(size_t index, LWS::BitmapSharedPtr bitmap)
    {
        if (index < fBitmaps.size() && fBitmaps[index] != bitmap)
        {
            const auto previous   = fBitmaps[index];
            fBitmaps[index]       = std::move(bitmap);
            fOpaqueBitmaps[index] = !fAlphaBlending && fBitmaps[index] ? GetOpaqueBitmap(fBitmaps[index])
                                                                       : LWS::BitmapSharedPtr{};
            // The last-reference scan can only remove cache entries when the opaque cache has entries.
            if (!fOpaqueBitmapCache.empty() && previous && std::ranges::find(fBitmaps, previous) == fBitmaps.end())
                fOpaqueBitmapCache.erase(previous);
            Invalidate();
        }
    }

    void ThumbnailControl::SetAlphaBlending(bool enabled)
    {
        if (fAlphaBlending == enabled)
            return;
        fAlphaBlending = enabled;
        fOpaqueBitmaps.assign(fBitmaps.size(), {});
        if (!enabled)
        {
            for (size_t i = 0; i < fBitmaps.size(); ++i)
                if (fBitmaps[i])
                    fOpaqueBitmaps[i] = GetOpaqueBitmap(fBitmaps[i]);
        }
        else
            fOpaqueBitmapCache.clear();
        Invalidate();
    }

    void ThumbnailControl::ClearThumbnails()
    {
        std::ranges::fill(fBitmaps, LWS::BitmapSharedPtr{});
        std::ranges::fill(fOpaqueBitmaps, LWS::BitmapSharedPtr{});
        fOpaqueBitmapCache.clear();
        std::ranges::fill(fResidencyIndicators, ResidencyIndicator::Hidden);
        Invalidate();
    }

    void ThumbnailControl::SetResidencyIndicator(size_t index, ResidencyIndicator indicator)
    {
        if (index < fResidencyIndicators.size() && fResidencyIndicators[index] != indicator)
        {
            fResidencyIndicators[index] = indicator;
            Invalidate();
        }
    }

    LWS::BitmapSharedPtr ThumbnailControl::GetOpaqueBitmap(const LWS::BitmapSharedPtr& bitmap)
    {
        const auto background = Style().surface;
        const auto found      = fOpaqueBitmapCache.find(bitmap);
        if (found != fOpaqueBitmapCache.end() && found->second.background == background)
            return found->second.bitmap;
        auto opaque = MakeOpaqueBitmap(bitmap, background);
        fOpaqueBitmapCache.insert_or_assign(bitmap, OpaqueBitmapCacheEntry{background, opaque});
        return opaque;
    }

    void ThumbnailControl::AdvanceLoadingAnimation()
    {
        const auto viewport = GetViewport();
        const auto visible  = std::span{fResidencyIndicators}.subspan(viewport.first, viewport.last - viewport.first);
        if (std::ranges::find(visible, ResidencyIndicator::Loading) != visible.end())
        {
            fLoadingPhase = std::fmod(fLoadingPhase + .25f, 1.f);
            Invalidate();
        }
    }

    void ThumbnailControl::SetDisplayScale(float scale)
    {
        const auto clamped = std::clamp(scale, fMinimumDisplayScale, fMaximumDisplayScale);
        if (fDisplayScale == clamped)
            return;
        fDisplayScale = clamped;
        SetTileMetrics({ScaledItemWidth(), ScaledItemHeight()}, ScaledGap(), 3 * fDisplayScale);
        DisplayScaleChanged.Raise(fDisplayScale);
    }

    void ThumbnailControl::ShowZoomOverlay()
    {
        if (fZoomOverlayTimer)
        {
            fZoomOverlayText = std::to_string(static_cast<unsigned>(std::lround(fDisplayScale * 100))) + "%";
            fShowZoomOverlay = true;
            fZoomOverlayTimer->SetInterval(900);
            Invalidate();
        }
    }

    void ThumbnailControl::SetDisplayZoomRange(float minimum, float maximum)
    {
        fMinimumDisplayScale = std::clamp(minimum, .25f, 4.f);
        fMaximumDisplayScale = std::clamp(maximum, fMinimumDisplayScale, 4.f);
        SetDisplayScale(fDisplayScale);
    }

    void ThumbnailControl::OnAttach()
    {
        if (!Host())
            return;
        fZoomOverlayTimer = std::make_unique<LWS::Timer>(Host()->Window().GetPlatformContext());
        if (fZoomOverlayTimer->SetTargetWindow(&Host()->Window()) == LWS::Result::Success)
            fZoomOverlayTimer->SetCallback(
                [this]
                {
                    fShowZoomOverlay = false;
                    Invalidate();
                    fZoomOverlayTimer->SetInterval(0);
                });
        else
            fZoomOverlayTimer.reset();
    }

    void ThumbnailControl::OnDetach()
    {
        if (!fZoomOverlayTimer)
            return;
        fZoomOverlayTimer->SetInterval(0);
        std::ignore = fZoomOverlayTimer->SetTargetWindow(nullptr);
        fZoomOverlayTimer.reset();
    }

    bool ThumbnailControl::BeginItemDrag(size_t index)
    {
        if (index >= fFiles.size() || !HasThumbnail(index) || !Host())
            return false;
        const auto image         = fBitmaps[index]->GetBuffer();
        constexpr int32_t margin = 8, labelHeight = 28;
        const int32_t width  = static_cast<int32_t>(image.width) + 2 * margin;
        const int32_t height = static_cast<int32_t>(image.height) + 2 * margin + labelHeight;
        LWSUI::Canvas preview;
        preview.Begin(width, height);
        preview.Fill(0, 0, static_cast<float>(width), static_cast<float>(height), Style().surface);
        preview.Image(image, static_cast<float>(margin), static_cast<float>(margin), static_cast<float>(image.width),
                      static_cast<float>(image.height));
        // SetFiles already computed this UTF-8 basename for tile labels; reuse it instead of converting the path again.
        auto font = Font();
        font.size = 12;
        preview.CenteredText(fDisplayNames[index], static_cast<float>(margin), static_cast<float>(image.height + margin),
                             static_cast<float>(width - 2 * margin), static_cast<float>(labelHeight),
                             Style().foreground, font);
        const auto buffer = preview.End();
        const auto result = Host()->Window().BeginFileDrag(std::filesystem::path(fFiles[index]), &buffer,
                                                           {margin + static_cast<int32_t>(image.width / 2),
                                                            margin + static_cast<int32_t>(image.height / 2)});
        return result == LWS::Result::Success;
    }

    void ThumbnailControl::SetActiveFile(const LLUtils::native_string_type& file, bool ensureVisible)
    {
        const auto found = std::ranges::find(fFiles, file);
        if (found != fFiles.end())
            SetSelectedIndex(static_cast<size_t>(found - fFiles.begin()), ensureVisible);
    }

    void ThumbnailControl::OnRender(LWSUI::Canvas& canvas)
    {
        LWSUI::TileView::OnRender(canvas);
        if (!fShowZoomOverlay)
            return;
        const auto bounds            = Bounds();
        constexpr float overlayWidth = 64, overlayHeight = 28;
        const float overlayX = bounds.x + bounds.width - overlayWidth - 10;
        const float overlayY = bounds.y + 10;
        canvas.FillRoundedRect(overlayX, overlayY, overlayWidth, overlayHeight, 5, Style().surface);
        canvas.StrokeRoundedRect(overlayX, overlayY, overlayWidth, overlayHeight, 5, 1, Style().accent);
        auto font = Font();
        font.size = 12;
        canvas.CenteredText(fZoomOverlayText, overlayX, overlayY, overlayWidth, overlayHeight,
                            Style().selectionForeground, font);
    }

    void ThumbnailControl::RenderItem(LWSUI::Canvas& canvas, const LWSUI::TileViewItem& item)
    {
        const auto x = item.bounds.x, y = item.bounds.y;
        const auto scale = fDisplayScale;
        const auto width = item.bounds.width, height = item.bounds.height;
        const auto tileColor = item.selected  ? Style().selectedRow
                               : item.hovered ? Style().hoveredRow
                                              : Style().surface;
        canvas.FillRoundedRect(x, y, width - Gap * scale, height - 6 * scale, 5 * scale, tileColor);
        if (item.selected)
            canvas.StrokeRoundedRect(x, y, width - Gap * scale, height - 6 * scale, 5 * scale, scale, Style().accent);
        else if (item.hovered)
            canvas.StrokeRoundedRect(x, y, width - Gap * scale, height - 6 * scale, 5 * scale,
                                     std::max(2.f, 2.f * scale), Style().accent);
        const auto indicator = fResidencyIndicators[item.index];
        if (indicator != ResidencyIndicator::Hidden)
        {
            const float barX = x + 3 * scale, barY = y + 2 * scale;
            const float barWidth = width - Gap * scale - 6 * scale, barHeight = 2 * scale;
            if (indicator == ResidencyIndicator::Resident)
                canvas.Fill(barX, barY, barWidth, barHeight, Style().accent);
            else
            {
                const float segmentWidth = barWidth * .28f;
                canvas.Fill(barX, barY, barWidth, barHeight, Style().line);
                canvas.Fill(barX + fLoadingPhase * (barWidth - segmentWidth), barY, segmentWidth, barHeight,
                            Style().accent);
            }
        }
        const float previewWidth = 86 * scale, previewHeight = 62 * scale;
        const float previewLeft = x + (width - Gap * scale - previewWidth) / 2;
        if (fAlphaBlending)
        {
            const auto light = Style().surface, dark = Style().line;
            if (!fCheckerboardBitmap || light != fCheckerboardLight || dark != fCheckerboardDark)
            {
                fCheckerboardBitmap = CreateCheckerboardBitmap(light, dark);
                fCheckerboardLight  = light;
                fCheckerboardDark   = dark;
            }
            canvas.Image(fCheckerboardBitmap, previewLeft, y + 5 * scale, previewWidth, previewHeight);
        }
        if (item.index < fBitmaps.size() && fBitmaps[item.index])
        {
            const auto& thumbnail  = fAlphaBlending ? fBitmaps[item.index] : fOpaqueBitmaps[item.index];
            const auto bitmap      = thumbnail->GetBuffer();
            const float imageScale = std::min({scale, 92 * scale / bitmap.width, previewHeight / bitmap.height});
            const float w = bitmap.width * imageScale, h = bitmap.height * imageScale;
            const float left = x + (width - Gap * scale - w) / 2, top = y + 5 * scale + (previewHeight - h) / 2;
            canvas.Image(thumbnail, left, top, w, h);
        }
        auto font = Font();
        font.size = 10 * scale;
        canvas.CenteredText(fDisplayNames[item.index], x + 2 * scale, y + 68 * scale, width - Gap * scale - 4 * scale,
                            20 * scale, item.selected ? Style().selectionForeground : Style().muted, font);
    }

    bool ThumbnailControl::ItemHitTest(const LWSUI::TileViewItem& item, float x, float y) const
    {
        const auto localX = x - item.bounds.x, localY = y - item.bounds.y;
        return localX >= 0 && localX < item.bounds.width - Gap * fDisplayScale && localY >= 0 &&
               localY < item.bounds.height - 6 * fDisplayScale;
    }

    bool ThumbnailControl::OnInput(const LWSUI::Input& input)
    {
        if (input.kind == LWSUI::InputKind::Wheel && input.control && input.wheel != 0)
        {
            SetDisplayScale(fDisplayScale + (input.wheel > 0 ? .1f : -.1f));
            ShowZoomOverlay();
            return true;
        }
        if (input.kind == LWSUI::InputKind::Wheel && input.wheel != 0 && ItemCount() != 0 &&
            ((input.shift && !input.control) || (!ScrollBarControl().Visible() && !input.control && !input.alt)))
        {
            const auto previous = SelectedIndex();
            const auto current  = previous < ItemCount() ? previous : GetViewport().first;
            const auto next     = previous >= ItemCount()
                                      ? std::min(current + (input.wheel < 0 ? size_t{1} : size_t{0}), ItemCount() - 1)
                                  : input.wheel > 0 ? (current > 0 ? current - 1 : 0)
                                                    : std::min(current + 1, ItemCount() - 1);
            SetSelectedIndex(next);
            if (next != previous)
                ItemActivated.Raise(next);
            return true;
        }
        return LWSUI::TileView::OnInput(input);
    }

    bool ThumbnailControl::OnPreviewInput(const LWSUI::Input& input)
    {
        const bool rowNavigation = !IsSingleRow() && (input.key == LWS::KeyCode::Up || input.key == LWS::KeyCode::Down);
        const bool pageNavigation    = input.key == LWS::KeyCode::PageUp || input.key == LWS::KeyCode::PageDown;
        const bool thumbnailZoom     = input.kind == LWSUI::InputKind::KeyDown && input.control &&
                                       ((input.key == LWS::KeyCode::Equals && input.shift) ||
                                        input.key == LWS::KeyCode::NumpadAdd || input.key == LWS::KeyCode::Minus ||
                                        input.key == LWS::KeyCode::NumpadSubtract);
        const bool navKey            = rowNavigation || pageNavigation ||
                                       (input.key == LWS::KeyCode::Left || input.key == LWS::KeyCode::Right);
        const bool dedicatedHostRoot = Host() && Host()->Root() == this;
        if (input.kind == LWSUI::InputKind::KeyDown && (navKey || thumbnailZoom) && Host() &&
            (dedicatedHostRoot || Host()->HasFocusWithin(*this)) && HandleNavigationKey(input))
            return true;
        return LWSUI::TileView::OnPreviewInput(input);
    }

    bool ThumbnailControl::HandleNavigationKey(const LWSUI::Input& input)
    {
        if (input.kind == LWSUI::InputKind::KeyDown && input.control &&
            ((input.key == LWS::KeyCode::Equals && input.shift) || input.key == LWS::KeyCode::NumpadAdd ||
             input.key == LWS::KeyCode::Minus || input.key == LWS::KeyCode::NumpadSubtract))
        {
            const bool zoomIn = input.key == LWS::KeyCode::Equals || input.key == LWS::KeyCode::NumpadAdd;
            SetDisplayScale(fDisplayScale + (zoomIn ? .1f : -.1f));
            ShowZoomOverlay();
            return true;
        }
        return LWSUI::TileView::HandleNavigationKey(input);
    }

    void ThumbnailControl::DispatchProfileScrollBarInput(double value, bool begin, bool end)
    {
        if (IsSingleRow() || Files().empty() || !std::isfinite(value))
            return;
        auto& bar         = ScrollBarControl();
        const auto bounds = bar.Bounds();
        if (bounds.height <= 1 || bounds.width <= 0)
            return;
        const double rowPitch  = ScaledItemHeight() + ScaledGap();
        const double totalRows = std::ceil(double(Files().size()) / ColumnCount());
        const double page = totalRows == 0 ? 1.0 : std::min(1.0, double(ViewportHeight()) / (rowPitch * totalRows));
        const float thumbLength = std::min(bounds.height,
                                           std::max(std::min(bar.Style().scrollbarMinThumb, bounds.height / 2),
                                                    bounds.height * static_cast<float>(page)));
        const float centerX     = bounds.x + bounds.width / 2;
        const auto thumbCenter  = [&](double normalized)
        { return bounds.y + static_cast<float>(normalized) * (bounds.height - thumbLength) + thumbLength / 2; };
        if (begin)
            bar.Dispatch({.kind = LWSUI::InputKind::Down, .x = centerX, .y = thumbCenter(bar.Value())});
        bar.Dispatch({.kind = LWSUI::InputKind::Move, .x = centerX, .y = thumbCenter(std::clamp(value, 0.0, 1.0))});
        if (end)
            bar.Dispatch({.kind = LWSUI::InputKind::Up, .x = centerX, .y = thumbCenter(std::clamp(value, 0.0, 1.0))});
    }

    void ThumbnailControl::DispatchProfileWheelInput(float steps)
    {
        Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = steps});
    }
}  // namespace OIV
