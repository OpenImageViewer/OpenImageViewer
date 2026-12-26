#include "Viewer.h"

#include "Globals.h"
#include "CopyDataProtocol.h"
#include "ViewerPlatformState.h"
#include "ViewerMouseInput.h"

#include <LInput/Keys/KeyCombination.h>
#include <LWS/Win32/EventWin32.hpp>
#include <LWS/Win32/WindowExtensions.hpp>

#include <LLUtils/Exception.h>
#include <LLUtils/PlatformUtility.h>
#include <LLUtils/StringUtility.h>

#include <OIVAppCore/ViewerPresentationPolicy.h>
#include <OIVAppCore/ConfigurationLoader.h>

#include <string>
#include <utility>
#include <vector>

#include <Windows.h>

namespace OIV
{
    bool Viewer::HasThumbnailKeyboardFocus()
    {
        const auto ownsFocus = [](ThumbnailControl* control)
        {
            if (!control || !control->Visible() || !control->Host())
                return false;
            auto& host = *control->Host();
            return host.Window().IsVisible() && host.Window().HasKeyboardFocus() &&
                   host.HasFocusWithin(*control);
        };
        return (fWindow.GetShowThumbnailControl() && ownsFocus(&fWindow.GetThumbnailControl())) ||
               ownsFocus(fThumbnailPopoutControl);
    }

    bool Viewer::HasImageSidebarKeyboardFocus()
    {
        return HasImageSidebarUiFocus() && fWindow.GetWindow().HasKeyboardFocus();
    }

    void Viewer::RawInputState::OnRawInput(const LInput::RawInput::RawInputEvent& event)
    {
        using namespace LInput;
        if (event.deviceType != RawInput::RawInputDeviceType::Mouse)
            return;

        const auto& mouse = static_cast<const RawInput::RawInputEventMouse&>(event);
        constexpr std::array buttons{LWS::MouseButton::Left, LWS::MouseButton::Right, LWS::MouseButton::Middle,
                                     LWS::MouseButton::X1, LWS::MouseButton::X2};
        for (size_t index = 0; index < buttons.size(); ++index)
        {
            if (mouse.buttonState[index] == ButtonState::Up)
                owner.fMouseInput->SetButton(buttons[index], false, false);
        }
        owner.fMouseInput->Move({mouse.deltaX, mouse.deltaY});
        if (mouse.wheelDelta != 0)
        {
            // Use the viewer subtree rather than the process's top-level window: embedded canvases belong to
            // the host's root. Overlying windows still block uncaptured wheel actions.
            POINT cursor{};
            const HWND window      = LWS::Win32::GetHwnd(owner.fWindow.GetWindow()).value_or(nullptr);
            const HWND hit         = window != nullptr && GetCursorPos(&cursor) ? WindowFromPoint(cursor) : nullptr;
            const bool mouseInside = window != nullptr && (hit == window || IsChild(window, hit)) &&
                                     owner.fWindow.GetCanvasWindow().IsMouseInClientRect();
            owner.fMouseInput->Wheel(static_cast<double>(mouse.wheelDelta) / LWS::EventMouseWheel::DeltaPerStep,
                                     mouseInside);
        }
    }
    void Viewer::InitializeRawInput()
    {
        using namespace LInput;
        // The selected input path is fixed for this session; setting edits apply after restart.
        fRawMouseInputActive = fInfinitePanning;
        auto connection = LWS::Win32::Listen(fWindow.GetWindow(),
                                             [this](const LWS::Win32::PlatformEvent& event)
                                             {
                                                 std::optional<LRESULT> result;
                                                 HandleEventCallback(
                                                     [&]()
                                                     {
                                                         result = fRawInputState->HandlePlatformEvent(event);
                                                         return false;
                                                     });
                                                 return result;
                                             });
        if (!connection.has_value())
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to register required window listener");
        fPlatformConnection = std::move(*connection);
        auto canvasConnection = LWS::Win32::Listen(
            fWindow.GetCanvasWindow(),
            [this](const LWS::Win32::PlatformEvent& event)
            {
                if (!std::holds_alternative<LWS::Win32::KeyEvent>(event))
                    return std::optional<LRESULT>{};
                std::optional<LRESULT> result;
                HandleEventCallback(
                    [&]()
                    {
                        result = fRawInputState->HandlePlatformEvent(event);
                        return false;
                    });
                return result;
            });
        if (!canvasConnection)
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState,
                         "Unable to register canvas keyboard listener");
        fCanvasPlatformConnection = std::move(*canvasConnection);
        if (fWindow.GetThumbnailWindow().IsCreated())
        {
            auto thumbnailConnection = LWS::Win32::Listen(
                fWindow.GetThumbnailWindow(),
                [this](const LWS::Win32::PlatformEvent& event)
                {
                    if (!std::holds_alternative<LWS::Win32::KeyEvent>(event))
                        return std::optional<LRESULT>{};
                    std::optional<LRESULT> result;
                    HandleEventCallback(
                        [&]()
                        {
                            result = fRawInputState->HandlePlatformEvent(event);
                            return false;
                        });
                    return result;
                });
            if (!thumbnailConnection)
                LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState,
                             "Unable to register thumbnail window keyboard listener");
            fThumbnailPlatformConnection = std::move(*thumbnailConnection);
        }
    }

    void Viewer::EnableRawMouse()
    {
        // Only the standalone frontend claims process-wide raw input. Hosts retain their own registration.
        if (!fRawMouseInputActive)
            return;
        using namespace LInput;
        fRawInputState->rawInput.AddDevice(RawInput::UsagePage::GenericDesktopControls,
                                           RawInput::GenericDesktopControlsUsagePage::Mouse,
                                           RawInput::Flags::EnableBackground);
        fRawInputState->inputSubscription = fRawInputState->rawInput.OnInput.Subscribe(

            [this](const RawInput::RawInputEvent& event)
            {
                HandleEventCallback(
                    [&]()
                    {
                        fRawInputState->OnRawInput(event);
                        return true;
                    });
            });
        fRawInputState->rawInput.Enable(true);
    }

    bool Viewer::HandleMouseWheel(const LWS::EventMouseWheel& wheel, bool allowWhenRawInputActive)
    {
        if (fRawMouseInputActive && !allowWhenRawInputActive)
            return false;

        const auto size   = fWindow.GetCanvasWindow().GetClientAreaMetrics().logical;
        const bool inside = wheel.position.x >= 0 && wheel.position.y >= 0 && wheel.position.x < size.x &&
                            wheel.position.y < size.y;
        fMouseInput->Wheel(wheel.steps(), inside);
        return true;
    }

    int Viewer::GetRawNavigationDirection() const
    {
        return fMouseInput->GetNavigationDirection();
    }

    void Viewer::AddPlatformKeyBindings(const ConfigurationLoader::KeyBindingList& configured)
    {
        decltype(fRawInputState->keyBindings) replacement;
        for (const auto& keyBinding : configured)
        {
            replacement.AddBinding(LInput::KeyCombination::FromString(keyBinding.KeyCombinationName),
                                   {keyBinding.GroupID, std::string(), std::string()});
        }
        fRawInputState->keyBindings = std::move(replacement);
    }

    bool Viewer::RawInputState::HandleKeyInput(const LWS::Win32::KeyEvent& eventData)
    {
        if (!eventData.pressed)
            return false;

        const bool verticalNavigationKey = eventData.virtualKey == VK_UP || eventData.virtualKey == VK_DOWN;
        const bool thumbnailNavigationKey =
            verticalNavigationKey || eventData.virtualKey == VK_LEFT || eventData.virtualKey == VK_RIGHT ||
            eventData.virtualKey == VK_PRIOR || eventData.virtualKey == VK_NEXT;
        if (thumbnailNavigationKey && owner.HasThumbnailKeyboardFocus())
            return false;
        if (verticalNavigationKey && owner.HasImageSidebarKeyboardFocus())
            return false;

        const bool repeat = (eventData.keyData & (1U << 30)) != 0;

        const LInput::KeyCombination keyCombination = LInput::KeyCombination::FromVirtualKey(eventData.virtualKey,
                                                                                             eventData.keyData);
        LInput::KeyBindings<RawInputState::BindingElement>::ConcreteBindingType bindings;
        const bool matched = keyBindings.GetBinding(keyCombination, bindings);
        if (matched)
        {
            if (!repeat && owner.fWindow.MenuOwnsKeyboard())
                owner.fWindow.RefreshMenu();
            std::vector<std::string> commands;
            commands.reserve(bindings.size());
            for (const auto& binding : bindings)
                commands.push_back(binding.commandDescription);
            const bool executed = owner.ExecuteKeyboardBindings(std::move(commands), repeat);
            return repeat ? executed : matched;
        }
        return matched;
    }

    std::intptr_t Viewer::ClientWindwMessage(const LWS::AnyEvent& eventData)
    {
        if (const auto* button = std::get_if<LWS::EventMouseButton>(&eventData))
        {
            if (button->pressed)
            {
                const auto& window = fShell.forwardKey ? fWindow.GetWindow() : fWindow.GetCanvasWindow();
                if (const auto hwnd = LWS::Win32::GetHwnd(window); hwnd)
                    SetFocus(*hwnd);
            }
            fMouseInput->SetButton(button->button, button->pressed, true);
            return 1;
        }
        if (const auto* motion = std::get_if<LWS::EventMouseMove>(&eventData))
        {
            // Use LWS motion for hosted viewers and when the standalone input setting selects LWS events.
            if (fShell.forwardKey || !fRawMouseInputActive)
                fMouseInput->Move(motion->delta);
            UpdateTexelPos();
            return 1;
        }
        if (const auto* wheel = std::get_if<LWS::EventMouseWheel>(&eventData);
            wheel != nullptr && HandleMouseWheel(*wheel, static_cast<bool>(fShell.forwardKey)))
            return 1;
        return 0;
    }

    std::optional<LRESULT> Viewer::RawInputState::HandlePlatformEvent(const LWS::Win32::PlatformEvent& eventData)
    {
        if (const auto* key = std::get_if<LWS::Win32::KeyEvent>(&eventData))
        {
            const bool repeat = key->pressed && (key->keyData & (1U << 30)) != 0;
            if (!key->pressed && key->virtualKey < consumedShortcutKeys.size() && consumedShortcutKeys[key->virtualKey])
            {
                consumedShortcutKeys.reset(key->virtualKey);
                return 0;
            }
            if (repeat && key->virtualKey < consumedShortcutKeys.size() && consumedShortcutKeys[key->virtualKey])
            {
                HandleKeyInput(*key);
                return 0;
            }
            const auto menuKey = key->virtualKey >= 'A' && key->virtualKey <= 'Z'
                                     ? static_cast<LWS::KeyCode>(std::to_underlying(LWS::KeyCode::A) + key->virtualKey -
                                                                 'A')
                                 : key->virtualKey == VK_MENU ? LWS::KeyCode::Alt
                                 : key->virtualKey == VK_F10  ? LWS::KeyCode::F10
                                 : key->virtualKey == VK_F11  ? LWS::KeyCode::F11
                                                              : LWS::KeyCode::Unknown;
            if (owner.fWindow.DeferShortcutToMenu(menuKey, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_MENU) < 0,
                                                  GetKeyState(VK_SHIFT) < 0))
                return std::nullopt;
            if (key->pressed && key->virtualKey == VK_ESCAPE && repeat)
                return 0;
            // Dismiss the selection before Escape can close or return to the host.
            if (key->pressed && key->virtualKey == VK_ESCAPE &&
                owner.fSelectionRect.GetOperation() != SelectionRect::Operation::NoOp)
            {
                owner.fMouseInput->Cancel();
                owner.CancelSelection();
                return 0;
            }
            if (key->virtualKey == VK_MENU || key->virtualKey == VK_LMENU || key->virtualKey == VK_RMENU)
                owner.UpdateSelectionCursor(key->pressed);
            if (owner.fShell.forwardKey && key->pressed && key->virtualKey == VK_ESCAPE)
            {
                owner.CloseApplication(false);
                return 0;
            }
            if (!key->pressed)
            {
                const auto keyCode =
                    LInput::KeyCombination::FromVirtualKey(key->virtualKey, key->keyData).keydata().keycode;
                if (keyCode == LInput::KeyCode::LALT || keyCode == LInput::KeyCode::RIGHTALT ||
                    keyCode == LInput::KeyCode::RALT)
                    owner.fDoubleTap.SetState(false);
            }
            if (owner.fShell.forwardKey && key->virtualKey < hostKeys.size())
            {
                // Resolve a shortcut once per physical press. Unmatched keys retain their initial
                // recipient through repeats and release so modifier changes cannot split a host gesture.
                if (key->pressed && !repeat)
                {
                    const bool handled = HandleKeyInput(*key);
                    hostKeys.set(key->virtualKey, !handled);
                    if (handled)
                    {
                        consumedShortcutKeys.set(key->virtualKey);
                        return 0;
                    }
                }
                const bool forward = hostKeys[key->virtualKey];
                if (!key->pressed)
                    hostKeys.reset(key->virtualKey);
                if (forward)
                {
                    // Use the stable host container even in fullscreen. Posting lets this callback
                    // finish before a host command can close the viewer or unload the plugin.
                    owner.fShell.forwardKey(key->message, key->virtualKey, key->keyData);
                }
                return 0;
            }
            const bool handled = HandleKeyInput(*key);
            if (repeat)
                return handled ? std::optional<LRESULT>{0} : std::nullopt;
            if (handled && key->pressed && key->virtualKey < consumedShortcutKeys.size())
            {
                consumedShortcutKeys.set(key->virtualKey);
                return 0;
            }
            return std::nullopt;
        }
        if (const auto* activation = std::get_if<LWS::Win32::ActivationEvent>(&eventData))
        {
            if (!activation->active)
            {
                owner.fMouseInput->Cancel();
                consumedShortcutKeys.reset();
            }
            else
            {
                if (MainWindow::GetIsTrayWindow(owner.GetWindowHandle()))
                    owner.ShowThumbnailPopout();
                owner.fWindow.SetIsTrayWindow(false);
            }
            owner.SetAppActive(activation->active);
            return std::nullopt;
        }
        if (const auto* copyData = std::get_if<LWS::Win32::CopyDataEvent>(&eventData);
            owner.fShell.openExternalFile && copyData != nullptr && copyData->identifier == Win32::LoadFileCopyDataId &&
            copyData->data.size() >= sizeof(wchar_t) && copyData->data.size() % sizeof(wchar_t) == 0)
        {
            const auto* fileToLoad      = reinterpret_cast<const wchar_t*>(copyData->data.data());
            const size_t characterCount = copyData->data.size() / sizeof(wchar_t);
            if (fileToLoad[characterCount - 1] == L'\0')
            {
                owner.fShell.openExternalFile(fileToLoad);
                return TRUE;
            }
        }
        return std::nullopt;
    }

    bool Viewer::HandleWinMessageEvent(const LWS::AnyEvent& eventData)
    {
        // Native wheels target the focused composite, while capture can target either composite or canvas.
        if (fShell.forwardKey && (std::holds_alternative<LWS::EventMouseMove>(eventData) ||
                                  std::holds_alternative<LWS::EventMouseWheel>(eventData)))
            return ClientWindwMessage(eventData) != 0;
        if (const auto* button = std::get_if<LWS::EventMouseButton>(&eventData))
        {
            const auto canvasSize  = fWindow.GetCanvasWindow().GetClientAreaMetrics().logical;
            const bool mouseInside = button->position.x >= 0 && button->position.y >= 0 &&
                                     button->position.x < canvasSize.x && button->position.y < canvasSize.y;
            fMouseInput->SetButton(button->button, button->pressed, mouseInside);
            return mouseInside || !button->pressed;
        }
        if (const auto* motion = std::get_if<LWS::EventMouseMove>(&eventData))
        {
            if (!fRawMouseInputActive)
                fMouseInput->Move(motion->delta);
            UpdateTexelPos();
        }
        else if (std::holds_alternative<LWS::EventMove>(eventData))
            fMonitorProvider.UpdateFromWindow(fWindow.GetWindow());
        else if (const auto* wheel = std::get_if<LWS::EventMouseWheel>(&eventData))
            std::ignore = HandleMouseWheel(*wheel, false);
        else if (std::holds_alternative<LWS::EventPaint>(eventData))
        {
            CompleteInitializationIfReady();
        }
        return false;
    }

}  // namespace OIV
