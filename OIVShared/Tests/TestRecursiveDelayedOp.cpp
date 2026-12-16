#include <catch2/catch_test_macros.hpp>

#include <OIVShared/RecursiveDelayOp.h>
#include <stdexcept>

TEST_CASE("RecursiveDelayedOp delays callbacks until the outer operation ends", "[Shared]")
{
    int callbackCount = 0;
    OIV::RecursiveDelayedOp operation([&]() { ++callbackCount; });

    operation.Begin();
    operation.Begin();
    operation.End();
    REQUIRE(callbackCount == 0);

    operation.End();
    REQUIRE(callbackCount == 1);

    operation.Begin();
    operation.End(false);
    REQUIRE(callbackCount == 1);
}

TEST_CASE("A failed refresh batch does not suppress future refreshes", "[Shared]")
{
    int callbacks = 0;
    OIV::RecursiveDelayedOp operation([&] { ++callbacks; });
    REQUIRE_THROWS_AS(operation.Run([&]
    {
        operation.Queue();
        throw std::runtime_error("Layout failed");
    }, false), std::runtime_error);
    CHECK(callbacks == 0);
    operation.Queue();
    CHECK(callbacks == 1);
}
