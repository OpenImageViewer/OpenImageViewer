#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
    struct ChildReport
    {
        int status{};
        std::string standardError;
        std::size_t dialogs{};
    };

    ChildReport RunFailureProcess(const char* scenario)
    {
        const auto* executable = std::getenv("OIV_TEST_EXCEPTION_PROCESS");
        REQUIRE(executable != nullptr);
        const auto marker  = std::filesystem::temp_directory_path() /
                             ("oiv-exception-dialogs-" + std::to_string(getpid()) + "-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        int output[2]{};
        REQUIRE(::pipe(output) == 0);
        const auto child = ::fork();
        REQUIRE(child >= 0);
        if (child == 0)
        {
            ::close(output[0]);
            if (::dup2(output[1], STDERR_FILENO) < 0 ||
                ::setenv("OIV_TEST_EXCEPTION_DIALOG_MARKER", marker.c_str(), 1) != 0)
                ::_exit(126);
            ::close(output[1]);
            ::execl(executable, executable, scenario, nullptr);
            ::_exit(127);
        }

        ::close(output[1]);
        ChildReport result;
        std::array<char, 4096> buffer{};
        ssize_t count{};
        while ((count = ::read(output[0], buffer.data(), buffer.size())) > 0)
            result.standardError.append(buffer.data(), static_cast<std::size_t>(count));
        ::close(output[0]);
        REQUIRE(::waitpid(child, &result.status, 0) == child);

        std::ifstream dialogs(marker, std::ios::binary);
        result.dialogs = static_cast<std::size_t>(
            std::ranges::distance(std::istreambuf_iterator<char>(dialogs), std::istreambuf_iterator<char>()));
        std::error_code ignored;
        std::filesystem::remove(marker, ignored);
        return result;
    }
}  // namespace

TEST_CASE("Linux native crash reports include the faulting stack frame", "[exception][native]")
{
    const auto report = RunFailureProcess("native-fault");
    REQUIRE(WIFSIGNALED(report.status));
    CHECK(WTERMSIG(report.status) == SIGSEGV);
    CHECK(report.standardError.find("Stack:\n at 0x") != std::string::npos);
    CHECK(report.dialogs == 1);
}

TEST_CASE("Linux native crash reports include the full symbolized call stack", "[exception][native][symbols]")
{
    const auto report = RunFailureProcess("native-call-stack");
    REQUIRE(WIFSIGNALED(report.status));
    CHECK(WTERMSIG(report.status) == SIGSEGV);
    CHECK(report.standardError.find("NativeFaultMiddle") != std::string::npos);
    CHECK(report.standardError.find("NativeFaultRoot") != std::string::npos);
}

TEST_CASE("Linux C++ termination presents only one exception dialog", "[exception][native]")
{
    const auto report = RunFailureProcess("noexcept");
    REQUIRE(WIFSIGNALED(report.status));
    CHECK(WTERMSIG(report.status) == SIGABRT);
    CHECK(report.dialogs == 1);
}
