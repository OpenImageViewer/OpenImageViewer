#pragma once

#include <LLUtils/StringDefs.h>

#include <OIVAppCore/FolderFileList.h>
#include <OIVAppCore/BrowseResidencyController.h>
#include <OIVAppCore/ImageResidencyCache.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace OIV
{
    class BrowseSessionController
    {
      public:

        using CurrentImageReadyCallback = BrowseResidencyController::CurrentImageReadyCallback;

        struct BrowseCandidateCompletion
        {
            std::uint64_t generation         = 0;
            FolderFileList::index_type index = FolderFileList::IndexStart;
            LLUtils::native_string_type fileName;
            IMCodec::ImageSharedPtr image;
            bool folderLoad = false;
            LLUtils::OperationId operationId;
        };

        enum class BrowseSessionAction
        {
            Ignore,
            DisplayImage,
            ShowFailure,
            CurrentFileRemoved,
            CurrentFileUnsupportedRename
        };

        struct BrowseSessionResult
        {
            BrowseSessionAction action = BrowseSessionAction::Ignore;
            LLUtils::native_string_type fileName;
            IMCodec::ImageSharedPtr image;
        };

        using CandidateImageReadyCallback = std::function<void(const BrowseCandidateCompletion&)>;

        BrowseSessionController(IFileWatcher* fileWatcher, FileSorter* fileSorter,
                                const FolderFileList::hashset_type& knownFileTypesSet,
                                FolderFileList::string_type knownFileTypes, ImageResidencyCache& imageResidency,
                                CurrentImageReadyCallback currentImageReadyCallback,
                                CandidateImageReadyCallback candidateImageReadyCallback = {});
        ~BrowseSessionController();

        FolderFileList& GetFolderFileList();
        const FolderFileList& GetFolderFileList() const;

        void SortFolderFileList();
        void BeginDirectOpen(const LLUtils::native_string_type& normalizedFilePath);
        NavigationResult CommitCurrentFile(const LLUtils::native_string_type& absoluteFilePath,
                                           bool refreshResidency = true);
        void BeginInitialFolderIndex(const LLUtils::native_string_type& file, const LLUtils::native_string_type& folder);
        // Discards late scan results; the session-owned worker may still finish its enumeration.
        void DiscardInitialFolderIndexResult() { fInitialFolderIndexPending = false; }
        bool IsInitialFolderIndexPending() const { return fInitialFolderIndexPending; }
        bool CompleteInitialFolderIndex(FolderFileList::Snapshot snapshot, const FileSorter& scanOrder);
        bool RequestInitialFolderImage();
        void PrefetchCurrentFolder();
        void InvalidateCurrent();
        bool JumpFiles(FolderFileList::index_type step);
        bool NavigateToIndex(FolderFileList::index_type index);
        // Removes a caller-verified missing path without rescanning the folder.
        BrowseSessionResult RemoveMissingFile(const LLUtils::native_string_type& fileName);
        // Called after a successful deletion or a current-file removal notification.
        // Removes the entry and requests its successor, or its predecessor at the end of the list.
        bool RequestRemovedFileReplacement(const LLUtils::native_string_type& fileName);
        bool RequestFolderLoadResidency(const LLUtils::native_string_type& folderPath);
        bool IsCurrentFile(const LLUtils::native_string_type& fileName) const;
        const LLUtils::native_string_type& GetCommittedCurrentFile() const;
        IFileWatcher::FolderID GetActiveFolderID() const;
        BrowseSessionResult OnFileChanged(const IFileWatcher::FileChangedEventArgs& fileChangedEventArgs,
                                          bool refreshResidency = true);
        BrowseSessionResult OnFolderOpenCandidateReady(const BrowseCandidateCompletion& completion);
        BrowseSessionResult OnBrowseCandidateReady(const BrowseCandidateCompletion& completion);
        void RequestCurrentFileReload();
        void RequestFolderReload();

      private:

        struct PendingBrowseRequest
        {
            // Requested state is validated here; FolderFileList's current index remains the visible decoded image until
            // a candidate succeeds.
            bool active     = false;
            bool folderLoad = false;
            LLUtils::OperationId operationId;
            // Async candidates carry this generation so completions from older requests are ignored.
            std::uint64_t generation                          = 0;
            FolderFileList::index_type requestedIndex         = FolderFileList::IndexStart;
            FolderFileList::index_type originalRequestedIndex = FolderFileList::IndexStart;
            int direction                                     = 0;
            LLUtils::native_string_type requestedFile;
            LLUtils::native_string_type originalRequestedFile;
            LLUtils::native_string_type folderPath;
            FolderFileList::list_string_type files;
        };

        void OnFileIndexChanged(FolderFileList::index_type current, FolderFileList::index_type previous);
        void WatchFolder(const LLUtils::native_string_type& folderPath);
        void RemoveActiveFolderWatch();
        bool StartPendingBrowseRequest(LLUtils::native_string_type folderPath, FolderFileList::list_string_type files,
                                       FolderFileList::index_type requestedIndex, int direction, bool folderLoad);
        void RequestPendingCandidate();
        bool IsPendingCandidateCompletion(const BrowseCandidateCompletion& completion) const;
        BrowseSessionResult OnPendingCandidateReady(const BrowseCandidateCompletion& completion,
                                                    bool expectedFolderLoad);
        BrowseSessionResult AcceptPendingCandidate(const BrowseCandidateCompletion& completion);
        BrowseSessionResult AdvancePendingCandidateAfterFailure();
        bool IsPendingIndexValid(FolderFileList::index_type index) const;
        bool HasCommittedFolderRepresentation() const;
        void ClearPendingBrowseRequest();

        IFileWatcher* fFileWatcher{};
        IFileWatcher::FolderID fActiveFolderID{};
        LLUtils::native_string_type fActiveWatchedFolder;
        LLUtils::native_string_type fCommittedCurrentFile;
        std::unique_ptr<FolderFileList> fFolderFileList;
        CurrentImageReadyCallback fCurrentImageReadyCallback;
        CandidateImageReadyCallback fCandidateImageReadyCallback;
        PendingBrowseRequest fPendingBrowseRequest;
        std::uint64_t fNextPendingGeneration         = 0;
        bool fSuppressFileIndexChanged               = false;
        bool fInitialFolderIndexPending              = false;
        FolderFileList::index_type fRemovedFileIndex = FolderFileList::IndexStart;
        LLUtils::native_string_type fRemovedFile;
        BrowseResidencyController fBrowseResidencyController;
    };
}  // namespace OIV
