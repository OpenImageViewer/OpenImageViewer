#include <catch2/catch_test_macros.hpp>

#include "ThumbnailFileIndex.h"

#include <cstddef>
#include <map>
#include <vector>

namespace
{
    struct CountedPath
    {
        int value{};
        static inline int equalityChecks{};

        friend bool operator==(const CountedPath& left, const CountedPath& right)
        {
            ++equalityChecks;
            return left.value == right.value;
        }

        friend auto operator<=>(const CountedPath&, const CountedPath&) = default;
    };
}

TEST_CASE("Thumbnail completion uses the queued index and recovers from stale indices",
          "[oiviewer][thumbnail][performance]")
{
    std::vector<CountedPath> files;
    files.reserve(10000);
    std::map<CountedPath, std::size_t> tasks;
    for (int index = 0; index < 10000; ++index)
    {
        files.push_back({index});
        tasks.emplace(CountedPath{index}, static_cast<std::size_t>(index));
    }

    CountedPath::equalityChecks = 0;
    CHECK(OIV::detail::FindThumbnailFileIndex(files, CountedPath{9999}, tasks) == 9999);
    CHECK(CountedPath::equalityChecks <= 1);

    files.insert(files.begin(), CountedPath{-1});
    tasks[CountedPath{9999}] = 9999;
    CountedPath::equalityChecks = 0;
    CHECK(OIV::detail::FindThumbnailFileIndex(files, CountedPath{9999}, tasks) == 10000);
    CHECK(CountedPath::equalityChecks > 1);
}
