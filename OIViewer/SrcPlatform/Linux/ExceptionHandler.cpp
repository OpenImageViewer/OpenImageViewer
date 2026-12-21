#include "ExceptionHandler.h"
#include <gtk/gtk.h>
#include <LLUtils/Emergency.h>
#include <LLUtils/ExceptionFormatter.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(OIV_TEST_EXCEPTION_PROCESS)
    #include <fcntl.h>
#endif
#include <iterator>
#include <string>
#include <spawn.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

extern char** environ;

namespace OIV
{
    namespace
    {
        constexpr char DialogArgument[] = "--oiv-internal-exception-dialog";
        constexpr char Fallback[]       = "OIViewer encountered an unhandled exception. Diagnostics are unavailable.\n";
        // Register synchronous faults and fatal resource/runtime failures. SIGINT, SIGTERM, SIGHUP, and SIGPIPE have
        // normal application-level meanings and must retain their default or existing handlers.
        constexpr int NativeSignals[] = {SIGSEGV, SIGBUS,  SIGILL,  SIGFPE,  SIGABRT,  SIGTRAP,
                                         SIGSYS,  SIGXCPU, SIGXFSZ, SIGQUIT, SIGSTKFLT};

        char* AppendUnsigned(char* output, std::uint64_t value, unsigned base) noexcept
        {
            constexpr char Digits[] = "0123456789abcdef";
            char reversed[2 * sizeof(value)]{};
            std::size_t count{};
            do
            {
                reversed[count++] = Digits[value % base];
                value /= base;
            } while (value != 0);
            while (count != 0)
                *output++ = reversed[--count];
            return output;
        }

        char* AppendText(char* output, const char* text) noexcept
        {
            while (*text != '\0')
                *output++ = *text++;
            return output;
        }

        const char* NativeName(int signalNumber) noexcept
        {
            switch (signalNumber)
            {
                case SIGSEGV:
                    return "Segmentation fault";
                case SIGBUS:
                    return "Bus error";
                case SIGILL:
                    return "Illegal instruction";
                case SIGFPE:
                    return "Arithmetic exception";
                case SIGABRT:
                    return "Aborted";
                case SIGTRAP:
                    return "Trace or breakpoint trap";
                case SIGSYS:
                    return "Bad system call";
                case SIGXCPU:
                    return "CPU time limit exceeded";
                case SIGXFSZ:
                    return "File size limit exceeded";
                case SIGQUIT:
                    return "Quit signal";
                case SIGSTKFLT:
                    return "Coprocessor stack fault";
                default:
                    return "Native exception";
            }
        }

        std::uintptr_t FaultingInstructionPointer(void* context) noexcept
        {
            if (context == nullptr)
                return 0;
#if defined(__x86_64__)
            return static_cast<std::uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__i386__)
            return static_cast<std::uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_EIP]);
#elif defined(__aarch64__)
            return static_cast<std::uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#elif defined(__arm__)
            return static_cast<std::uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.arm_pc);
#else
            return 0;
#endif
        }

        void ReportNativeSignal(int signalNumber, siginfo_t* info, void* context) noexcept
        {
            // LLUtils captures raw frame addresses before attempting optional DWARF source lookup.
            if (detail::TryBeginExceptionReport())
            {
                char message[192]{};
                auto* end = AppendText(message, NativeName(signalNumber));
                end       = AppendText(end, " (signal ");
                end       = AppendUnsigned(end, static_cast<unsigned>(signalNumber), 10);
                if (info != nullptr && (signalNumber == SIGSEGV || signalNumber == SIGBUS || signalNumber == SIGILL ||
                                        signalNumber == SIGFPE || signalNumber == SIGTRAP))
                {
                    end = AppendText(end, ") at address 0x");
                    end = AppendUnsigned(end, reinterpret_cast<std::uintptr_t>(info->si_addr), 16);
                }
                else
                {
                    end = AppendText(end, ")");
                }
                *end++                 = '\n';
                const auto instruction = FaultingInstructionPointer(context);
                if (instruction != 0)
                {
                    end    = AppendText(end, "Stack:\n at 0x");
                    end    = AppendUnsigned(end, instruction, 16);
                    *end++ = '\n';
                }
                *end = '\0';

                std::string report(message);
                try
                {
                    const auto stack = LLUtils::PlatformUtility::GetCallStack(1);
                    report += "Call stack:\n";
                    report += LLUtils::Exception::FormatStackTrace(stack);
                }
                catch (...)
                {
                    report += "Call stack: symbol lookup failed\n";
                }

                // The child execs before touching GTK, so the dialog does not inherit toolkit locks from the faulting
                // process. Keep UI work out of the handler and pass the completed diagnostic to the fresh process.
                const auto ignored = ::write(STDERR_FILENO, report.data(), report.size());
                (void) ignored;
                char* const arguments[] = {const_cast<char*>("/proc/self/exe"), const_cast<char*>(DialogArgument),
                                           report.data(), nullptr};
                const auto child        = ::fork();
                if (child == 0)
                {
                    ::execve("/proc/self/exe", arguments, environ);
                    ::_exit(EXIT_FAILURE);
                }
                if (child > 0)
                {
                    while (::waitpid(child, nullptr, 0) == -1 && errno == EINTR)
                    {
                    }
                }
            }

            // The dialog is informational. Restore default fatal handling so debuggers and core dumps still work.
            if (::raise(signalNumber) != 0)
                ::_exit(128 + signalNumber);
        }
    }  // namespace

    void detail::PresentExceptionReport(std::string_view message) noexcept
    {
        if (message.empty())
            message = Fallback;
        // Emergency owns file and stderr output. Each write is bounded, while the whole report and its
        // original view remain intact for the dialog. POSIX destinations concatenate the UTF-8 byte chunks.
        auto remaining = message;
        while (!remaining.empty())
        {
            const auto chunk = remaining.substr(0, LLUtils::EmergencyDetail::Emergency::MaxMessageBytes);
            LLUtils::EmergencyDetail::Emergency::Write(chunk);
            remaining.remove_prefix(chunk.size());
        }

        // A fatal error may come from a worker or from GTK itself. Re-exec into a fresh process so the
        // dialog owns its UI thread and inherits no toolkit locks. No shell or optional dialog utility is used.
        char* const arguments[] = {const_cast<char*>("/proc/self/exe"), const_cast<char*>(DialogArgument),
                                   const_cast<char*>(message.data()), nullptr};
        pid_t child{};
        if (posix_spawn(&child, "/proc/self/exe", nullptr, nullptr, arguments, environ) == 0)
        {
            while (waitpid(child, nullptr, 0) == -1 && errno == EINTR)
            {
            }
        }
    }

    std::optional<int> RunExceptionDialog(int argc, char* argv[])
    {
        if (argc != 3 || std::strcmp(argv[1], DialogArgument) != 0)
            return std::nullopt;
#if defined(OIV_TEST_EXCEPTION_PROCESS)
        if (const auto* marker = std::getenv("OIV_TEST_EXCEPTION_DIALOG_MARKER"))
        {
            const auto descriptor = ::open(marker, O_WRONLY | O_CREAT | O_APPEND, 0600);
            if (descriptor >= 0)
            {
                constexpr char DialogPresented = 'x';
                const auto ignored             = ::write(descriptor, &DialogPresented, sizeof(DialogPresented));
                (void) ignored;
                ::close(descriptor);
            }
            return EXIT_SUCCESS;
        }
#endif
        if (!gtk_init_check(nullptr, nullptr))
            return EXIT_FAILURE;  // The reporting parent has already written the diagnostic to stderr.

        GtkWidget* dialog = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                                   "%s", "OIViewer encountered an unhandled exception and must close.");
        gtk_window_set_title(GTK_WINDOW(dialog), "OIViewer - Unhandled exception");
        gtk_window_set_resizable(GTK_WINDOW(dialog), TRUE);

        // GtkMessageDialog's plain title bar omits window controls. This standalone dialog needs its own
        // draggable header and close button rather than relying on compositor-provided decorations.
        GtkWidget* header = gtk_header_bar_new();
        gtk_header_bar_set_title(GTK_HEADER_BAR(header), "OIViewer - Unhandled exception");
        gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
        gtk_header_bar_set_decoration_layout(GTK_HEADER_BAR(header), ":close");
        gtk_window_set_titlebar(GTK_WINDOW(dialog), header);

        GtkWidget* close = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
        gtk_widget_set_halign(gtk_widget_get_parent(close), GTK_ALIGN_END);

        // Reports can contain several nested stacks. Keep the message box usable on small displays.
        GtkWidget* details = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(details), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(details), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(details), GTK_WRAP_WORD_CHAR);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(details)), argv[2], -1);
        GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
        gtk_widget_set_size_request(scroll, 640, 280);
        gtk_container_add(GTK_CONTAINER(scroll), details);
        gtk_box_pack_start(GTK_BOX(gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog))), scroll, TRUE, TRUE,
                           0);
        gtk_widget_show_all(dialog);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        // The helper exits without another GTK iteration; send the unmap/destroy requests before disconnecting.
        gdk_display_flush(gdk_display_get_default());
        return EXIT_SUCCESS;
    }

    ExceptionRegistration::ExceptionRegistration() noexcept
        : fPreviousTerminate(std::set_terminate(detail::TerminateAfterException))
    {
        struct sigaction action{};
        action.sa_sigaction = ReportNativeSignal;
        action.sa_flags     = SA_SIGINFO | SA_RESETHAND;
        ::sigemptyset(&action.sa_mask);
        for (std::size_t index = 0; index < std::size(NativeSignals); ++index)
            fInstalledSignals[index] = ::sigaction(NativeSignals[index], &action, &fPreviousSignals[index]) == 0;
    }
    ExceptionRegistration::~ExceptionRegistration()
    {
        for (std::size_t index = 0; index < std::size(NativeSignals); ++index)
        {
            if (fInstalledSignals[index])
                ::sigaction(NativeSignals[index], &fPreviousSignals[index], nullptr);
        }
        std::set_terminate(fPreviousTerminate);
    }
}  // namespace OIV
