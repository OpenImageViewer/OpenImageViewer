#include "ViewerMouseInput.h"

#include "Viewer.h"
#include <ImageProcessing/FileImage.h>

#include <LLUtils/PlatformUtility.h>
#include <LLUtils/StringUtility.h>

namespace OIV
{
    // Keep the application's delayed single-click and rocker policy. LWS clickCount reports OS double-clicks,
    // whose timing and immediate press semantics are not interchangeable with this recognizer.
    ViewerMouseInput::ViewerMouseInput(Viewer& owner) : fOwner(owner), fMultiClick(owner.fPlatform, 500, 2)
    {
        fMultiClickSubscription = fMultiClick.OnMouseClickEvent.Subscribe([this](const auto& event)
                                                                          { OnMultiClick(event); });
    }

    void ViewerMouseInput::SetButton(LWS::MouseButton button, bool pressed, bool mouseInside)
    {
        if (fController.UpdateButtonState(button, pressed, mouseInside))
        {
            fMultiClick.SetButtonState(button, pressed);
            ApplyDecision(fController.ResolveButton(button, pressed, mouseInside, GetButtonContext(button)));
        }
    }

    MouseGestureController::ButtonContext ViewerMouseInput::GetButtonContext(LWS::MouseButton button) const
    {
        MouseGestureController::ButtonContext context;
        if (button == LWS::MouseButton::Left)
        {
            context.altPressed     = fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false);
            context.controlPressed = fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Control).value_or(false);
            context.windowed       = fOwner.fWindow.GetWindowMode() == LWS::WindowMode::Windowed;
        }
        return context;
    }

    void ViewerMouseInput::Move(LWS::Point delta)
    {
        fMultiClick.SetMouseDelta(static_cast<int16_t>(delta.x), static_cast<int16_t>(delta.y));
        ApplyDecision(fController.Move(delta, fOwner.fWindow.MenuOwnsKeyboard()));
        if (fOwner.fSelectionRect.GetOperation() != SelectionRect::Operation::NoOp)
            fOwner.UpdateSelectionCursor(fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false));
    }

    void ViewerMouseInput::ApplyDecision(const MouseGestureController::Decision& decision)
    {
        if (decision.contextMenuTimer == MouseGestureController::TimerChange::Stop)
            fOwner.fContextMenuTimer.SetInterval(0);
        if (decision.navigationTimer == MouseGestureController::TimerChange::Stop)
            fOwner.fTimerNavigation.SetInterval(0);
        if (decision.resetMultiClick)
            fMultiClick.Reset();
        if (decision.stopAutoScroll)
            StopAutoScroll();
        if (decision.cancelSelection)
            fOwner.CancelSelection();
        if (fOwner.fPlatform.GetBackendId() == LWS::BackendId::Wayland)
        {
            // Wayland needs relative pointer motion to keep panning past the screen edge.
            if (fOwner.fInfinitePanning && decision.pointerLock == MouseGestureController::PointerLockChange::Lock)
                std::ignore = fOwner.fWindow.GetCanvasWindow().SetPointerLocked(true);
            else if (decision.pointerLock == MouseGestureController::PointerLockChange::Unlock)
                std::ignore = fOwner.fWindow.GetCanvasWindow().SetPointerLocked(false);
        }
        if (decision.contextMenuTimer == MouseGestureController::TimerChange::Start)
            fOwner.fContextMenuTimer.SetInterval(ContextMenuDelayMs);
        if (decision.navigationTimer == MouseGestureController::TimerChange::Start)
            fOwner.fTimerNavigation.SetInterval(fOwner.fQuickBrowseDelay);

        switch (decision.action)
        {
            case MouseGestureController::Action::CancelInput:
                Cancel();
                break;
            case MouseGestureController::Action::ToggleAutoScroll:
                ToggleAutoScroll();
                break;
            case MouseGestureController::Action::BeginSelection:
            {
                const auto position = fOwner.fWindow.GetCanvasMousePosition();
                fOwner.fSelectionRect.SetSelection(SelectionRect::Operation::BeginDrag,
                                                   fOwner.SnapToScreenSpaceImagePixels(position),
                                                   fOwner.fSelectionRect.HitTest(position));
                fOwner.SaveImageSpaceSelection();
                break;
            }
            case MouseGestureController::Action::EndSelection:
                fOwner.fSelectionRect.SetSelection(SelectionRect::Operation::EndDrag,
                                                   fOwner.SnapToScreenSpaceImagePixels(
                                                       fOwner.fWindow.GetCanvasMousePosition()));
                fOwner.SaveImageSpaceSelection();
                break;
            case MouseGestureController::Action::UpdateSelection:
                fOwner.fSelectionRect.SetSelection(SelectionRect::Operation::Drag,
                                                   fOwner.SnapToScreenSpaceImagePixels(
                                                       fOwner.fWindow.GetCanvasMousePosition()));
                fOwner.SaveImageSpaceSelection();
                break;
            case MouseGestureController::Action::Pan:
                fOwner.Pan(static_cast<LLUtils::PointF64>(decision.delta));
                break;
            case MouseGestureController::Action::BeginWindowDrag:
                if (fOwner.fWindow.GetWindow().BeginWindowDrag(decision.windowDragOperation) == LWS::Result::Success)
                    Cancel();
                break;
            case MouseGestureController::Action::JumpFiles:
                fOwner.JumpFiles(decision.fileStep);
                break;
            case MouseGestureController::Action::QueueCancelSelection:
                std::ignore = fOwner.fPlatform.PostTask(
                    fOwner.MakeSafeCallback([this]() { fOwner.CancelSelection(); }));
                break;
            case MouseGestureController::Action::QueueToggleFullScreen:
                std::ignore = fOwner.fPlatform.PostTask(fOwner.MakeSafeCallback(
                    [this, multiFullScreen = decision.multiFullScreen] { fOwner.ToggleFullScreen(multiFullScreen); }));
                break;
            case MouseGestureController::Action::QueuePaste:
                std::ignore = fOwner.fPlatform.PostTask(
                    fOwner.MakeSafeCallback([this]() { fOwner.ExecutePredefinedCommand("PasteImageFromClipboard"); }));
                break;
            case MouseGestureController::Action::None:
                break;
        }
    }

    void ViewerMouseInput::ToggleAutoScroll()
    {
        fOwner.fAutoScroll->ToggleAutoScroll();
        if (fOwner.fAutoScroll->IsAutoScrolling())
        {
            const auto path = (fOwner.fResources / "Cursors" / "ArrowC.cur").native();
            IMCodec::ItemMetaDataSharedPtr metadata;
            auto pixels = DecodeFileImage(fOwner.fSession.Loader(), path, metadata,
                                          IMCodec::PluginTraverseMode::AnyPlugin);
            if (pixels)
            {
                const RenderImageProperties properties{
                    .position = static_cast<LLUtils::PointF64>(
                        static_cast<LLUtils::PointI32>(fOwner.fWindow.GetCanvasMousePosition()) -
                        static_cast<LLUtils::PointI32>(pixels->GetDimensions()) / 2),
                    .scale           = LLUtils::PointF64::One,
                    .opacity         = 0.5,
                    .visible         = true,
                    .filterType      = OIV::FilterType::None,
                    .imageRenderMode = OIV::ImageRenderMode::Overlay,
                };
                fOwner.fAutoScrollAnchor.emplace(fOwner.fRenderer->CreateImage(std::move(pixels), properties));
            }
        }
        else
        {
            fOwner.fWindow.SetCursorType(MainWindow::CursorType::SystemDefault);
            fOwner.fAutoScrollAnchor.reset();
        }
    }

    void ViewerMouseInput::StopAutoScroll()
    {
        if (fOwner.fAutoScroll->IsAutoScrolling())
            ToggleAutoScroll();
    }

    void ViewerMouseInput::Wheel(double steps, bool mouseInside)
    {
        if (steps != 0.0 && !fController.IsRockerActive())
        {
            const bool rightCaptured = fController.IsCaptured(LWS::MouseButton::Right);
            // Navigation intentionally reacts to every event by sign. High-resolution wheels can therefore trigger
            // multiple navigation commands while moving through one logical detent.
            if (mouseInside && fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false))
                fOwner.ExecutePredefinedCommand(steps > 0.0 ? "PreviousSubImage" : "NextSubImage");
            else if (mouseInside && fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Shift).value_or(false))
                fOwner.ExecutePredefinedCommand(steps > 0.0 ? "PreviousImageInFolder" : "NextImageInFolder");
            else if (rightCaptured)
                fOwner.Zoom(steps * fOwner.fWheelZoomSensitivity);
            else if (mouseInside)
            {
                const auto position = fOwner.fWindow.GetCanvasMousePosition();
                fOwner.Zoom(steps * fOwner.fWheelZoomSensitivity, position.x, position.y);
            }
        }
    }

    void ViewerMouseInput::OnMultiClick(const MouseMultiClickHandler::EventArgs& event)
    {
        const bool selectionActive = fOwner.fSelectionRect.GetOperation() != SelectionRect::Operation::NoOp;
        ApplyDecision(fController.OnMultiClick(
            event.button, event.clickCount,
            {.selectionActive = selectionActive,
             .multiFullScreen = fOwner.fPlatform.IsKeyPressed(LWS::KeyCode::Alt).value_or(false)}));
    }

    void ViewerMouseInput::CaptureLost()
    {
        // A host normally releases capture after button-up. Keep the pending click history in that case.
        // Losing capture while a button is still down interrupts the gesture and must reset all input state.
        if (fController.HasPressedButtons())
            Cancel();
    }

    void ViewerMouseInput::Cancel()
    {
        std::ignore = fOwner.fWindow.GetCanvasWindow().SetPointerLocked(false);
        fController.Reset();
        fMultiClick.Reset();
        fOwner.fContextMenuTimer.SetInterval(0);
        fOwner.fTimerNavigation.SetInterval(0);
    }

    int ViewerMouseInput::GetNavigationDirection() const
    {
        return fController.GetNavigationDirection();
    }
}  // namespace OIV
