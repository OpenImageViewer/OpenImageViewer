#pragma once

#include <algorithm>
#include <optional>
#include <ranges>

namespace OIV::detail
{
    template <typename Files, typename Path, typename Tasks>
    std::optional<std::size_t> FindThumbnailFileIndex(const Files& files, const Path& file, const Tasks& tasks)
    {
        if (const auto task = tasks.find(file); task != tasks.end() && task->second < files.size() &&
            files[task->second] == file)
            return task->second;

        const auto fileIt = std::ranges::find(files, file);
        if (fileIt == files.end())
            return std::nullopt;
        return static_cast<std::size_t>(fileIt - files.begin());
    }
}  // namespace OIV::detail
