#include "ImageBitmap.h"
#include "MainWindow.h"

#include <ImageLoader.h>
#include <LWS/Platform.hpp>
#include <LWSUI/UIHost.hpp>
#include <LWSUI/Primitives.hpp>
#include <LWSUI/Containers.hpp>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <Windows.h>
    #include <LWS/Win32/WindowExtensions.hpp>
#endif
#include <LLUtils/StringUtility.h>
#include <ImageUtil/ImageUtil.h>
#include <LLUtils/PlatformUtility.h>

#include <cmath>
#include <cctype>
#include <exception>
#include <filesystem>
#include <algorithm>
#include <utility>

namespace OIV
{
    namespace
    {
        constexpr float SidebarMaximumWidth = 260;
        constexpr float SidebarDividerWidth = 5;
        constexpr float DefaultThumbnailPanelHeight = 240;

#ifdef LWS_HAS_WIN32_BACKEND
        // First-show workaround: temporarily layer and hide the HWND until its custom LWS chrome is painted;
        // SetVisible restores its opacity and original extended style immediately afterward.
        bool SetLayeredOpacity(HWND window, BYTE opacity)
        {
            return SetLayeredWindowAttributes(window, 0, opacity, LWA_ALPHA) != FALSE;
        }

        bool SetWindowExtendedStyle(HWND window, LONG_PTR style)
        {
            SetLastError(ERROR_SUCCESS);
            if (SetWindowLongPtrW(window, GWL_EXSTYLE, style) == 0 && GetLastError() != ERROR_SUCCESS)
                return false;
            return SetWindowPos(window, nullptr, 0, 0, 0, 0,
                                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
        }

        bool PrepareLayeredFirstShow(HWND window, LONG_PTR& originalStyle)
        {
            SetLastError(ERROR_SUCCESS);
            originalStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
            if (originalStyle == 0 && GetLastError() != ERROR_SUCCESS)
                return false;
            const bool addedLayeredStyle = (originalStyle & WS_EX_LAYERED) == 0;
            if (addedLayeredStyle && !SetWindowExtendedStyle(window, originalStyle | WS_EX_LAYERED))
            {
                std::ignore = SetWindowExtendedStyle(window, originalStyle);
                return false;
            }
            if (SetLayeredOpacity(window, 0))
                return true;
            if (addedLayeredStyle)
                std::ignore = SetWindowExtendedStyle(window, originalStyle);
            return false;
        }
#endif

        // Reserve UI layout space for the native renderer without intercepting image input.
        class CanvasSlot final : public LWSUI::Control
        {
          public:

            explicit CanvasSlot(LWS::Window& window) : fWindow(window) { hitTestVisible = false; }

          protected:

            void OnArrange() override
            {
                if (!Parent()->Visible())
                    return;
                const auto b = Bounds();
                std::ignore  = fWindow.RequestPlacement(
                    {.position   = LWS::Point{int32_t(std::lround(b.x)), int32_t(std::lround(b.y))},
                     .clientSize = LWS::LogicalSize{std::max(1, int32_t(std::lround(b.width))),
                                                    std::max(1, int32_t(std::lround(b.height)))}});
            }

          private:

            LWS::Window& fWindow;
        };
    }  // namespace

    LWS::Result MainWindow::Create(const LWS::WindowConfig& config)
    {
        SetApplicationIcon();
        const bool showAfterCreate = config.visible;
        auto hiddenConfig          = config;
        hiddenConfig.visible       = false;
        const LWS::Result result   = fWindow.Create(hiddenConfig);
        if (result != LWS::Result::Success)
            return result;

        const LWS::Result chromeResult = OnCreate();
        if (chromeResult != LWS::Result::Success)
            return chromeResult;
        return showAfterCreate ? SetVisible(true) : LWS::Result::Success;
    }

    LWS::Result MainWindow::SetVisible(bool visible)
    {
        const bool showing     = visible && !fWindow.IsVisible();
        const bool initialShow = showing && !fHasBeenShown;
#ifdef LWS_HAS_WIN32_BACKEND
        HWND handle                    = nullptr;
        LONG_PTR originalExtendedStyle = 0;
        bool layeredFirstShow          = false;
        if (initialShow)
            if (const auto nativeHandle = LWS::Win32::GetHwnd(fWindow); nativeHandle)
                handle = *nativeHandle;
        if (handle != nullptr)
            layeredFirstShow = PrepareLayeredFirstShow(handle, originalExtendedStyle);
#endif
        // TODO: This opacity sequence is a workaround to present the entire window in one frame; research a better
        // way to synchronize its initial presentation. LWS draws the caption and menu into the client surface, so
        // temporarily keep the first HWND presentation transparent until that surface is painted.
        if (showing && fChromeHost)
            fChromeHost->RenderFrameWhileHidden();
        const LWS::Result result = fWindow.SetVisible(visible);
        if (result == LWS::Result::Success && showing && fChromeHost)
            fChromeHost->Update();
        if (result == LWS::Result::Success && showing && fThumbnailHost)
            fThumbnailHost->Update();
#ifdef LWS_HAS_WIN32_BACKEND
        if (initialShow && handle != nullptr)
        {
            if (result == LWS::Result::Success)
                UpdateWindow(handle);
            if (layeredFirstShow)
            {
                std::ignore = SetLayeredOpacity(handle, 255);
                if ((originalExtendedStyle & WS_EX_LAYERED) == 0)
                {
                    SetWindowExtendedStyle(handle, originalExtendedStyle);
                    std::ignore = RedrawWindow(handle, nullptr, nullptr,
                                               RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
                }
            }
        }
#endif
        if (result == LWS::Result::Success && initialShow)
            fHasBeenShown = true;
        return result;
    }

    void MainWindow::FitToParent()
    {
        if (auto* parent = fWindow.GetParent(); parent != nullptr && parent->IsCreated())
        {
            auto size   = parent->GetClientAreaMetrics().logical;
            size.x      = std::max(size.x, 1);
            size.y      = std::max(size.y, 1);
            std::ignore = fWindow.RequestPlacement({.position = LWS::Point{0, 0}, .clientSize = size});
        }
    }

    void MainWindow::SetCursorType(CursorType type)
    {
        if (type == fCurrentCursorType || type < CursorType::SystemDefault || type >= CursorType::Count)
            return;

        if (type != CursorType::SystemDefault && type <= CursorType::SizeAll && !fCursorsInitialized)
            InitializeCursors();

        fCurrentCursorType = type;
        const auto cursor  = type == CursorType::SystemDefault ? LWS::Cursor::FromShape(LWS::CursorShape::Arrow)
                                                               : fCursors[static_cast<size_t>(type) - 1];
        std::ignore        = fWindow.SetMouseCursor(cursor);
        std::ignore        = fCanvasWindow.SetMouseCursor(cursor);
        if (fThumbnailWindow.IsCreated())
            std::ignore = fThumbnailWindow.SetMouseCursor(cursor);
    }

    void MainWindow::InitializeCursors()
    {
        // Load once on first use so ordinary startup does not decode auto-scroll artwork.
        // These bundled cursors all have centered hotspots. Keep the system shape if loading fails.
        constexpr std::array names{"ArrowC.cur", "ArrowE.cur",  "ArrowNE.cur", "ArrowN.cur", "ArrowNW.cur",
                                   "ArrowW.cur", "ArrowSW.cur", "ArrowS.cur",  "ArrowSE.cur"};
        const auto folder = fResources / "Cursors";
        IMCodec::ImageLoader loader;
        for (size_t index = 0; index < names.size(); ++index)
        {
            try
            {
                IMCodec::ImageSharedPtr image;
                if (loader.Decode((folder / names[index]).native(), IMCodec::ImageLoadFlags::None, {},
                                  IMCodec::PluginTraverseMode::AnyFileType, image) == IMCodec::ImageResult::Success &&
                    image)
                {
                    image = IMUtil::ImageUtil::ConvertImageWithNormalization(image, IMCodec::TexelFormat::I_B8_G8_R8_A8,
                                                                             false);
                    if (image != nullptr)
                    {
                        const auto bitmap = MakeBgraBitmapView(*image);
                        // CUR files embed a hotspot, but we currently assume the cursor's center.
                        // This matches the bundled assets. A cross-platform loader should preserve the
                        // embedded hotspot alongside the decoded bitmap and pass it to LWS explicitly.
                        if (auto cursor = LWS::Cursor::FromBitmap(bitmap, {static_cast<int32_t>(bitmap.width / 2),
                                                                           static_cast<int32_t>(bitmap.height / 2)}))
                        {
                            fCursors[index] = *cursor;
                            if (index == 0)
                                fCursors[static_cast<size_t>(CursorType::SizeAll) - 1] = *cursor;
                        }
                    }
                }
            }
            catch (const std::exception&)
            {
                // Cursor artwork is optional. Leave this entry on its system fallback.
            }
        }
        fCursorsInitialized = true;
    }

    LWS::Result MainWindow::OnCreate()
    {
        // The canvas owns image gestures. Passing its mouse hits through to the chrome host
        // lets the UI's context-menu handling consume right-button presses before panning starts.
        const LWS::WindowConfig canvasConfig{
            .parent   = &fWindow,
            .position = LWS::Point{0, 0},
        };
        const LWS::Result result = fCanvasWindow.Create(canvasConfig);
        if (result != LWS::Result::Success)
        {
            std::ignore = fWindow.Destroy();
            return result;
        }
#ifdef LWS_HAS_WIN32_BACKEND
        if (fThumbnailWindow.Create({.parent = &fWindow, .position = LWS::Point{0, 0},
                                     .clientSize = LWS::LogicalSize{1, 1}, .visible = false}) ==
            LWS::Result::Success)
        {
            // The strip has a separate native child window and UI host. Give that HWND keyboard focus
            // when its control receives a mouse press so its logical focus can receive later key events.
            auto focusConnection = fThumbnailWindow.Listen(
                [this](const LWS::AnyEvent& eventData)
                {
                    if (const auto* button = std::get_if<LWS::EventMouseButton>(&eventData);
                        button && button->pressed && button->button == LWS::MouseButton::Left)
                        if (const auto hwnd = LWS::Win32::GetHwnd(fThumbnailWindow); hwnd)
                            ::SetFocus(*hwnd);
                    return LWS::EventResponse::Unhandled;
                });
            if (!focusConnection)
                LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState,
                             "Unable to register thumbnail window focus listener");
            fThumbnailInputConnection = std::move(*focusConnection);
            fThumbnailHost = std::make_unique<LWSUI::UIHost>(fThumbnailWindow);
            fThumbnailHost->SetRedrawOnResize(true);
            std::ignore = fThumbnailHost->SetWindowRenderTarget();
        }
#endif
        // The chrome and sidebar share one UI surface. The native canvas remains separate
        // so repainting controls cannot overwrite the renderer, including in embedded viewers.
        LWSUI::Theme theme;
        theme.font.size      = 13;
        theme.menuBarHeight  = 32;
        theme.menuBarPadding = 9;
        theme.menuRowHeight  = 24;
        theme.menuPadding    = 2;
        theme.menuMaxRows    = 32;
        fChromeHost          = std::make_unique<LWSUI::UIHost>(fWindow, theme);
        if (!fWindow.GetParent())
        {
            auto bar = std::make_unique<LWSUI::MenuBar>();
            bar->SetIcon(fApplicationIcon);
            bar->SetWindowControls({
                .minimize            = true,
                .maximize            = true,
                .draggable           = true,
                .requestClose        = requestClose,
                .doubleClickMaximize = true,
            });
            auto title               = std::make_unique<LWSUI::Label>();
            title->hitTestVisible    = false;
            title->verticalAlignment = LWSUI::Alignment::Center;
            title->trimming          = LWSUI::TextTrimming::Ellipsis;
            fTitleLabel              = title.get();
            auto caption             = std::make_unique<LWSUI::Panel>(std::move(title));
            caption->paintBackground = false;
            caption->border.left     = 1;
            caption->padding.left    = 10;
            auto inset               = std::make_unique<LWSUI::Panel>(std::move(caption));
            inset->paintBackground   = false;
            inset->hitTestVisible    = false;
            inset->padding           = {6, 0, 0, 0};
            bar->SetContent(std::move(inset));
            fChromeHost->SetMainMenu(std::move(bar));
            auto menuDismissConnection = fChromeHost->RegisterMenuDismissalSurface(fCanvasWindow);
            if (!menuDismissConnection)
                LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState,
                             "Unable to register canvas as a menu dismissal surface");
            fCanvasMenuDismissConnection = std::move(*menuDismissConnection);
        }
        auto images   = std::make_unique<ImageControl>();
        fImageControl = images.get();
        images->SetVisible(fShowImageControl);
        auto split = std::make_unique<LWSUI::SplitPanel>(std::make_unique<CanvasSlot>(fCanvasWindow), std::move(images),
                                                         LWSUI::Orientation::Horizontal);
        fSidebarSplit = split.get();
        split->SetDefaultTrailingSize(fSidebarWidth);
        split->SetMinimumSizes(100, 90);
        split->SetDividerSize(SidebarDividerWidth);
        auto sidebar               = std::make_unique<LWSUI::Panel>(std::move(split));
        fSidebarLayout             = sidebar.get();
        sidebar->paintBackground   = false;
        sidebar->hitTestBackground = false;
        auto thumbnails            = std::make_unique<ThumbnailControl>();
        fThumbnailControl          = thumbnails.get();
        thumbnails->SetVisible(fThumbnailHost ? true : fShowThumbnailControl);
        std::unique_ptr<LWSUI::Control> thumbnailPane;
        if (fThumbnailHost)
        {
            fThumbnailHost->SetRoot(std::move(thumbnails));
            auto slot = std::make_unique<CanvasSlot>(fThumbnailWindow);
            fThumbnailSlot = slot.get();
            thumbnailPane = std::move(slot);
        }
        else
            thumbnailPane = std::move(thumbnails);
        auto root       = std::make_unique<LWSUI::SplitPanel>(std::move(sidebar), std::move(thumbnailPane),
                                                              LWSUI::Orientation::Vertical);
        fThumbnailSplit = root.get();
        root->SetDefaultTrailingSize(fThumbnailPanelHeight);
        root->SetMinimumSizes(120, 80);
        root->SetDividerSize(SidebarDividerWidth);
        auto rootLayout             = std::make_unique<LWSUI::Panel>(std::move(root));
        fRootLayout                 = rootLayout.get();
        rootLayout->paintBackground = false;
        fChromeHost->SetRoot(std::move(rootLayout));
        fSidebarLayoutConnection = fSidebarSplit->OnEdit.Connect(
            [this](float ratio, LWSUI::EditPhase phase)
            {
                if (phase == LWSUI::EditPhase::Commit)
                {
                    fSidebarWidth = std::max(80.f, (fSidebarSplit->Bounds().width - SidebarDividerWidth) * (1.f - ratio));
                    LayoutChanged.Raise();
                }
            });
        fThumbnailLayoutConnection = fThumbnailSplit->OnEdit.Connect(
            [this](float ratio, LWSUI::EditPhase phase)
            {
                if (phase == LWSUI::EditPhase::Commit)
                {
                    fThumbnailPanelHeight = std::max(
                        80.f, (fThumbnailSplit->Bounds().height - SidebarDividerWidth) * (1.f - ratio));
                    LayoutChanged.Raise();
                }
            });
        fChromeHost->SetRedrawOnResize(true);
        SetTitle(fWindow.GetTitle());
        ApplyInterfacePreferences(fInterface);
        UpdateLayout();
        return LWS::Result::Success;
    }

    void MainWindow::SetTitle(const LWS::string_type& title)
    {
        std::ignore = fWindow.SetTitle(title);
        if (fTitleLabel)
            fTitleLabel->SetText(LLUtils::StringUtility::ConvertString<std::string>(title));
    }

    void MainWindow::SetMenuProvider(std::function<std::vector<LWSUI::MenuBarItem>()> provider)
    {
        fMenuProvider = std::move(provider);
        RefreshMenu();
    }

    void MainWindow::RefreshMenu()
    {
        if (fChromeHost && fChromeHost->MainMenu())
            fChromeHost->MainMenu()->SetItems(fInterface.caption && fInterface.menuBar && fMenuProvider
                                                  ? fMenuProvider()
                                                  : std::vector<LWSUI::MenuBarItem>{});
    }

    bool MainWindow::MenuOwnsKeyboard() const
    {
        return fChromeHost && fChromeHost->HasOpenMenu();
    }

    LWSUI::Event<void(const LWSUI::Input&, bool&)>& MainWindow::CommandInput()
    {
        return fChromeHost->OnCommandInput;
    }

    bool MainWindow::HasKeyboardOverlay() const
    {
        return fChromeHost &&
               (fChromeHost->HasOpenMenu() || fChromeHost->HasPopup() || fChromeHost->HasContextMenu());
    }

    bool MainWindow::DeferShortcutToMenu(LWS::KeyCode key, bool control, bool alt, bool shift) const
    {
        // Modified function keys remain application commands while the menu is active.
        if (!MenuOwnsKeyboard() || control || (shift && (key == LWS::KeyCode::F10 || key == LWS::KeyCode::F11)))
            return false;
        if (!alt || key == LWS::KeyCode::Alt || key == LWS::KeyCode::F10)
            return true;
        const auto matches = [key](std::string_view label)
        {
            const auto mark = label.find('&');
            if (mark == std::string_view::npos || mark + 1 == label.size())
                return false;
            const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(label[mark + 1])));
            return c >= 'A' && c <= 'Z' &&
                   key == static_cast<LWS::KeyCode>(std::to_underlying(LWS::KeyCode::A) + c - 'A');
        };
        const auto inItems = [&](auto&& self, const std::vector<LWSUI::MenuItem>& items) -> bool
        {
            return std::ranges::any_of(items, [&](const auto& item)
                                       { return matches(item.label) || self(self, item.submenu); });
        };
        return std::ranges::any_of(fChromeHost->MainMenu()->Items(), [&](const auto& item)
                                   { return matches(item.label) || inItems(inItems, item.items); });
    }

    void MainWindow::PrepareMenu(const LWS::AnyEvent& event)
    {
        if (!fChromeHost || !fChromeHost->MainMenu() || MenuOwnsKeyboard())
            return;
        bool refresh = false;
        if (const auto* key = std::get_if<LWS::EventKeyDown>(&event))
        {
            const auto& platform = fWindow.GetPlatformContext();
            const bool modified  = platform.IsKeyPressed(LWS::KeyCode::Control).value_or(false) ||
                                   platform.IsKeyPressed(LWS::KeyCode::Shift).value_or(false);
            refresh              = !modified && !key->repeat &&
                                   (key->key == LWS::KeyCode::Alt || key->key == LWS::KeyCode::LAlt ||
                                    key->key == LWS::KeyCode::RAlt || key->key == LWS::KeyCode::F10);
            if (refresh && key->key == LWS::KeyCode::F10 && (!fInterface.caption || !fInterface.menuBar) && restoreMenu)
                restoreMenu();
        }
        else if (const auto* mouse = std::get_if<LWS::EventMouseButton>(&event))
            refresh = mouse->pressed &&
                      fChromeHost->MainMenu()->Bounds().Contains(float(mouse->position.x), float(mouse->position.y));
        // This listener precedes UIHost: replace definitions before it begins input traversal.
        if (refresh)
            RefreshMenu();
    }

    void MainWindow::ApplyInterfacePreferences(const InterfacePreferences& preferences)
    {
        fInterface = preferences;
        if (fWindow.IsCreated() && !fWindow.GetParent())
            UpdateNativeWindowBorders(preferences.borders);
        if (fChromeHost && fChromeHost->MainMenu())
        {
            // Hiding the caption suppresses the whole title row without changing the menu preference.
            const bool caption = preferences.caption;
            auto* bar          = fChromeHost->MainMenu();
            bar->SetIcon(caption ? fApplicationIcon : nullptr);
            fTitleLabel->SetVisible(caption);
            bar->SetWindowControls({.minimize            = caption,
                                    .maximize            = caption,
                                    .draggable           = true,
                                    .requestClose        = caption ? requestClose : std::function<void()>{},
                                    .doubleClickMaximize = true});
            RefreshMenu();
        }
        if (fWindow.IsCreated())
            UpdateLayout();
    }

    bool MainWindow::GetShowImageControl() const
    {
        return fShowImageControl;
    }

    bool MainWindow::GetShowStatusBar() const
    {
        return fShowStatusBar &&
               (fWindow.GetWindowStyles() & LWS::WindowStyle::ResizableBorder) != LWS::WindowStyle::NoStyle;
    }

    void MainWindow::UpdateLayout()
    {
        LWS::LogicalSize canvasSize = fWindow.GetClientAreaMetrics().logical;
        const bool showChrome       = fChromeHost && fChromeHost->MainMenu() &&
                                GetWindowMode() == LWS::WindowMode::Windowed && fInterface.caption;
        const int32_t titleHeight = showChrome ? static_cast<int32_t>(fChromeHost->Style().menuBarHeight) : 0;
        if (fChromeHost && fChromeHost->MainMenu())
            fChromeHost->MainMenu()->SetVisible(showChrome);
        UpdateNativeStatusBar(canvasSize);
        const int32_t statusHeight = fWindow.GetClientAreaMetrics().logical.y - canvasSize.y;
        canvasSize.x               = std::max(canvasSize.x, 1);
        canvasSize.y               = std::max(canvasSize.y - titleHeight, 1);
        if (!fShowImageControl && !fShowThumbnailControl)
            std::ignore = fCanvasWindow.RequestPlacement(
                {.position = LWS::Point{0, titleHeight}, .clientSize = canvasSize});

        if (fSidebarLayout)
        {
            if (!fShowImageControl && fImageControl->Visible())
                fSidebarWidth = fImageControl->Bounds().width;
            fImageControl->SetVisible(fShowImageControl);
            fSidebarSplit->SetVisible(fShowImageControl || fShowThumbnailControl);
            fThumbnailControl->SetVisible(fThumbnailHost ? true : fShowThumbnailControl);
            if (fThumbnailSlot)
                fThumbnailSlot->SetVisible(fShowThumbnailControl);
            fThumbnailSplit->SetVisible(true);
            // Reserve the remaining width for the canvas so the splitter cannot overgrow the sidebar.
            fSidebarSplit->SetMinimumSizes(std::max(100.f,
                                                    float(canvasSize.x) - SidebarDividerWidth - SidebarMaximumWidth),
                                           fShowImageControl ? 90.f : 0.f);
            fSidebarSplit->SetDividerSize(fShowImageControl ? SidebarDividerWidth : 0.f);
            if (fShowImageControl)
            {
                if (fSidebarSplit->Ratio() == 1.f)
                    fSidebarSplit->SetDefaultTrailingSize(fSidebarWidth);
            }
            else
                fSidebarSplit->SetRatio(1.f);
            fSidebarLayout->padding = {};
            fRootLayout->padding    = {0, 0, 0, float(statusHeight)};
            // Arrange immediately for hidden/embedded windows as well as normal UI frames.
            const auto fullSize = LWSUI::Size{float(canvasSize.x), float(canvasSize.y + statusHeight)};
            if (fShowThumbnailControl)
            {
                fThumbnailSplit->SetMinimumSizes(80.f, 80.f);
                fThumbnailSplit->SetDividerSize(SidebarDividerWidth);
                fThumbnailSplit->SetDefaultTrailingSize(fThumbnailPanelHeight);
                fRootLayout->Measure(fullSize);
                fRootLayout->Arrange({0, float(titleHeight), fullSize.width, fullSize.height});
            }
            else
            {
                fThumbnailSplit->SetMinimumSizes(0.f, 0.f);
                fThumbnailSplit->SetDividerSize(0.f);
                fThumbnailSplit->SetRatio(1.f);
                fRootLayout->Measure(fullSize);
                fRootLayout->Arrange({0, float(titleHeight), fullSize.width, fullSize.height});
            }
            fChromeHost->Invalidate(true);
            if (fThumbnailHost)
                std::ignore = fThumbnailWindow.SetVisible(fShowThumbnailControl);
        }
    }

    void MainWindow::ShowStatusBar(bool show)
    {
        if (show != fShowStatusBar)
        {
            fShowStatusBar = show;
            UpdateLayout();
        }
    }

    void MainWindow::SetShowImageControl(bool show)
    {
        if (show == fShowImageControl)
            return;

        fShowImageControl = show;
        UpdateLayout();
    }

    void MainWindow::SetShowThumbnailControl(bool show)
    {
        if (show == fShowThumbnailControl)
            return;
        if (!show && fShowThumbnailControl)
            fThumbnailPanelHeight = fThumbnailControl->Bounds().height;
        fShowThumbnailControl = show;
        UpdateLayout();
    }

    void MainWindow::RestorePanelSizes(float sidebarWidth, float thumbnailHeight)
    {
        fSidebarWidth         = std::clamp(sidebarWidth, 80.f, 4096.f);
        fThumbnailPanelHeight = std::clamp(thumbnailHeight, 80.f, 4096.f);
        if (fSidebarSplit)
            fSidebarSplit->SetDefaultTrailingSize(fSidebarWidth);
        if (fThumbnailSplit)
            fThumbnailSplit->SetDefaultTrailingSize(fThumbnailPanelHeight);
        UpdateLayout();
    }

    void MainWindow::ResetPanelSizes()
    {
        RestorePanelSizes(160.f, DefaultThumbnailPanelHeight);
    }

    LWS::PixelSize MainWindow::GetCanvasPixelSize() const
    {
        const auto size = fCanvasWindow.GetClientAreaMetrics();
        return size.pixels.value_or(LWS::PixelSize{size.logical.x, size.logical.y});
    }

    LWS::Point MainWindow::GetCanvasMousePosition() const
    {
        const auto size               = fCanvasWindow.GetClientAreaMetrics();
        const LWS::Point position     = fCanvasWindow.GetMousePosition();
        const LWS::ContentScale scale = size.Scale().value_or(LWS::ContentScale{});
        return {static_cast<int32_t>(std::lround(position.x * scale.x)),
                static_cast<int32_t>(std::lround(position.y * scale.y))};
    }

    ImageControl& MainWindow::GetImageControl()
    {
        return *fImageControl;
    }

    ThumbnailControl& MainWindow::GetThumbnailControl()
    {
        return *fThumbnailControl;
    }

    LWS::Window& MainWindow::GetCanvasWindow()
    {
        return fCanvasWindow;
    }

    void MainWindow::ShowCanvas()
    {
        std::ignore = fCanvasWindow.SetVisible(true);
    }
}  // namespace OIV
