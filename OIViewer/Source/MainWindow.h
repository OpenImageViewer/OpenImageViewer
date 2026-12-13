#pragma once

#include "ImageControl.h"
#include "ThumbnailControl.h"
#include "UI/InterfacePreferences.h"
#include <LWSUI/Menu.hpp>

#include <LWS/Bitmap.hpp>
#include <LWS/Cursor.hpp>
#include <LWS/Window.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <filesystem>
#include <functional>

namespace LWSUI
{
    class Control;
    class UIHost;
    class Label;
    class Panel;
    class SplitPanel;
}  // namespace LWSUI

namespace OIV
{
    class MainWindow
    {
      public:

        enum class CursorType
        {
            SystemDefault,
            Arrow,
            East,
            NorthEast,
            North,
            NorthWest,
            West,
            SouthWest,
            South,
            SouthEast,
            SizeAll,
            ResizeEW,
            ResizeNS,
            ResizeNESW,
            ResizeNWSE,
            SelectionMove,
            Count
        };

        explicit MainWindow(LWS::PlatformContext& platform, const std::filesystem::path& resources);
        ~MainWindow();

        [[nodiscard]] LWS::Window& GetWindow() { return fWindow; }
        [[nodiscard]] const LWS::Window& GetWindow() const { return fWindow; }

        // Set before Create; the custom close button follows the viewer's orderly shutdown path.
        std::function<void()> requestClose;
        std::function<void()> requestMinimize;
        [[nodiscard]] LWS::Result Create(const LWS::WindowConfig& config = {});
        [[nodiscard]] LWS::Result SetVisible(bool visible);

        [[nodiscard]] bool GetShowImageControl() const;
        [[nodiscard]] bool GetShowStatusBar() const;
        [[nodiscard]] LWS::PixelSize GetCanvasPixelSize() const;
        [[nodiscard]] LWS::Point GetCanvasMousePosition() const;

        ImageControl& GetImageControl();
        ThumbnailControl& GetThumbnailControl();
        LWS::Window& GetThumbnailWindow() { return fThumbnailWindow; }
        void SetCursorType(CursorType type);
        void ShowCanvas();
        void UpdateLayout();
        [[nodiscard]] LWS::WindowMode GetWindowMode() const;
        [[nodiscard]] LWS::Result SetWindowMode(LWS::WindowMode mode);
        void FitToParent();
        void SetTitle(const LWS::string_type& title);
        void SetMenuProvider(std::function<std::vector<LWSUI::MenuBarItem>()> provider);
        bool ShowCanvasContextMenu(std::vector<LWSUI::MenuItem> items);
        void RefreshMenu();
        void ApplyInterfacePreferences(const InterfacePreferences& preferences);
        void RestorePanelSizes(float sidebarWidth, float thumbnailHeight);
        void ResetPanelSizes();
        [[nodiscard]] float SidebarPanelWidth() const { return fSidebarWidth; }
        [[nodiscard]] float ThumbnailPanelHeight() const { return fThumbnailPanelHeight; }
        [[nodiscard]] bool GetShowThumbnailControl() const { return fShowThumbnailControl; }
        LWSUI::Event<void()> LayoutChanged;
        bool HasKeyboardOverlay() const;
        bool MenuOwnsKeyboard() const;
        LWSUI::Event<void(const LWSUI::Input&, bool&)>& CommandInput();
        bool DeferShortcutToMenu(LWS::KeyCode key, bool control, bool alt, bool shift) const;
        std::function<void()> restoreMenu;
        const LWS::BitmapSharedPtr& ApplicationIcon() const { return fApplicationIcon; }
        [[nodiscard]] LWS::Result Destroy();
        void ShowStatusBar(bool show);
        void SetShowImageControl(bool show);
        void SetShowThumbnailControl(bool show);
        LWS::Window& GetCanvasWindow();
        void SetStatusBarText(LLUtils::native_string_type message, int part, int type);
        void SetIsTrayWindow(bool isTrayWindow);
        static bool GetIsTrayWindow(LWS::Handle windowHandle);

      private:

        const std::filesystem::path fResources;

        struct NativeState;

        bool HandleWindowEvent(const LWS::AnyEvent& eventData);
        void PrepareMenu(const LWS::AnyEvent& event);
        [[nodiscard]] LWS::Result OnCreate();
        void SetApplicationIcon();
        void InitializeCursors();
        void UpdateNativeStatusBar(LWS::LogicalSize& canvasSize);
        void UpdateNativeWindowBorders(bool visible);

        LWS::Window fWindow;
        LWS::Window fCanvasWindow;
        LWS::Window fThumbnailWindow;
        LWS::BitmapSharedPtr fApplicationIcon;
        std::unique_ptr<LWSUI::UIHost> fMainUiHost;
        std::unique_ptr<LWSUI::UIHost> fThumbnailHost;
        InterfacePreferences fInterface;
        std::function<std::vector<LWSUI::MenuBarItem>()> fMenuProvider;
        LWSUI::Label* fTitleLabel     = nullptr;
        bool fShowStatusBar           = true;
        bool fShowImageControl        = false;
        float fSidebarWidth           = 160;
        float fThumbnailPanelHeight   = 240;
        bool fShowThumbnailControl    = false;
        bool fHasBeenShown            = false;
        CursorType fCurrentCursorType = CursorType::SystemDefault;
        std::array<LWS::Cursor, static_cast<size_t>(CursorType::Count) - 1> fCursors{
            LWS::Cursor::FromShape(LWS::CursorShape::Arrow),    LWS::Cursor::FromShape(LWS::CursorShape::SizeEW),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeNESW), LWS::Cursor::FromShape(LWS::CursorShape::SizeNS),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeNWSE), LWS::Cursor::FromShape(LWS::CursorShape::SizeEW),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeNESW), LWS::Cursor::FromShape(LWS::CursorShape::SizeNS),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeNWSE), LWS::Cursor::FromShape(LWS::CursorShape::SizeAll),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeEW),   LWS::Cursor::FromShape(LWS::CursorShape::SizeNS),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeNESW), LWS::Cursor::FromShape(LWS::CursorShape::SizeNWSE),
            LWS::Cursor::FromShape(LWS::CursorShape::SizeAll),
        };
        bool fCursorsInitialized            = false;
        ImageControl* fImageControl         = nullptr;
        LWSUI::Panel* fSidebarLayout        = nullptr;
        LWSUI::Panel* fRootLayout           = nullptr;
        LWSUI::SplitPanel* fSidebarSplit    = nullptr;
        LWSUI::SplitPanel* fThumbnailSplit  = nullptr;
        ThumbnailControl* fThumbnailControl = nullptr;
        LWSUI::Control* fThumbnailSlot      = nullptr;
        LWSUI::Control* fCanvasSlot         = nullptr;
        LWSUI::Event<void(float, LWSUI::EditPhase)>::Connection fSidebarLayoutConnection;
        LWSUI::Event<void(float, LWSUI::EditPhase)>::Connection fThumbnailLayoutConnection;
        std::unique_ptr<NativeState> fNativeState;
        LWS::EventConnection fEventConnection;
        LWS::EventConnection fCanvasMenuDismissConnection;
        LWS::EventConnection fThumbnailInputConnection;
    };
}  // namespace OIV
