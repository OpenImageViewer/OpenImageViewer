#include <LLUtils/StringDefs.h>
#include <OIVAppCore/FolderFileList.h>

#include <LLUtils/Exception.h>
#include <LLUtils/StringUtility.h>

#include <algorithm>
#include <filesystem>
namespace OIV
{
    FolderFileList::FolderFileList(FileSorter* fileSorter, const hashset_type& knownFileTypesSet,
                                   string_type knownfileTypes, OnFileIndexChangedCallbackType callback)
        : fFileSorter(fileSorter), fKnownFileTypesSet(knownFileTypesSet), fKnownFileTypes(knownfileTypes),
          fOnFileIndexChangedCallback(callback)
    {
    }

    void FolderFileList::Sort(const string_type& currentFile)
    {
        fFileSorter->Sort(fListFiles);
        (void) SetCurrentIndexByElementName(currentFile);
    }

    void FolderFileList::Reload(const string_type& currentFile)
    {
        fListFiles = GetSupportedFolderFileListInFolder(fCurrentFolder);
        UpdateEntryIndex(currentFile);
    }

    const FolderFileList::string_type& FolderFileList::GetCurrentItemName() const
    {
        if (fListFiles.empty() || fCurrentEntryIndex == IndexStart || fCurrentEntryIndex == IndexEnd)
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "No current item");

        return fListFiles.at(fCurrentEntryIndex);
    }

    size_t FolderFileList::GetSize() const
    {
        return fListFiles.size();
    }

    FolderFileList::Snapshot FolderFileList::CreateSnapshot() const
    {
        return Snapshot{fCurrentFolder, fListFiles, fCurrentEntryIndex};
    }

    NavigationResult FolderFileList::SetCurrentIndexByElementName(const string_type& element)
    {
        list_string_type::iterator it = std::find(fListFiles.begin(), fListFiles.end(), element);

        if (it != fListFiles.end())
            return SetCurrentIndex(std::distance(fListFiles.begin(), it));

        return std::unexpected(NavigationError::OutOfRange);
    }

    FolderFileList::index_type FolderFileList::GetCurrentIndex() const
    {
        return fCurrentEntryIndex;
    }

    bool FolderFileList::IsIndexValid(index_type index) const
    {
        return (index >= 0 && index < static_cast<index_type>(fListFiles.size()));
    }

    NavigationResult FolderFileList::SetCurrentIndex(index_type index)
    {
        if (fListFiles.empty())
            return std::unexpected(NavigationError::EmptyData);

        const index_type previousIndex = fCurrentEntryIndex;

        if (IsMarkerIndex(index) == true)
            index = GetIndexFromMarker(index);

        if (IsIndexValid(index) == true)
        {
            fCurrentEntryIndex = index;

            if (fOnFileIndexChangedCallback != nullptr && previousIndex != fCurrentEntryIndex)
                fOnFileIndexChangedCallback(fCurrentEntryIndex, previousIndex);

            return {};
        }
        else
        {
            return std::unexpected(NavigationError::OutOfRange);
        }
    }
    bool FolderFileList::IsMarkerIndex(index_type index) const
    {
        return index == IndexStart || index == IndexEnd;
    }

    FolderFileList::index_type FolderFileList::GetIndexFromMarker(index_type marker) const
    {
        if (marker == IndexStart)
            return 0;
        else if (marker == IndexEnd)
            return static_cast<index_type>(fListFiles.size() - 1);
        else
            return marker;
    }

    const FolderFileList::string_type& FolderFileList::GetFolder() const
    {
        return fCurrentFolder;
    }

    void FolderFileList::SetFolder(const string_type& folder, list_string_type&& initialFolderFileList,
                                   const string_type& currentFile)
    {
        using namespace std::filesystem;

        const LLUtils::native_string_type absoluteFolderPath = LLUtils::FileSystemHelper::ResolveFullPath(folder);

        if (absoluteFolderPath != fCurrentFolder)
        {
            fCurrentFolder = absoluteFolderPath;

            if (initialFolderFileList.empty() == false)
            {
                fListFiles = std::move(initialFolderFileList);
                fFileSorter->Sort(fListFiles);
            }
            else
            {
                LoadFilesInFolder();
            }
        }

        UpdateEntryIndex(currentFile);
    }

    void FolderFileList::SetScannedFolder(Snapshot snapshot, const FileSorter& scanOrder, const string_type& currentFile)
    {
        if (scanOrder.GetSortType() != fFileSorter->GetSortType() ||
            scanOrder.GetActiveSortDirection() != fFileSorter->GetActiveSortDirection())
            fFileSorter->Sort(snapshot.files);
        fCurrentFolder = std::move(snapshot.folderPath);
        fListFiles = std::move(snapshot.files);
        UpdateEntryIndex(currentFile);
    }

    void FolderFileList::UpdateEntryIndex(const string_type& currentFile)
    {
        auto itCurrentFile = std::lower_bound(fListFiles.begin(), fListFiles.end(), currentFile, *fFileSorter);

        if (itCurrentFile != fListFiles.end() && *itCurrentFile == currentFile)
            fCurrentEntryIndex = std::distance(fListFiles.begin(), itCurrentFile);
        else
            InvalidateCurrentIndex();
    }

    FolderFileList::string_type FolderFileList::GetElementNameFromIndex(index_type index) const
    {
        auto actualIndex = GetIndexFromMarker(index);
        if (IsIndexValid(actualIndex) == true)
            return fListFiles.at(actualIndex);
        else
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::LogicError, "Index is out of range");
    }

    void FolderFileList::LoadFilesInFolder()
    {
        using namespace std::filesystem;

        auto fileList = GetSupportedFolderFileListInFolder(fCurrentFolder);
        // File is loaded from a different folder then the active one.
        std::swap(fListFiles, fileList);
    }

    FolderFileList::list_string_type FolderFileList::GetSupportedFolderFileListInFolder(
        const FolderFileList::string_type& folderPath)
    {
        FolderFileList::list_string_type fileList;

        if (std::filesystem::is_directory(folderPath))
        {
            LLUtils::FileSystemHelper::FindFiles(fileList, folderPath, fKnownFileTypes, false, false);
            fFileSorter->Sort(fileList);
        }
        else
        {
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Not a folder");
        }

        return fileList;
    }

    void FolderFileList::InvalidateCurrentIndex()
    {
        fCurrentEntryIndex = IndexStart;
    }

    bool FolderFileList::IsSupportedFileType(const string_type& filePath) const
    {
        LLUtils::native_string_type extension = LLUtils::StringUtility::ToLower(
            std::filesystem::path(filePath).extension().native());

        LLUtils::native_string_view sv(extension);
        if (sv.empty() == false)
            sv = sv.substr(1);

        return fKnownFileTypesSet.contains(sv.data());
    }

    void FolderFileList::UpdateFolderFileList(IFileWatcher::FileChangedOp fileOp,
                                              const LLUtils::native_string_type& filePath,
                                              const LLUtils::native_string_type& filePath2,
                                              const string_type& currentFile)
    {
        // Remove and rename events erase by iterator; copying the old path before erasing only adds string work.
        bool shouldUpdateIndex = false;
        switch (fileOp)
        {
            case IFileWatcher::FileChangedOp::Add:
            {
                // Add file to list only if it's a known file type
                if (IsSupportedFileType(filePath))
                {
                    // TODO: add file sorted
                    const auto [first, last] = std::equal_range(fListFiles.begin(), fListFiles.end(), filePath, *fFileSorter);
                    if (std::find(first, last, filePath) == last)
                    {
                        fListFiles.insert(first, filePath);
                        shouldUpdateIndex = true;
                    }
                }
            }
            break;

            case IFileWatcher::FileChangedOp::Remove:
            {
                auto it = std::find(fListFiles.begin(), fListFiles.end(), filePath);
                if (it != fListFiles.end())
                {
                    fListFiles.erase(it);
                    shouldUpdateIndex = true;
                }
            }
            break;
            case IFileWatcher::FileChangedOp::Rename:
            {
                auto it = std::find(fListFiles.begin(), fListFiles.end(), filePath);
                if (it != fListFiles.end())
                {
                    fListFiles.erase(it);
                    shouldUpdateIndex = true;
                }

                if (IsSupportedFileType(filePath2))
                {
                    const auto [first, last] = std::equal_range(fListFiles.begin(), fListFiles.end(), filePath2, *fFileSorter);
                    if (std::find(first, last, filePath2) == last)
                    {
                        fListFiles.insert(first, filePath2);
                        shouldUpdateIndex = true;
                    }
                }
            }

            break;

            case IFileWatcher::FileChangedOp::Modified:
            case IFileWatcher::FileChangedOp::None:
            case IFileWatcher::FileChangedOp::WatchedFolderRemoved:
                break;
        }

        if (shouldUpdateIndex)
            UpdateEntryIndex(currentFile);
    }

}  // namespace OIV
