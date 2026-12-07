#include <LWS/Platform.hpp>
#include <LWS/Window.hpp>
#include <LWS/Win32/Platform.hpp>
#include <LWS/Win32/WindowExtensions.hpp>

#include <Windows.h>
#include <CommCtrl.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace
{
    struct Probe
    {
        std::ofstream log{"first-show-probe.log", std::ios::trunc};
        std::chrono::steady_clock::time_point start{std::chrono::steady_clock::now()};
        UINT delayedMessage{WM_NCPAINT};
        DWORD delayMilliseconds{};
        bool delayBefore{};
        bool delayApplied{};

        void Log(const char* phase, UINT message)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start);
            log << elapsed.count() << " us  " << phase << "  " << MessageName(message) << '\n';
            log.flush();
        }

        static const char* MessageName(UINT message)
        {
            switch (message)
            {
                case WM_SHOWWINDOW:
                    return "WM_SHOWWINDOW";
                case WM_WINDOWPOSCHANGING:
                    return "WM_WINDOWPOSCHANGING";
                case WM_WINDOWPOSCHANGED:
                    return "WM_WINDOWPOSCHANGED";
                case WM_NCCALCSIZE:
                    return "WM_NCCALCSIZE";
                case WM_NCPAINT:
                    return "WM_NCPAINT";
                case WM_ERASEBKGND:
                    return "WM_ERASEBKGND";
                case WM_PAINT:
                    return "WM_PAINT";
                case WM_PRINTCLIENT:
                    return "WM_PRINTCLIENT";
                default:
                    return nullptr;
            }
        }

        void ApplyDelay(UINT message, const char* name, const char* phase)
        {
            if (message == delayedMessage && delayMilliseconds != 0 && !delayApplied)
            {
                delayApplied = true;
                log << "Pausing " << delayMilliseconds << " ms " << phase << ' ' << name << '\n';
                log.flush();
                Sleep(delayMilliseconds);
            }
        }
    };

    LRESULT CALLBACK ObserveWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId,
                                          DWORD_PTR reference)
    {
        auto& probe            = *reinterpret_cast<Probe*>(reference);
        const char* const name = Probe::MessageName(message);
        if (name != nullptr)
            probe.Log("begin", message);
        if (name != nullptr && probe.delayBefore)
            probe.ApplyDelay(message, name, "before");

        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);

        if (name != nullptr)
        {
            probe.Log("end", message);
            if (!probe.delayBefore)
                probe.ApplyDelay(message, name, "after");
        }
        if (message == WM_NCDESTROY)
            RemoveWindowSubclass(window, ObserveWindowMessage, subclassId);
        return result;
    }

    UINT ParseMessage(std::string_view name)
    {
        if (name == "WM_SHOWWINDOW")
            return WM_SHOWWINDOW;
        if (name == "WM_WINDOWPOSCHANGING")
            return WM_WINDOWPOSCHANGING;
        if (name == "WM_NCPAINT")
            return WM_NCPAINT;
        if (name == "WM_PAINT")
            return WM_PAINT;
        if (name == "WM_ERASEBKGND")
            return WM_ERASEBKGND;
        if (name == "WM_NCCALCSIZE")
            return WM_NCCALCSIZE;
        if (name == "WM_WINDOWPOSCHANGED")
            return WM_WINDOWPOSCHANGED;
        return 0;
    }
}  // namespace

int main(int argc, char** argv)
{
    Probe probe;
    const bool waitForDebugger = argc > 1 && std::string_view(argv[1]) == "--wait-for-debugger";
    const int optionsStart     = waitForDebugger ? 2 : 1;
    if (!probe.log)
    {
        std::cerr << "Cannot create first-show-probe.log\n";
        return 1;
    }
    if (argc - optionsStart != 0 && argc - optionsStart != 3)
    {
        std::cerr << "Usage: lws_first_show_probe [--wait-for-debugger] [--delay|--delay-before "
                     "WM_SHOWWINDOW|WM_WINDOWPOSCHANGING|WM_NCPAINT|WM_PAINT|WM_ERASEBKGND|WM_NCCALCSIZE|"
                     "WM_WINDOWPOSCHANGED milliseconds]\n";
        return 2;
    }
    if (argc - optionsStart == 3)
    {
        probe.delayedMessage = ParseMessage(argv[optionsStart + 1]);
        try
        {
            probe.delayMilliseconds = static_cast<DWORD>(std::stoul(argv[optionsStart + 2]));
        }
        catch (...)
        {
            probe.delayMilliseconds = 0;
        }
        const std::string_view timing(argv[optionsStart]);
        probe.delayBefore = timing == "--delay-before";
        if ((timing != "--delay" && !probe.delayBefore) || probe.delayedMessage == 0 || probe.delayMilliseconds == 0)
        {
            std::cerr << "Invalid delay. Use a supported WM_* message and a positive millisecond count.\n";
            return 2;
        }
    }

    if (waitForDebugger)
    {
        std::cout << "Attach a debugger to PID " << GetCurrentProcessId() << "; waiting before window creation.\n";
        std::cout.flush();
        while (!IsDebuggerPresent())
            Sleep(50);
        DebugBreak();
    }

    if (LWS::Win32::BootstrapProcess() != LWS::Result::Success)
        return 1;
    LWS::PlatformContext platform;
    if (platform.Init({.backend = LWS::BackendId::Win32}) != LWS::Result::Success)
        return 1;

    LWS::Window window(platform);
    auto connection = window.Listen(
        [&](const LWS::AnyEvent& event)
        {
            if (std::holds_alternative<LWS::EventWindowDestroyed>(event))
                platform.RequestQuit();
            return LWS::EventResponse::Unhandled;
        });
    const LWS::WindowConfig config{
        .title      = LWS::string_type(L"LWS first-show probe"),
        .clientSize = {800, 500},
        .styles     = LWS::WindowStyle::Caption | LWS::WindowStyle::CloseButton | LWS::WindowStyle::ResizableBorder,
        .backgroundColor = LLUtils::Color(255, 0, 255),
        .visible         = false,
    };
    if (!connection || window.Create(config) != LWS::Result::Success)
        return 1;

    const auto handle = LWS::Win32::GetHwnd(window);
    if (!handle || !SetWindowSubclass(*handle, ObserveWindowMessage, 1, reinterpret_cast<DWORD_PTR>(&probe)))
        return 1;

    probe.Log("call SetVisible(true)", WM_SHOWWINDOW);
    if (window.SetVisible(true) != LWS::Result::Success)
        return 1;
    probe.Log("SetVisible(true) returned", WM_SHOWWINDOW);
    std::cout << "Logging Win32 show/paint messages to first-show-probe.log. Close the window to exit.\n";
    if (probe.delayMilliseconds != 0)
        std::cout << "Delaying " << probe.delayMilliseconds << " ms " << (probe.delayBefore ? "before" : "after")
                  << " the selected message.\n";

    const auto loopResult = platform.RunMessageLoop();
    std::ignore           = window.Destroy();
    return loopResult == LWS::LoopResult::Failed ? 1 : 0;
}
