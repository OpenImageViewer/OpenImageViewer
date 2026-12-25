#include "Viewer.h"

#include <LWS/Platform.hpp>

#include "ViewerPlatformState.h"
#include "ViewerMouseInput.h"

#include <LLUtils/Exception.h>

#include <OIVAppCore/ConfigurationLoader.h>

namespace OIV
{
    void Viewer::InitializeRawInput() {}

    int Viewer::GetRawNavigationDirection() const
    {
        return fMouseInput->GetNavigationDirection();
    }

    void Viewer::AddPlatformKeyBindings(const ConfigurationLoader::KeyBindingList& configured)
    {
        decltype(fRawInputState->keyBindings) replacement;
        for (const auto& binding : configured)
            replacement.AddBinding(binding.KeyCombinationName, binding.GroupID);
        fRawInputState->keyBindings = std::move(replacement);
    }

    bool Viewer::handleKeyInput(const LWS::AnyEvent& eventData)
    {
        if (std::holds_alternative<LWS::EventKeyDown>(eventData) || std::holds_alternative<LWS::EventKeyUp>(eventData))
            UpdateSelectionCursor(fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false));
        const auto* keyEvent = std::get_if<LWS::EventKeyDown>(&eventData);
        if (keyEvent == nullptr)
            return false;
        if (fWindow.DeferShortcutToMenu(keyEvent->key, fPlatform.IsKeyPressed(LWS::KeyCode::Control).value_or(false),
                                        fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false),
                                        fPlatform.IsKeyPressed(LWS::KeyCode::Shift).value_or(false)))
            return false;

        if (keyEvent->key == LWS::KeyCode::Escape && keyEvent->repeat)
            return true;
        if (keyEvent->key == LWS::KeyCode::Escape && fSelectionRect.GetOperation() != SelectionRect::Operation::NoOp)
        {
            fMouseInput->Cancel();
            CancelSelection();
            return true;
        }

        const LinuxKeyModifiers modifiers{
            .control = fPlatform.IsKeyPressed(LWS::KeyCode::Control).value_or(false),
            .shift   = fPlatform.IsKeyPressed(LWS::KeyCode::Shift).value_or(false),
            .alt     = fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false),
            .win     = fPlatform.IsKeyPressed(LWS::KeyCode::Win).value_or(false),
        };
        if (keyEvent->key == LWS::KeyCode::Escape && !modifiers.control && !modifiers.shift && !modifiers.alt &&
            !modifiers.win && !fWindow.HasKeyboardOverlay() && MinimizeWithThumbnailPopout())
            return true;

        bool handled        = false;
        const auto commands = fRawInputState->keyBindings.Resolve(keyEvent->key, modifiers);
        if (!keyEvent->repeat && !commands.empty() && fWindow.MenuOwnsKeyboard())
            fWindow.RefreshMenu();
        for (const std::string& command : commands)
        {
            if (!keyEvent->repeat || ViewCommandPolicy::IsRepeatableKeyboardCommand(command))
                handled = ExecutePredefinedCommand(command, CommandInputSource::Keyboard) || handled;
        }
        return handled;
    }

    std::intptr_t Viewer::ClientWindwMessage(const LWS::AnyEvent& eventData)
    {
        if (const auto* button = std::get_if<LWS::EventMouseButton>(&eventData))
        {
            fMouseInput->SetButton(button->button, button->pressed, true);
            return 1;
        }
        if (const auto* motion = std::get_if<LWS::EventMouseMove>(&eventData))
        {
            fMouseInput->Move(motion->delta);
            UpdateTexelPos();
            return 1;
        }
        if (const auto* wheel = std::get_if<LWS::EventMouseWheel>(&eventData))
        {
            // LWS routes wheel events only after hit-testing the canvas surface. Do not gate
            // them on the cached enter/leave state, which can lag a Wayland surface relayout.
            fMouseInput->Wheel(wheel->steps(), true);
            return 1;
        }

        bool handled = false;
        if (std::holds_alternative<LWS::EventPaint>(eventData))
        {
            ResumePresentation();
            handled = true;
        }
        else if (std::holds_alternative<LWS::EventKeyDown>(eventData) ||
                 std::holds_alternative<LWS::EventKeyUp>(eventData))
        {
            handled = handleKeyInput(eventData);
        }
        return handled;
    }

    bool Viewer::HandleWinMessageEvent(const LWS::AnyEvent& eventData)
    {
        if (std::holds_alternative<LWS::EventKeyDown>(eventData) || std::holds_alternative<LWS::EventKeyUp>(eventData))
            return handleKeyInput(eventData);

        if (std::holds_alternative<LWS::EventFocusGained>(eventData))
            SetAppActive(true);
        else if (std::holds_alternative<LWS::EventFocusLost>(eventData))
        {
            fMouseInput->Cancel();
            SetAppActive(false);
        }
        else if (std::holds_alternative<LWS::EventPaint>(eventData))
        {
            CompleteInitializationIfReady();
        }
        return false;
    }

}  // namespace OIV
