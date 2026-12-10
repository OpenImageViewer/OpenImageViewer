#pragma once

#include <LLUtils/StringDefs.h>
#include <LLUtils/Exception.h>
#include <LLUtils/StringUtility.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
namespace OIV
{
    class FileSorter
    {
      public:

        enum class SortType
        {
            Name,
            Date,
            Extension,
            Count

        };

        enum class SortDirection
        {
            Ascending,
            Descending
        };

      private:

        struct FileNameSorter
        {
            bool operator()(const LLUtils::native_string_type& A, const LLUtils::native_string_type& B,
                            SortDirection direction) const
            {
                using namespace LLUtils;
                using path = std::filesystem::path;
                path aPath(StringUtility::ToLower(A));
                LLUtils::native_string_type aName = aPath.stem();
                LLUtils::native_string_type aExt  = aPath.extension();

                path bPath(StringUtility::ToLower(B));
                LLUtils::native_string_type bName = bPath.stem();
                LLUtils::native_string_type bExt  = bPath.extension();

                return direction == SortDirection::Ascending ? (aName < bName || ((aName == bName) && aExt < bExt))
                                                             : bName < aName || ((bName == aName) && bExt < aExt);
            }
        } fFileNameSorter;

        struct FileExtensionSorter
        {
            bool operator()(const LLUtils::native_string_type& A, const LLUtils::native_string_type& B,
                            SortDirection direction) const
            {
                using namespace LLUtils;
                using path = std::filesystem::path;
                path aPath(StringUtility::ToLower(A));
                LLUtils::native_string_type aName = aPath.stem();
                LLUtils::native_string_type aExt  = aPath.extension();

                path bPath(StringUtility::ToLower(B));
                LLUtils::native_string_type bName = bPath.stem();
                LLUtils::native_string_type bExt  = bPath.extension();

                return direction == SortDirection::Ascending ? (aExt < bExt || ((aExt == bExt) && aName < bName))
                                                             : bExt < aExt || ((bExt == aExt) && bName < aName);
            }
        } fFileExtensionSorter;

        struct FileDateSorter
        {
            bool operator()(const LLUtils::native_string_type& A, const LLUtils::native_string_type& B,
                            SortDirection direction) const
            {
                // TODO(perf/correctness): Define unreadable-file ordering and align watcher insertion before caching
                // dates; the current pairwise path fallback can violate a consistent ordering across three files.
                std::error_code errorA;
                std::error_code errorB;
                const auto timeA = std::filesystem::last_write_time(A, errorA);
                const auto timeB = std::filesystem::last_write_time(B, errorB);
                if (errorA || errorB)
                    return direction == SortDirection::Ascending ? A < B : B < A;

                return direction == SortDirection::Ascending ? timeA < timeB : timeB < timeA;
            }
        } fFileDateSorter;

      public:

        bool operator()(const LLUtils::native_string_type& A, const LLUtils::native_string_type& B) const
        {
            switch (fSortType)
            {
                case SortType::Date:
                    return fFileDateSorter(A, B, GetActiveSortDirection());
                    break;
                case SortType::Name:
                    return fFileNameSorter(A, B, GetActiveSortDirection());
                    break;
                case SortType::Extension:
                    return fFileExtensionSorter(A, B, GetActiveSortDirection());
                default:
                    LL_EXCEPTION_UNEXPECTED_VALUE;
                    break;
            }
        }

        void SetSortType(SortType sortType) { fSortType = sortType; }

        SortType GetSortType() const { return fSortType; }

        SortDirection GetActiveSortDirection() const { return fSortDirection[static_cast<size_t>(fSortType)]; }

        void SetSortDirection(SortType sortType, SortDirection sortDirection)
        {
            fSortDirection[static_cast<size_t>(sortType)] = sortDirection;
        }

        void SetActiveSortDirection(SortDirection sortDirection) { SetSortDirection(fSortType, sortDirection); }

        void Sort(LLUtils::ListString<LLUtils::native_string_type>& files) const
        {
            if (fSortType == SortType::Date)
            {
                std::sort(files.begin(), files.end(), *this);
                return;
            }

            struct SortKey
            {
                size_t index;
                LLUtils::native_string_type stem;
                LLUtils::native_string_type extension;
            };

            std::vector<SortKey> keys;
            keys.reserve(files.size());
            for (size_t i = 0; i < files.size(); ++i)
            {
                const std::filesystem::path lowerPath{LLUtils::StringUtility::ToLower(files[i])};
                keys.push_back({i, lowerPath.stem().native(), lowerPath.extension().native()});
            }

            const auto direction = GetActiveSortDirection();
            // Name and extension sorts parse and lowercase paths in every comparison; cache those keys once per file.
            std::sort(keys.begin(), keys.end(), [this, direction](const SortKey& a, const SortKey& b)
            {
                if (fSortType == SortType::Name)
                    return direction == SortDirection::Ascending
                               ? a.stem < b.stem || (a.stem == b.stem && a.extension < b.extension)
                               : b.stem < a.stem || (b.stem == a.stem && b.extension < a.extension);
                return direction == SortDirection::Ascending
                           ? a.extension < b.extension || (a.extension == b.extension && a.stem < b.stem)
                           : b.extension < a.extension || (b.extension == a.extension && b.stem < a.stem);
            });

            LLUtils::ListString<LLUtils::native_string_type> sortedFiles;
            sortedFiles.reserve(files.size());
            for (const auto& key : keys)
                sortedFiles.push_back(std::move(files[key.index]));
            files.swap(sortedFiles);
        }

      private:

        SortType fSortType = SortType::Name;
        std::array<SortDirection, static_cast<size_t>(SortType::Count)> fSortDirection{SortDirection::Ascending,
                                                                                       SortDirection::Descending,
                                                                                       SortDirection::Ascending};
    };
}  // namespace OIV
