#include <LLUtils/Exception.h>
#include <LLUtils/ExceptionFormatter.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

namespace
{
#if defined(_MSC_VER)
    __declspec(noinline) LLUtils::Exception MakeSymbolProbeException()
#else
    __attribute__((noinline)) LLUtils::Exception MakeSymbolProbeException()
#endif
    {
        return {LLUtils::Exception::ErrorCode::RuntimeError, "symbol probe", "exception report symbol check", false,
                LLUtils::Exception::Mode::Exception, 0};
    }
}  // namespace

TEST_CASE("Exception reports resolve symbols in the dedicated symbol-enabled target", "[exception][symbols]")
{
    const auto error  = MakeSymbolProbeException();
    const auto& stack = error.GetDetails().stackTrace;
    REQUIRE_FALSE(stack.empty());

#if LLUTILS_PLATFORM == LLUTILS_PLATFORM_LINUX
    CHECK(std::any_of(stack.begin(), stack.end(), [](const auto& frame)
                      { return !frame.sourceFileName.empty() && frame.line != 0; }));
#elif LLUTILS_PLATFORM == LLUTILS_PLATFORM_WIN32
    CHECK(std::any_of(stack.begin(), stack.end(), [](const auto& frame) { return !frame.name.empty(); }));
#endif

    const auto report = LLUtils::FormatException(error.GetDetails());
    CHECK(report.find("Stack:\n") != std::string::npos);
#if LLUTILS_PLATFORM == LLUTILS_PLATFORM_LINUX
    CHECK(report.find("TestExceptionSymbols.cpp:") != std::string::npos);
#elif LLUTILS_PLATFORM == LLUTILS_PLATFORM_WIN32
    CHECK(report.find("MakeSymbolProbeException") != std::string::npos);
#endif
}
