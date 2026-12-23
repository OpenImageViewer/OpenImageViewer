#include "ImageBitmap.h"
#include <LLUtils/Thread.h>
#include <algorithm>
#include <array>
#include <iomanip>
#include <filesystem>
#include <fstream>
#include <thread>
#include <future>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <unordered_set>

#include "ThumbnailFileIndex.h"
#include "HandledException.h"
#include "Viewer.h"

#include <Version.h>
#include <LWS/TextClipboard.hpp>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <LWS/Win32/WindowExtensions.hpp>
#endif

#include <LLUtils/Exception.h>
#include <LLUtils/FileHelper.h>
#include <LLUtils/PlatformUtility.h>
#include <LLUtils/StringUtility.h>
#include <LLUtils/FileSystemHelper.h>
#include <LLUtils/Rect.h>

#include <OIVAppCore/OIVHelper.h>
#include "Helpers/ClipboardSetup.h"
#include <OIVAppCore/MessageFormatter.h>
#include <OIVAppCore/MessageHelper.h>
#include <OIVAppCore/ShellIntegrationHelper.h>
#include "Helpers/ShellCommandHandler.h"

#include <ImageProcessing/TextRasterizer.h>
#include <ImageUtil/ImageUtil.h>
#include "VirtualStatusBar.h"
#include "MonitorProvider.h"

#include "Globals.h"
#include "WindowPlacement.h"
#include <OIVAppCore/ConfigurationLoader.h>
#include "CommandRegistry.h"
#include <OIVAppCore/ColorCorrectionCommandPolicy.h>
#include <OIVAppCore/FileChangePolicy.h>
#include <OIVAppCore/FrameLimiterPolicy.h>
#include <OIVAppCore/ImageEditPolicy.h>
#include <OIVAppCore/ImageFormatCatalogPolicy.h>
#include <OIVAppCore/ImageLoadPresentationPolicy.h>
#include <OIVAppCore/ImageTransformCommandPolicy.h>
#include <OIVAppCore/InputGesturePolicy.h>
#include <OIVAppCore/SelectionWorkflowPolicy.h>
#include <OIVAppCore/SequencerPolicy.h>
#include <OIVAppCore/SortCommandPolicy.h>
#include <OIVAppCore/SubImagePolicy.h>
#include <OIVAppCore/ViewActionController.h>
#include <OIVAppCore/ViewCommandPolicy.h>
#include <OIVAppCore/ViewerPresentationPolicy.h>
#include <OIVAppCore/ViewerCompletion.h>

namespace OIV
{
    void Viewer::HandleReloadAction(ReloadAction action, const LLUtils::native_string_type& requestedFile)
    {
        // Native dialogs can reactivate the viewer before returning. Keep confirmation in the shared
        // policy so that reentrant activation cannot submit a second reload while a decision is pending.
        if (action == ReloadAction::AskUser)
            action = fFileReloadPolicy.ConfirmReload(ConfirmFileReload(requestedFile));
        if (action == ReloadAction::RequestNow && fSession.fBrowseSessionController != nullptr)
            fSession.fBrowseSessionController->RequestCurrentFileReload();
    }

    void Viewer::DrainUiCompletions()
    {
        // Drain the queued batch in order so navigation and file-change completions retain their
        // existing sequencing. Thumbnail background generation serializes its async requests below;
        // add bounded draining only if a producer can create a sustained unbounded backlog.
        auto completions = fSession.TakeCompletions();
        for (auto& completion : completions)
        {
            if (!fIsShuttingDown)
            {
                const LLUtils::OperationScope operation(completion.operationId);
                OnMessageFromBackgroundThread(completion);
            }
        }
    }

    void Viewer::AddImageToControl(IMCodec::ImageSharedPtr image, uint16_t imageSlot, uint16_t totalImages)
    {
        // Sidebar bitmaps bypass ImageState, so apply the same sample and display conversions here.
        image = IMUtil::ImageUtil::EncodeLinearImageForDisplay(IMUtil::ImageUtil::ApplyTransferFunction(image));
        auto bitmapImage = IMUtil::ImageUtil::ConvertImageWithNormalization(image, IMCodec::TexelFormat::I_B8_G8_R8_A8,
                                                                            false);
        if (bitmapImage == nullptr)
            return;

        const auto bitmapBuffer = MakeBgraBitmapView(*bitmapImage);

        std::stringstream title;
        title << imageSlot + 1 << '/' << totalImages << "  " << bitmapBuffer.width << " x " << bitmapBuffer.height
              << " x 32 BPP";
        fWindow.GetImageControl().GetImageList().SetImage(
            {.index = imageSlot, .title = title.str(), .bitmap = std::make_shared<LWS::Bitmap>(bitmapBuffer)});
    }

    void Viewer::UnloadOpenedImaged()
    {
        if (fSession.fBrowseSessionController != nullptr)
            fSession.fBrowseSessionController->InvalidateCurrent();
        DiscardObsoleteInitialFolderIndex();
        fSequencerTimer.SetInterval(0);
        fSession.fSequencerPolicy.Reset();
        fSession.fImageState.ClearAll();
        UpdateMainRenderImages();
        fRefreshOperation.Queue();
        UpdateOpenImageUI();
    }

    void Viewer::RefreshImage()
    {
        fRefreshOperation.Begin();
        fSession.fImageState.Refresh();
        UpdateMainRenderImages();
        if (fSession.fImageState.IsDownscaled())
            QueueResampling();
        fRefreshOperation.End(true);
    }

    void Viewer::DisplayOpenedFileName()
    {
        if (IsOpenedImageIsAFile())
            SetUserMessage(ViewerPresentationPolicy::FormatOpenedFileMessage(
                               MessageFormatter::FormatFilePath(GetOpenedFileName())),
                           static_cast<GroupID>(UserMessageGroups::SuccessfulFileLoad),
                           MessageFlags::Interchangeable | MessageFlags::Moveable);
    }

    bool Viewer::IsSubImagesVisible() const
    {
        using namespace IMCodec;
        if (fSession.fImageState.GetOpenedImage() != nullptr)
        {
            const auto mainImage = fSession.fImageState.GetOpenedImage()->pixels;
            return mainImage != nullptr &&
                   SubImagePolicy::IsVisible(mainImage->GetSubImageGroupType(), mainImage->GetNumSubImages());
        }
        else
        {
            return false;
        }
    }

    void Viewer::LoadSubImages(bool restoreSelection)
    {
        using namespace IMCodec;
        auto mainImage    = fSession.fImageState.GetOpenedImage();
        auto numSubImages = mainImage->pixels->GetNumSubImages();
        if (IsSubImagesVisible())
        {
            const auto isMainAnActualImage = SubImagePolicy::IncludeMainImage(mainImage->pixels->GetItemType());
            const uint16_t totalImages     = SubImagePolicy::TotalDisplayedImages(mainImage->pixels->GetNumSubImages(),
                                                                                  isMainAnActualImage);
            // Add the first image.
            uint16_t currentImage = 0;
            if (isMainAnActualImage)
                AddImageToControl(mainImage->pixels, static_cast<uint16_t>(currentImage++), totalImages);

            std::vector<uint64_t> subImagePixels;
            subImagePixels.reserve(numSubImages);
            for (uint16_t i = 0; i < numSubImages; i++)
            {
                auto currentSubImage = mainImage->pixels->GetSubImage(i);
                subImagePixels.push_back(currentSubImage->GetTotalPixels());
                AddImageToControl(currentSubImage, static_cast<uint16_t>(currentImage++), totalImages);
            }
            // Reset selected sub image when loading new set of subimages
            const int selectionIndex = fSession.fDisplayBiggestSubImageOnLoad
                                           ? SubImagePolicy::InitialSelectionIndex(isMainAnActualImage,
                                                                                   mainImage->pixels->GetTotalPixels(),
                                                                                   subImagePixels)
                                           : SubImagePolicy::MainImageIndex;
            int selected             = selectionIndex;
            if (restoreSelection)
            {
                selected = SubImagePolicy::MainImageIndex;
                for (uint16_t i = 0; i < numSubImages; ++i)
                    if (mainImage->pixels->GetSubImage(i) == fSession.fImageState.GetSelectedSource())
                        selected = i + (isMainAnActualImage ? 1 : 0);
            }
            fWindow.GetImageControl().GetImageList().SetSelected(selected);
            fWindow.GetImageControl().RefreshScrollInfo();
        }
        else
        {
            fWindow.GetImageControl().GetImageList().Clear();
        }
    }

    bool Viewer::LoadFile(LLUtils::native_string_type filePath, IMCodec::PluginTraverseMode loaderFlags)
    {
        const auto clientSize = fWindow.GetWindow().GetClientAreaMetrics().logical;
        return ProcessImageLoadResult(fSession.fImageOpenController->LoadFile(
            filePath, loaderFlags, ImageLoadContext{static_cast<int>(clientSize.x), static_cast<int>(clientSize.y)}));
    }

    bool Viewer::ProcessImageLoadResult(const ImageLoadResult& loadResult)
    {
        const LLUtils::OperationScope operation(loadResult.operationId.value ? loadResult.operationId
                                                                             : LLUtils::OperationScope::Current());
        if (loadResult.status == ImageLoadStatus::FolderLoadQueued)
        {
            if (fSession.fBrowseSessionController)
                fSession.fBrowseSessionController->DiscardInitialFolderIndexResult();
            DiscardObsoleteInitialFolderIndex();
            return true;
        }

        if (loadResult.status == ImageLoadStatus::NoSupportedFiles)
            return false;

        auto formattedFilePath                   = MessageFormatter::FormatFilePath(loadResult.normalizedPath) +
                                                   LLUTILS_TEXT("<textcolor=#ff8930>");
        const ImageLoadPresentation presentation = ImageLoadPresentationPolicy::Decide(loadResult, formattedFilePath);

        if (presentation.shouldLoadImage)
        {
            if (fSession.fBrowseSessionController != nullptr && loadResult.image.pixels != nullptr &&
                loadResult.image.source == ImageSource::File)
            {
                const auto commitResult = fSession.fBrowseSessionController->CommitCurrentFile(
                    loadResult.normalizedPath);
                if (!commitResult)
                {
                    const ImageLoadResult commitFailure{ImageLoadStatus::UnknownError, loadResult.normalizedPath, {}};
                    const auto failurePresentation = ImageLoadPresentationPolicy::Decide(commitFailure,
                                                                                         formattedFilePath);
                    if (failurePresentation.shouldShowMessage)
                    {
                        SetUserMessage(failurePresentation.message,
                                       static_cast<GroupID>(UserMessageGroups::FailedFileLoad),
                                       MessageFlags::Persistent);
                    }
                    return false;
                }
                DiscardObsoleteInitialFolderIndex();
                RefreshThumbnailFiles();
            }

            LoadOivImage(loadResult.image);
        }

        if (presentation.shouldShowMessage)
            SetUserMessage(presentation.message, static_cast<GroupID>(UserMessageGroups::FailedFileLoad),
                           MessageFlags::Persistent);

        return presentation.succeeded;
    }

    LLUtils::native_string_type Viewer::DescribeImage(const IMCodec::ImageSharedPtr& pixels)
    {
        LLUtils::native_stringstream stream;
        stream << pixels->GetWidth() << LLUTILS_TEXT(" X ") << pixels->GetHeight() << LLUTILS_TEXT(" X ")
               << pixels->GetBitsPerTexel() << LLUTILS_TEXT(" BPP | loaded in ") << std::fixed << std::setprecision(1)
               << pixels->GetImageItem()->processData.processTime << LLUTILS_TEXT(" ms");
        return stream.str();
    }

    void Viewer::LoadOivImage(ViewerImage oivImage)
    {
        // Enter this function only from the main thread.
        assert("Viewer::FinalizeImageLoad() can be called only from the main thread" && IsMainThread());

        if (oivImage.pixels == nullptr)
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Expected a valid image");

        fFileDisplayTimer.Start();

        fSequencerTimer.SetInterval(0);
        fQueueImageInfoLoad = GetImageInfoVisible();
        SetImageInfoVisible(false);
        SetResamplingEnabled(false);
        fSession.OpenImage(oivImage);
        const auto& openedFile = GetOpenedFileName();
        auto& thumbnailControl = fWindow.GetThumbnailControl();
        bool selectedByIndex   = false;
        if (fSession.fBrowseSessionController && !openedFile.empty())
        {
            const auto& fileList = fSession.fBrowseSessionController->GetFolderFileList();
            const auto index     = fileList.GetCurrentIndex();
            if (fileList.IsIndexValid(index))
            {
                const auto selectedIndex = static_cast<size_t>(index);
                thumbnailControl.SetSelectedIndex(selectedIndex);
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetSelectedIndex(selectedIndex);
                selectedByIndex = true;
            }
        }
        if (!selectedByIndex)
        {
            thumbnailControl.SetActiveFile(openedFile);
            if (fThumbnailPopoutControl)
                fThumbnailPopoutControl->SetActiveFile(openedFile);
        }
        if (fThumbnailLoadingFile == GetOpenedFileName())
            fThumbnailLoadingFile.reset();
        UpdateThumbnailResidencyIndicators();

        fRefreshOperation.Begin();

        fSession.fImageState.Refresh(ImageProcessingStage::GeometricTransform);

        if (fSession.fResetTransformationMode == ResetTransformationMode::ResetAll)
            FitToClientAreaAndCenter();

        AutoPlaceImage();

        fSession.fImageState.Refresh();
        UpdateMainRenderImages();
        fWindow.SetShowImageControl(fShowSubImagePanel && IsSubImagesVisible());
        UnloadWelcomeMessage();
        DisplayOpenedFileName();

        fRefreshOperation.End();
        fFileDisplayTimer.Stop();

        LoadSubImages();

        fDisplayTime = fFileDisplayTimer.GetElapsedTimeReal(LLUtils::StopWatch::TimeUnit::Milliseconds);

        fLastImageLoadTimeStamp.Start();

        UpdateOpenImageUI();

        SetResamplingEnabled(true);

        if (fQueueImageInfoLoad == true)
        {
            SetImageInfoVisible(true);
            fQueueImageInfoLoad = false;
        }

        if (const auto interval = fSession.StartAnimation(); interval != 0)
            fSequencerTimer.SetInterval(interval);
    }

    void Viewer::UpdateOpenImageUI()
    {
        if (IsImageOpen())
        {
            UpdateTitle();
            fVirtualStatusBar.SetText("imageDescription", DescribeImage(fSession.fImageState.GetRetainedImage(
                                                              ImageProcessingStage::GeometricTransform)));
        }
    }

    const LLUtils::native_string_type& Viewer::GetOpenedFileName() const
    {
        static const LLUtils::native_string_type emptyString;
        const auto* file = fSession.fImageState.GetOpenedImage();
        return file && file->source == ImageSource::File ? file->path : emptyString;
    }

    bool Viewer::IsImageOpen() const
    {
        return fSession.fImageState.GetOpenedImage() != nullptr;
    }

    bool Viewer::IsOpenedImageIsAFile() const
    {
        return fSession.fImageState.GetOpenedImage() != nullptr &&
               fSession.fImageState.GetOpenedImage()->source == ImageSource::File;
    }

    void Viewer::SortFolderFileList()
    {
        if (fSession.fBrowseSessionController != nullptr)
        {
            fSession.fBrowseSessionController->SortFolderFileList();
            RefreshThumbnailFiles();
            UpdateTitle();
        }
    }

    void Viewer::ApplyBrowseSessionResult(const BrowseSessionController::BrowseSessionResult& result)
    {
        switch (result.action)
        {
            case BrowseSessionController::BrowseSessionAction::Ignore:
                break;
            case BrowseSessionController::BrowseSessionAction::DisplayImage:
                if (fThumbnailLoadingFile && *fThumbnailLoadingFile != result.fileName)
                    fThumbnailLoadingFile.reset();
                OnFileIndexResidencyReady(result.fileName, result.image);
                break;
            case BrowseSessionController::BrowseSessionAction::ShowFailure:
                if (fThumbnailLoadingFile == result.fileName)
                    fThumbnailLoadingFile.reset();
                ProcessImageLoadResult({ImageLoadStatus::UnknownError, result.fileName, {}});
                break;
            case BrowseSessionController::BrowseSessionAction::CurrentFileRemoved:
            case BrowseSessionController::BrowseSessionAction::CurrentFileUnsupportedRename:
                ProcessRemovalOfOpenedFile(result.fileName);
                break;
        }
    }

    void Viewer::OnImageSelectionChanged(const ImageList::ImageSelectionChangeArgs& ImageSelectionChangeArgs)
    {
        if (fRestoringSession)
            return;
        auto imageIndex = ImageSelectionChangeArgs.imageIndex;
        if (imageIndex >= 0)
        {
            auto image = GetImageByIndex(imageIndex);

            fSession.fImageState.SetSelectedSource(image);
            fSession.fImageState.Refresh(ImageProcessingStage::GeometricTransform);
            fRefreshOperation.Begin();
            FitToClientAreaAndCenter();
            RefreshImage();

            if (GetImageInfoVisible() == true)
                ShowImageInfo();

            UpdateOpenImageUI();

            fRefreshOperation.End();
        }
    }

    void Viewer::ProcessRemovalOfOpenedFile(const LLUtils::native_string_type& fileName)
    {
        const bool removeInternalDeletes = (fDeletedFileRemovalMode & DeletedFileRemovalMode::DeletedInternally) ==
                                           DeletedFileRemovalMode::DeletedInternally;
        const bool removeExternalDeletes = (fDeletedFileRemovalMode & DeletedFileRemovalMode::DeletedExternally) ==
                                           DeletedFileRemovalMode::DeletedExternally;
        const size_t fileCount           = fSession.fBrowseSessionController != nullptr
                                               ? fSession.fBrowseSessionController->GetFolderFileList().GetSize()
                                               : 0;

        const auto action = FileRemovalPolicy::Decide(GetOpenedFileName(), fileName, fRequestedFileForRemoval,
                                                      removeInternalDeletes, removeExternalDeletes, fileCount);
        if (action != RemovedFileAction::Ignore)
        {
            const bool replacementRequested = (action == RemovedFileAction::TryStart ||
                                               action == RemovedFileAction::TryNextThenPrevious) &&
                                              fSession.fBrowseSessionController != nullptr &&
                                              fSession.fBrowseSessionController->RequestRemovedFileReplacement(
                                                  fileName);

            if (FileRemovalPolicy::ShouldUnloadAfterJumps(action, replacementRequested, false))
            {
                UnloadOpenedImaged();
                ShowWelcomeMessage();
            }

            fRequestedFileForRemoval = {};
        }

        UpdateTitle();
    }

    bool Viewer::RemoveMissingThumbnailFile(const LLUtils::native_string_type& fileName)
    {
        if (!fSession.fBrowseSessionController)
            return false;

        std::error_code error;
        if (std::filesystem::exists(std::filesystem::path(fileName), error) || error)
            return false;

        const auto result = fSession.fBrowseSessionController->RemoveMissingFile(fileName);
        RefreshThumbnailFiles();
        if (result.action == BrowseSessionController::BrowseSessionAction::Ignore)
            UpdateTitle();
        else
            ApplyBrowseSessionResult(result);
        return true;
    }

    void Viewer::OnFileChangedImpl(const IFileWatcher::FileChangedEventArgs* fileChangedEventArgsPtr)
    {
        auto fileChangedEventArgs  = *fileChangedEventArgsPtr;
        const bool hasActiveFolder = fSession.fBrowseSessionController != nullptr;
        const auto activeFolderID  = hasActiveFolder ? fSession.fBrowseSessionController->GetActiveFolderID()
                                                     : IFileWatcher::FolderID{};

        switch (FileChangePolicy::Decide(fileChangedEventArgs, hasActiveFolder, activeFolderID,
                                         fSession.fConfigurationFolderID,
                                         std::filesystem::path(GetOpenedFileName()).native()))
        {
            case FileChangeAction::CurrentFileChanged:
                ProcessCurrentFileChanged();
                break;
            case FileChangeAction::ClearWatchedFolder:
                fCurrentFolderWatched.clear();
                break;
            case FileChangeAction::ReloadSettings:
                LoadSettings();
                if (fShell.settingsReloaded)
                    fShell.settingsReloaded();
                break;
            case FileChangeAction::Ignore:
                break;
            case FileChangeAction::UnexpectedFolder:
                LL_EXCEPTION_UNEXPECTED_VALUE;
                break;
        }
    }

    void Viewer::OnFileIndexResidencyReady(const LLUtils::native_string_type& fileName, IMCodec::ImageSharedPtr image)
    {
        if (fSession.fBrowseSessionController == nullptr || !fSession.fBrowseSessionController->IsCurrentFile(fileName))
        {
            return;
        }

        if (image == nullptr)
        {
            ProcessImageLoadResult({ImageLoadStatus::UnknownError, fileName, {}});
            return;
        }

        ViewerImage file{.pixels = std::move(image),
                         .source = ImageSource::File,
                         .path   = std::filesystem::path(fileName).lexically_normal().native()};
        file.metadata = file.pixels->GetImageItem()->metaData;
        LoadOivImage(std::move(file));
    }

    void Viewer::RefreshThumbnailFiles()
    {
        // The hidden attached control can have an empty viewport while the detached window is visible.
        const auto requestVisibleThumbnailViewport = [this]
        {
            const auto& control = fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                      ? *fThumbnailPopoutControl
                                      : fWindow.GetThumbnailControl();
            UpdateThumbnailRequests(control.GetViewport());
        };
        if (!fSession.fBrowseSessionController)
        {
            fThumbnailLoadingFile.reset();
            if (fSession.fImageResidencyCache)
                for (const auto& file : fWindow.GetThumbnailControl().Files())
                    fSession.fImageResidencyCache->removeResidency(file, ImageResidencyCacheItemType::Thumbnail);
            fThumbnailTasks.clear();
            fThumbnailBitmaps.clear();
            fThumbnailAnimationTimer.SetInterval(0);
            fWindow.GetThumbnailControl().SetFiles({});
            if (fThumbnailPopoutControl)
                fThumbnailPopoutControl->SetFiles({});
            UpdateThumbnailPanelVisibility();
            RestoreThumbnailPopoutIfReady();
            return;
        }
        auto snapshot = fSession.fBrowseSessionController->GetFolderFileList().CreateSnapshot();
        auto files    = std::move(snapshot.files);
        if (fThumbnailLoadingFile && std::ranges::find(files, *fThumbnailLoadingFile) == files.end())
            fThumbnailLoadingFile.reset();
        const bool currentIndexValid = snapshot.currentIndex >= 0 &&
                                       static_cast<size_t>(snapshot.currentIndex) < files.size();
        auto selectActiveThumbnail   = [&]
        {
            auto& control = fWindow.GetThumbnailControl();
            if (fThumbnailLoadingFile)
            {
                control.SetActiveFile(*fThumbnailLoadingFile, false);
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetActiveFile(*fThumbnailLoadingFile, false);
            }
            else if (currentIndexValid)
            {
                control.SetSelectedIndex(static_cast<size_t>(snapshot.currentIndex));
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetSelectedIndex(static_cast<size_t>(snapshot.currentIndex));
            }
            else
            {
                control.SetActiveFile(GetOpenedFileName());
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetActiveFile(GetOpenedFileName());
            }
        };
        if (files == fWindow.GetThumbnailControl().Files())
        {
            selectActiveThumbnail();
            UpdateThumbnailPanelVisibility();
            RestoreThumbnailPopoutIfReady();
            // A refresh may leave the viewport unchanged, so it must not depend on another scroll event to start work.
            requestVisibleThumbnailViewport();
            return;
        }
        const auto& previousFiles = fWindow.GetThumbnailControl().Files();
        if (fSession.fImageResidencyCache && !previousFiles.empty())
        {
            std::unordered_set<LLUtils::native_string_view> currentFiles;
            currentFiles.reserve(files.size());
            for (const auto& file : files)
                currentFiles.emplace(file);
            for (const auto& file : previousFiles)
                if (!currentFiles.contains(file))
                    fSession.fImageResidencyCache->removeResidency(file, ImageResidencyCacheItemType::Thumbnail);
        }
        fThumbnailTasks.clear();
        fThumbnailBitmaps.clear();
        fWindow.GetThumbnailControl().SetFiles(std::move(files));
        if (fThumbnailPopoutControl)
        {
            fThumbnailPopoutControl->SetFiles(fWindow.GetThumbnailControl().Files());
            for (size_t i = 0; i < fWindow.GetThumbnailControl().Files().size(); ++i)
                if (fWindow.GetThumbnailControl().HasThumbnail(i))
                    fThumbnailPopoutControl->SetThumbnail(i, fWindow.GetThumbnailControl().Thumbnail(i));
        }
        fThumbnailBackgroundDistance = 0;
        selectActiveThumbnail();
        UpdateThumbnailPanelVisibility();
        RestoreThumbnailPopoutIfReady();
        requestVisibleThumbnailViewport();
    }

    void Viewer::UpdateThumbnailPanelVisibility()
    {
        const bool hasFiles             = !fWindow.GetThumbnailControl().Files().empty();
        const bool shouldShowForContent = hasFiles || fShowThumbnailPanelWhenEmpty ||
                                          fThumbnailPanelVisibilityOverridden;
        if (!shouldShowForContent && fShowThumbnailPanel)
        {
            fShowThumbnailPanel                 = false;
            fThumbnailPanelHiddenForEmptyFolder = true;
        }
        else if (shouldShowForContent && fThumbnailPanelHiddenForEmptyFolder)
        {
            fShowThumbnailPanel                 = true;
            fThumbnailPanelHiddenForEmptyFolder = false;
        }

        if (!shouldShowForContent && fThumbnailPopoutRequestedVisible)
        {
            std::ignore                      = fThumbnailPopoutWindow.SetVisible(false);
            fThumbnailPopoutRequestedVisible = false;
        }
        fWindow.SetShowThumbnailControl(fShowThumbnailPanel && !fThumbnailPopoutRequestedVisible);
    }

    void Viewer::UpdateThumbnailRequests(const ThumbnailControl::Viewport& viewport)
    {
        const bool popoutVisible = fThumbnailPopoutWindow.IsVisible();
        if ((!fShowThumbnailPanel && !popoutVisible) || !fSession.fImageResidencyCache)
            return;
        auto& control     = popoutVisible && fThumbnailPopoutControl ? *fThumbnailPopoutControl
                                                                     : fWindow.GetThumbnailControl();
        const auto& files = control.Files();
        if (files.empty())
            return;
#ifdef LWS_HAS_WAYLAND_BACKEND
        if (fResizeInProgress)
        {
            fThumbnailWorkDeferred = true;
            return;
        }
#endif
        if (viewport.first >= std::min(files.size(), viewport.last))
            return;
        const size_t first = viewport.first > viewport.padding ? viewport.first - viewport.padding : 0;
        const size_t last  = std::min(files.size(), viewport.last + viewport.padding);
        if (!fGenerateOffscreenThumbnails)
            std::erase_if(fThumbnailTasks,
                          [&](const auto& entry)
                          {
                              if (entry.second >= first && entry.second < last)
                                  return false;
                              fSession.fImageResidencyCache->cancelPendingResidency(
                                  files[entry.second], ImageResidencyCacheItemType::Thumbnail);
                              return true;
                          });
        const size_t center         = viewport.first + (viewport.last - viewport.first) / 2;
        const auto requestThumbnail = [&](size_t index)
        {
            // A displayed bitmap came from this folder's retained thumbnail residency. Its presence avoids cache
            // lookups on every viewport update; missing entries consult residency before requesting work.
            if (control.HasThumbnail(index))
                return;
            // A failed decode is stable for this file until the folder/cache entry is invalidated. Retrying it every
            // time scrolling crosses the same item repeats file hashing and codec work on a hot interaction path.
            if (fSession.fImageResidencyCache->getResidencyState(
                    files[index], ImageResidencyCacheItemType::Thumbnail) == ResidencyState::Failed)
                return;
            const int distance = static_cast<int>(index > center ? index - center : center - index);
            const bool visible = index >= viewport.first && index < viewport.last;
            const int priority = (visible ? 1000 : 100) - distance;
            auto task = fSession.fImageResidencyCache->requestResidencyAsync(files[index],
                                                                             ImageResidencyCacheItemType::Thumbnail,
                                                                             priority);
            if (task.await_ready())
            {
                fThumbnailTasks.erase(files[index]);
                try
                {
                    if (auto image = task.get())
                        control.SetThumbnail(index, GetThumbnailBitmap(image));
                }
                catch (const TaskError&)
                {
                    // Keep the placeholder for optional thumbnail failures.
                }
            }
            else
                fThumbnailTasks.insert_or_assign(files[index], index);
        };

        // Queue visible work from the viewport center out, before prefetch, so workers start useful tiles first.
        requestThumbnail(center);
        const size_t leftVisible  = center - viewport.first;
        const size_t rightVisible = viewport.last - center - 1;
        for (size_t distance = 1; distance <= std::max(leftVisible, rightVisible); ++distance)
        {
            if (distance <= leftVisible)
                requestThumbnail(center - distance);
            if (distance <= rightVisible)
                requestThumbnail(center + distance);
        }
        for (size_t distance = 1; distance <= viewport.padding; ++distance)
        {
            if (distance <= viewport.first)
                requestThumbnail(viewport.first - distance);
            if (distance <= files.size() - viewport.last)
                requestThumbnail(viewport.last + distance - 1);
        }
        QueueBackgroundThumbnailBatch();
        UpdateThumbnailResidencyIndicators();
    }

    void Viewer::QueueBackgroundThumbnailBatch()
    {
#ifdef LWS_HAS_WAYLAND_BACKEND
        if (fResizeInProgress)
        {
            fThumbnailWorkDeferred |= fGenerateOffscreenThumbnails;
            return;
        }
#endif
        const bool popoutVisible = fThumbnailPopoutWindow.IsVisible();
        if (!fGenerateOffscreenThumbnails || (!fShowThumbnailPanel && !popoutVisible) || !fSession.fImageResidencyCache)
            return;
        auto& control     = popoutVisible && fThumbnailPopoutControl ? *fThumbnailPopoutControl
                                                                     : fWindow.GetThumbnailControl();
        const auto& files = control.Files();
        if (files.empty() || fThumbnailBackgroundDistance >= files.size())
            return;

        const auto viewport = control.GetViewport();
        const size_t center = std::clamp(viewport.first + (viewport.last - viewport.first) / 2, size_t{0},
                                         files.size() - 1);
        constexpr size_t MaxReadyDistancesPerUiTask = 8;
        bool pendingWork                            = false;
        // Stop at the first asynchronous request; its completion queues the next item. This bounds
        // background residency events so whole-folder generation cannot flood the UI completion queue.
        for (size_t processed = 0;
             processed < MaxReadyDistancesPerUiTask && fThumbnailBackgroundDistance < files.size(); ++processed)
        {
            const size_t distance = fThumbnailBackgroundDistance++;
            const auto queue      = [&](size_t index)
            {
                if (!control.HasThumbnail(index) &&
                    fSession.fImageResidencyCache->getResidencyState(
                        files[index], ImageResidencyCacheItemType::Thumbnail) != ResidencyState::Failed)
                {
                    auto task = fSession.fImageResidencyCache->requestResidencyAsync(
                        files[index], ImageResidencyCacheItemType::Thumbnail,
                        -static_cast<int>(std::min<size_t>(distance, 100000)));
                    if (task.await_ready())
                    {
                        try
                        {
                            if (auto image = task.get())
                                control.SetThumbnail(index, GetThumbnailBitmap(image));
                        }
                        catch (const TaskError&)
                        {
                        }
                    }
                    else
                    {
                        fThumbnailTasks.insert_or_assign(files[index], index);
                        pendingWork = true;
                    }
                }
            };
            if (distance == 0)
                queue(center);
            else
            {
                if (distance <= center)
                    queue(center - distance);
                if (center + distance < files.size())
                    queue(center + distance);
            }
            if (pendingWork)
                break;
        }
        if (!pendingWork && fThumbnailBackgroundDistance < files.size() && !fThumbnailBackgroundContinuationQueued)
        {
            fThumbnailBackgroundContinuationQueued = true;
            if (fPlatform.PostTask(MakeSafeCallback(
                    [this]
                    {
                        fThumbnailBackgroundContinuationQueued = false;
                        QueueBackgroundThumbnailBatch();
                    })) != LWS::Result::Success)
                fThumbnailBackgroundContinuationQueued = false;
        }
    }

    void Viewer::UpdateThumbnailZoomRange()
    {
        const float minimum = fThumbnailMinimumZoom / 100.f;
        const float maximum = std::max(minimum, fThumbnailMaximumZoom / 100.f);
        fWindow.GetThumbnailControl().SetDisplayZoomRange(minimum, maximum);
        if (fThumbnailPopoutControl)
            fThumbnailPopoutControl->SetDisplayZoomRange(minimum, maximum);
    }

    void Viewer::ConfigureThumbnailContextMenu(ThumbnailControl& control)
    {
        const bool isPopoutControl = &control == fThumbnailPopoutControl;
        control.SetPopOutMenuAction(
            isPopoutControl ? "Restore thumbnail view" : "Open thumbnails in a separate window",
            [this, isPopoutControl]
            {
                if (isPopoutControl)
                    RestoreThumbnailPopout();
                else
                    OpenThumbnailPopout();
            });
        control.SetFileContextMenuProvider(
            [this](const LLUtils::native_string_type& path)
            {
                const auto copyText =
                    [this](const LLUtils::native_char_type* text, const LLUtils::native_string_type& value)
                {
                    const auto utf8Text = LLUtils::StringUtility::ConvertString<std::string>(value);
                    if (LWS::SetClipboardText(fWindow.GetWindow(), utf8Text) != LWS::ClipboardResult::Success)
                        SetUserMessage(LLUtils::native_string_type(text));
                };
                const auto action = [](std::string label, std::function<void()> execute)
                {
                    return LWSUI::ContextMenuItem{.label  = std::move(label),
                                                  .action = [execute = std::move(execute)](LWSUI::Control&)
                                                  { execute(); }};
                };
                const auto copyFileName      = action("Copy file name",
                                                      [path, copyText]
                                                      {
                                                     copyText(LLUTILS_TEXT("Unable to copy file name"),
                                                              std::filesystem::path(path).filename().native());
                                                      });
                const auto copyFullPath      = action("Copy full path", [path, copyText]
                                                      { copyText(LLUTILS_TEXT("Unable to copy full path"), path); });
                const auto showImageInFolder = action("Show image in folder",
                                                       [this, path]
                                                       {
                                                           if (!ShellCommandHandler::RevealFile(path))
                                                               SetUserMessage(
                                                                   LLUTILS_TEXT("Unable to reveal the image"));
                                                       });
                const auto moveToRecycleBin  = action("Move to Recycle Bin", [this, path] { DeleteFile(path, false); });
                const auto deletePermanently = action("Delete Permanently", [this, path] { DeleteFile(path, true); });
                const auto showThumbnailInFolder = action("Show thumbnail in folder",
                                                          [this, path]
                                                          {
                                                              const auto thumbnailPath =
                                                                  fSession.fImageResidencyCache
                                                                      ? fSession.fImageResidencyCache
                                                                            ->getThumbnailCacheFilePath(path)
                                                                      : std::nullopt;
                                                              if (!thumbnailPath ||
                                                                  !ShellCommandHandler::RevealFile(
                                                                      thumbnailPath->native()))
                                                                  SetUserMessage(
                                                                      LLUTILS_TEXT("Unable to reveal the thumbnail"));
                                                          });
                return std::vector<LWSUI::ContextMenuItem>{
                    copyFileName,     copyFullPath,      LWSUI::ContextMenuItem::Separator(),
                    showImageInFolder, LWSUI::ContextMenuItem::Separator(), moveToRecycleBin,
                    deletePermanently, LWSUI::ContextMenuItem::Separator(), showThumbnailInFolder};
            });
    }

    void Viewer::OpenThumbnailPopout()
    {
        if (fThumbnailPopoutWindow.IsCreated() && fThumbnailPopoutRequestedVisible)
        {
            ShowThumbnailPopout();
            if (fThumbnailPopoutWindow.IsVisible())
                std::ignore = fThumbnailPopoutWindow.RequestActivation();
            return;
        }

        if (!fThumbnailPopoutWindow.IsCreated())
        {
            LWS::WindowConfig popoutConfig{.owner      = &fWindow.GetWindow(),
                                           .title      = LLUtils::StringUtility::ToNativeString("Thumbnails"),
                                           .position   = fLayout.thumbnail.position,
                                           .clientSize = fLayout.hasThumbnailGeometry ? fLayout.thumbnail.clientSize
                                                                                      : LWS::LogicalSize{820, 180},
                                           .styles     = LWS::WindowStyle::Caption | LWS::WindowStyle::CloseButton |
                                                         LWS::WindowStyle::MaximizeButton |
                                                         LWS::WindowStyle::ResizableBorder,
                                           .showState  = fLayout.thumbnailMaximized ? LWS::WindowShowState::Maximized
                                                                                    : LWS::WindowShowState::Restored};
            // The UI host repaints the full client area after every resize. Avoid submitting a blank
            // background surface before that frame is ready.
            popoutConfig.eraseBackground = false;
            fThumbnailPopoutLastShowState = popoutConfig.showState;
    #ifdef LWS_HAS_WIN32_BACKEND
            popoutConfig.position.reset();
    #endif
            if (fThumbnailPopoutWindow.Create(popoutConfig) != LWS::Result::Success)
                return;
            std::ignore = RestoreWindowPlacement(fThumbnailPopoutWindow,
                                                 LWS::WindowPlacementRequest{.position   = fLayout.thumbnail.position,
                                                                             .clientSize = popoutConfig.clientSize},
                                                 fLayout.thumbnail.positionScale);
            if (!IsWindowAtLeastHalfVisibleOnWorkArea(fThumbnailPopoutWindow))
                std::ignore = LWS::PlaceWindowNear(fThumbnailPopoutWindow, fWindow.GetWindow(),
                                                   LWS::WindowPlacementHint::NearOwner,
                                                   fThumbnailAttachmentRestorePending && fThumbnailSnapToMain ? 0 : 12);
            auto events = fThumbnailPopoutWindow.Listen(
                [this](const LWS::AnyEvent& event)
                {
                    if (std::holds_alternative<LWS::EventCloseRequested>(event))
                    {
                        std::ignore                      = fThumbnailPopoutWindow.SetVisible(false);
                        fThumbnailPopoutRequestedVisible = false;
                        fThumbnailPopoutRestorePending = false;
                        QueueWindowLayoutSave();
                        if (fShowThumbnailPanel)
                        {
                            UpdateThumbnailPanelVisibility();
                            UpdateThumbnailRequests(fWindow.GetThumbnailControl().GetViewport());
                        }
                        return LWS::EventResponse::Handled;
                    }
                    if (const auto* state = std::get_if<LWS::EventShowStateChanged>(&event))
                    {
                        if (state->state != LWS::WindowShowState::Minimized)
                        {
                            if (!fThumbnailPopoutRestorePending)
                                fThumbnailPopoutLastShowState = state->state;
                            else if (state->state == fThumbnailPopoutLastShowState &&
                                     fWindow.GetWindow().GetReportedShowState() != LWS::WindowShowState::Minimized)
                                fThumbnailPopoutRestorePending = false;
                        }
                        else if (fPlatform.GetBackendId() != LWS::BackendId::Wayland &&
                                 fThumbnailPopoutRestorePending &&
                                 fWindow.GetWindow().GetReportedShowState() != LWS::WindowShowState::Minimized)
                            ShowThumbnailPopout();
                    }
                    if (std::holds_alternative<LWS::EventMove>(event) ||
                        std::holds_alternative<LWS::EventClientAreaSizeChanged>(event) ||
                        std::holds_alternative<LWS::EventShowStateChanged>(event) ||
                        std::holds_alternative<LWS::EventSnappingStateChanged>(event))
                        QueueWindowLayoutSave();
                    return LWS::EventResponse::Unhandled;
                });
            if (!events)
            {
                std::ignore = fThumbnailPopoutWindow.Destroy();
                return;
            }
            fThumbnailPopoutEvents = std::move(*events);
            fThumbnailPopoutHost   = std::make_unique<LWSUI::UIHost>(fThumbnailPopoutWindow);
            fThumbnailPopoutHost->SetRedrawOnResize(true);
            std::ignore = fThumbnailPopoutHost->SetWindowRenderTarget();
            fThumbnailPopoutInputConnections.Connect(fThumbnailPopoutHost->OnCommandInput,
                                                     [this](const LWSUI::Input& input, bool& handled)
                                                     {
                                                         if (input.kind == LWSUI::InputKind::KeyDown &&
                                                             input.key == LWS::KeyCode::Escape && !input.repeat &&
                                                             !input.control && !input.alt && !input.shift)
                                                         {
                                                             handled = true;
                                                             RestoreThumbnailPopout();
                                                             return;
                                                         }
                                                         if (input.kind == LWSUI::InputKind::KeyDown &&
                                                             input.key == LWS::KeyCode::T && input.control &&
                                                             !input.alt && !input.shift)
                                                         {
                                                             handled = true;
                                                             ExecutePredefinedCommand("ToggleThumbnailPanel");
                                                         }
                                                     });
            auto control            = std::make_unique<ThumbnailControl>();
            fThumbnailPopoutControl = control.get();
            ConfigureThumbnailContextMenu(*fThumbnailPopoutControl);
            fThumbnailPopoutControl->SetViewportPadding(fThumbnailPadding);
            fThumbnailPopoutControl->SetAlphaBlending(fThumbnailAlphaBlending);
            fThumbnailPopoutControl->SetSmoothScroll(fThumbnailSmoothScroll);
            fThumbnailPopoutControl->SetDisplayZoomRange(
                fThumbnailMinimumZoom / 100.f, std::max(fThumbnailMinimumZoom, fThumbnailMaximumZoom) / 100.f);
            fThumbnailPopoutControl->SetDisplayScale(fWindow.GetThumbnailControl().DisplayScale());
            UpdateThumbnailPopoutSnapping();
            fThumbnailPopoutHost->SetRoot(std::move(control));
            fThumbnailPopoutViewportSubscription = fThumbnailPopoutControl->ViewportChanged.Connect(
                [this](const ThumbnailControl::Viewport& viewport) { UpdateThumbnailRequests(viewport); });
            fThumbnailPopoutScaleSubscription = fThumbnailPopoutControl->DisplayScaleChanged.Subscribe(
                [this](float scale) { fWindow.GetThumbnailControl().SetDisplayScale(scale); });
            fThumbnailPopoutSelectionSubscription = fThumbnailPopoutControl->SelectionChanged.Subscribe(
                [this](size_t index) { fWindow.GetThumbnailControl().SelectionChanged.Raise(index); });
        }
        auto& source = fWindow.GetThumbnailControl();
        fThumbnailPopoutControl->SetFiles(source.Files());
        fThumbnailPopoutControl->SetSelectedIndex(source.SelectedIndex(), false);
        for (size_t i = 0; i < source.Files().size(); ++i)
            if (source.HasThumbnail(i))
                fThumbnailPopoutControl->SetThumbnail(i, source.Thumbnail(i));
        if (fThumbnailPopoutWindow.SetVisible(true) != LWS::Result::Success)
            return;
        fThumbnailPopoutRequestedVisible = true;
        RestoreThumbnailPopoutAttachment();
        fLayout.thumbnailDetached    = true;
        fLayout.hasThumbnailGeometry = true;
        QueueWindowLayoutSave();
        fWindow.SetShowThumbnailControl(false);
        std::ignore = fThumbnailPopoutWindow.RequestActivation();
        UpdateThumbnailRequests(fThumbnailPopoutControl->GetViewport());
    }

    void Viewer::RestoreThumbnailPopout()
    {
        if (fThumbnailPopoutWindow.IsCreated())
            std::ignore = fThumbnailPopoutWindow.SetVisible(false);
        fThumbnailPopoutRequestedVisible = false;
        fThumbnailAttachmentRestorePending = false;
        fThumbnailPopoutRestorePending = false;
        fShowThumbnailPanel = true;
        fInterface.thumbnailPanel = true;
        fThumbnailPanelVisibilityOverridden = true;
        fThumbnailPanelHiddenForEmptyFolder = false;
        UpdateThumbnailPanelVisibility();
        ApplyInterface(true);
        UpdateThumbnailRequests(fWindow.GetThumbnailControl().GetViewport());
        QueueWindowLayoutSave();
        std::ignore = fWindow.GetWindow().RequestActivation();
    }

    void Viewer::HideThumbnailPopoutForMainWindow(ThumbnailHideReason reason)
    {
        const bool toTray = reason == ThumbnailHideReason::Tray;
        if (toTray)
        {
            fRestoreThumbnailPopoutPending = false;
            fThumbnailPopoutRestorePending = false;
        }
        if (!fThumbnailPopoutRequestedVisible || !fThumbnailPopoutWindow.IsCreated() ||
            !fThumbnailPopoutWindow.IsVisible())
            return;

        const auto state = fThumbnailPopoutWindow.GetReportedShowState();
        if (state != LWS::WindowShowState::Minimized)
            fThumbnailPopoutLastShowState = state;
        fThumbnailPopoutRestorePending = !toTray;
        if (toTray || fPlatform.GetBackendId() == LWS::BackendId::Wayland)
            std::ignore = fThumbnailPopoutWindow.SetVisible(false);
        else if (state != LWS::WindowShowState::Minimized)
            std::ignore = fThumbnailPopoutWindow.RequestShowState(LWS::WindowShowState::Minimized);
    }

    bool Viewer::MinimizeWithThumbnailPopout()
    {
        if (!fThumbnailPopoutRequestedVisible || !fThumbnailPopoutWindow.IsVisible() ||
            fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Minimized) != LWS::Result::Success)
            return false;

        // Wayland does not confirm minimization with a show state event.
        HideThumbnailPopoutForMainWindow(ThumbnailHideReason::Minimize);
        QueueWindowLayoutSave();
        return true;
    }

    void Viewer::ShowThumbnailPopout()
    {
        if (!fWindow.GetWindow().IsVisible() || !fThumbnailPopoutRequestedVisible || !fThumbnailPopoutWindow.IsCreated())
            return;

        // Wayland recreates the shell role on show, using the state set before mapping.
        const bool setStateBeforeShow = fPlatform.GetBackendId() == LWS::BackendId::Wayland &&
                                        !fThumbnailPopoutWindow.IsVisible();
        if (setStateBeforeShow &&
            fThumbnailPopoutWindow.RequestShowState(fThumbnailPopoutLastShowState) != LWS::Result::Success)
            return;
        if (fThumbnailPopoutWindow.SetVisible(true) != LWS::Result::Success)
            return;
        if (!setStateBeforeShow)
            std::ignore = fThumbnailPopoutWindow.RequestShowState(fThumbnailPopoutLastShowState);
        if (fThumbnailPopoutRestorePending &&
            (fPlatform.GetBackendId() == LWS::BackendId::Wayland ||
             (fWindow.GetWindow().GetReportedShowState() != LWS::WindowShowState::Minimized &&
              fThumbnailPopoutWindow.GetReportedShowState() == fThumbnailPopoutLastShowState)))
            fThumbnailPopoutRestorePending = false;
        RestoreThumbnailPopoutAttachment();
        if (fThumbnailPopoutControl)
            UpdateThumbnailRequests(fThumbnailPopoutControl->GetViewport());
    }

    void Viewer::UpdateThumbnailPopoutSnapping()
    {
        auto& mainWindow = fWindow.GetWindow();
        if (!mainWindow.IsCreated())
            return;

        const auto mode = fThumbnailSnapToMain ? LWS::WindowSnappingMode::OtherWindows
                                               : LWS::WindowSnappingMode::Disabled;
        if (fThumbnailPopoutWindow.IsCreated())
        {
            auto& popout = fThumbnailPopoutWindow;
            std::ignore  = popout.SetSnappingMode(mode);
            std::ignore  = popout.SetSnappingRole(fThumbnailSnapToMain ? LWS::WindowSnappingRole::Follower
                                                                       : LWS::WindowSnappingRole::Independent);
        }
        std::ignore = mainWindow.SetSnappingMode(mode);
        std::ignore = mainWindow.SetSnappingRole(fThumbnailSnapToMain ? LWS::WindowSnappingRole::Leader
                                                                      : LWS::WindowSnappingRole::Independent);
    }

    void Viewer::QueueWindowLayoutSave()
    {
        fLayoutSaveTimer.SetInterval(250);
    }

    void Viewer::UpdateMainWindowLayout()
    {
        const auto& window = fWindow.GetWindow();
        if (!window.IsCreated() || window.GetWindowMode() != LWS::WindowMode::Windowed)
            return;

        auto state = window.GetReportedShowState();
#ifdef LWS_HAS_WIN32_BACKEND
        // WM_MOVE may arrive before WM_SIZE publishes the new LWS show state.
        if (const auto hwnd = LWS::Win32::GetHwnd(window))
        {
            if (IsIconic(*hwnd))
                state = LWS::WindowShowState::Minimized;
            else if (IsZoomed(*hwnd))
                state = LWS::WindowShowState::Maximized;
        }
#endif
        if (state == LWS::WindowShowState::Minimized)
            return;

        fLayout.mainMaximized = state == LWS::WindowShowState::Maximized;
        if (!fLayout.mainMaximized)
            fLayout.main = CaptureWindowPlacement(window, fLayout.main.positionScale);
        fLayout.hasMainGeometry = true;
    }

    void Viewer::SaveWindowLayout()
    {
        // Destruction has already invalidated the public native geometry queries. The last live event
        // captured the main window state, even when the debounced save has not fired yet.
        UpdateMainWindowLayout();
        fLayout.sidebarVisible       = fShowSubImagePanel;
        fLayout.sidebarWidth         = fWindow.SidebarPanelWidth();
        fLayout.thumbnailPanelHeight = fWindow.ThumbnailPanelHeight();
        fLayout.thumbnailDetached    = fThumbnailPopoutRequestedVisible;
        fLayout.thumbnailZoom        = fWindow.GetThumbnailControl().DisplayScale();
        fLayout.thumbnailAttached    = fThumbnailPopoutRequestedVisible &&
                                       (fThumbnailPopoutWindow.GetSnappingState().attachedToLeader ||
                                        fThumbnailAttachmentRestorePending);
        if (fThumbnailPopoutWindow.IsCreated() && fLayout.hasThumbnailGeometry)
        {
            const auto popoutState = fThumbnailPopoutWindow.GetReportedShowState();
            if (popoutState != LWS::WindowShowState::Minimized)
            {
                fLayout.thumbnailMaximized = popoutState == LWS::WindowShowState::Maximized;
                if (!fLayout.thumbnailMaximized)
                {
                    fLayout.thumbnail = CaptureWindowPlacement(fThumbnailPopoutWindow, fLayout.thumbnail.positionScale);
                }
            }
        }
        SaveViewerLayout(fLayoutFile, fLayout);
    }

    void Viewer::ResetWindowLayout()
    {
        fRestoreThumbnailPopoutPending = false;
        if (fThumbnailPopoutWindow.IsCreated())
            std::ignore = fThumbnailPopoutWindow.SetVisible(false);
        fThumbnailPopoutRequestedVisible    = false;
        fShowSubImagePanel                  = true;
        fShowThumbnailPanel                 = false;
        fInterface.thumbnailPanel           = false;
        fThumbnailPanelVisibilityOverridden = false;
        fThumbnailPanelHiddenForEmptyFolder = false;
        fWindow.ResetPanelSizes();
        fWindow.GetThumbnailControl().SetDisplayScale(1.f);
        ApplyInterface(true);
        std::ignore = fWindow.SetWindowMode(LWS::WindowMode::Windowed);
        NotifyTrayViewStateChanged();
        std::ignore                  = fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Restored);
        std::ignore                  = fWindow.GetWindow().RequestPlacement({.clientSize = fDefaultMainClientSize});
        std::ignore                  = fWindow.GetWindow().Center(LWS::CenterTarget::PrimaryMonitor);
        fLayout                      = {};
        fLayout.main.clientSize      = fDefaultMainClientSize;
        fLayout.sidebarVisible       = true;
        fLayout.sidebarWidth         = 160.f;
        fLayout.thumbnailPanelHeight = 240.f;
        fLayout.thumbnail.clientSize = {820, 180};
        fLayout.thumbnailZoom        = 1.f;
        fLayout.hasThumbnailGeometry = false;
        SaveWindowLayout();
    }

    void Viewer::RestoreThumbnailPopoutIfReady()
    {
        if (fRestoreThumbnailPopoutPending && !fWindow.GetThumbnailControl().Files().empty())
        {
            fRestoreThumbnailPopoutPending = false;
            OpenThumbnailPopout();
        }
    }

    void Viewer::RestoreThumbnailPopoutAttachment()
    {
        if (!fThumbnailAttachmentRestorePending || !fThumbnailSnapToMain || !fThumbnailPopoutWindow.IsVisible() ||
            !fWindow.GetWindow().IsVisible())
            return;

        auto result = fThumbnailPopoutWindow.RestoreSnappingAttachment(fWindow.GetWindow());
        if (result != LWS::Result::Success || !fThumbnailPopoutWindow.GetSnappingState().attachedToLeader)
        {
            std::ignore = LWS::PlaceWindowNear(fThumbnailPopoutWindow, fWindow.GetWindow(),
                                               LWS::WindowPlacementHint::NearOwner, 0);
            result      = fThumbnailPopoutWindow.RestoreSnappingAttachment(fWindow.GetWindow());
        }
        if (result == LWS::Result::Success && fThumbnailPopoutWindow.GetSnappingState().attachedToLeader)
            fThumbnailAttachmentRestorePending = false;
    }

    void Viewer::UpdateThumbnailResidencyIndicators()
    {
        if ((!fShowThumbnailPanel && !fThumbnailPopoutWindow.IsVisible()) || !fSession.fImageResidencyCache)
            return;

        auto& control = fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl ? *fThumbnailPopoutControl
                                                                                      : fWindow.GetThumbnailControl();
        const auto viewport = control.GetViewport();
        const auto& files   = control.Files();
        for (size_t index = viewport.first; index < viewport.last; ++index)
        {
            const auto state = fSession.fImageResidencyCache->getResidencyState(files[index],
                                                                                ImageResidencyCacheItemType::FullSize);
            const auto indicator = state == ResidencyState::Resident ? ThumbnailControl::ResidencyIndicator::Resident
                                   : fThumbnailLoadingFile == files[index]
                                       ? ThumbnailControl::ResidencyIndicator::Loading
                                       : ThumbnailControl::ResidencyIndicator::Hidden;
            control.SetResidencyIndicator(index, indicator);
        }
    }

    LWS::BitmapSharedPtr Viewer::GetThumbnailBitmap(const ImageResidencyCacheValue& image)
    {
        if (!image)
            return {};
        const auto found = fThumbnailBitmaps.find(image);
        if (found != fThumbnailBitmaps.end())
            return found->second;

        auto bitmap = std::make_shared<LWS::Bitmap>(MakeBgraBitmapView(*image));
        fThumbnailBitmaps.emplace(image, bitmap);
        return bitmap;
    }

    void Viewer::OnThumbnailResidencyChanged(const ImageResidencyChanged& change)
    {
        const auto itemType = std::get<1>(change.key);
        const auto& file    = std::get<0>(change.key);
        if (itemType == ImageResidencyCacheItemType::Thumbnail)
        {
            const auto& files = fWindow.GetThumbnailControl().Files();
            if (change.state == ResidencyState::Resident && change.value &&
                (fShowThumbnailPanel || fThumbnailPopoutWindow.IsVisible()))
            {
                // Watcher insertions can invalidate a queued index or clear its task entry before the decode finishes.
                // The path is the stable identity, so resolve the current slot when the cache publishes the result.
                if (const auto index = detail::FindThumbnailFileIndex(files, file, fThumbnailTasks))
                {
                    auto bitmap = GetThumbnailBitmap(change.value);
                    fWindow.GetThumbnailControl().SetThumbnail(*index, bitmap);
                    if (fThumbnailPopoutControl)
                        fThumbnailPopoutControl->SetThumbnail(*index, std::move(bitmap));
                }
            }
            fThumbnailTasks.erase(file);
            QueueBackgroundThumbnailBatch();
        }
        else if (itemType == ImageResidencyCacheItemType::FullSize)
        {
            if (fThumbnailLoadingFile == file && change.state != ResidencyState::Pending)
            {
                fThumbnailLoadingFile.reset();
                fThumbnailAnimationTimer.SetInterval(0);
            }

            if (fShowThumbnailPanel || fThumbnailPopoutWindow.IsVisible())
            {
                auto& control       = fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                          ? *fThumbnailPopoutControl
                                          : fWindow.GetThumbnailControl();
                const auto viewport = control.GetViewport();
                const auto& files   = control.Files();
                for (size_t index = viewport.first; index < viewport.last; ++index)
                {
                    if (files[index] == file)
                    {
                        const auto indicator = change.state == ResidencyState::Resident
                                                   ? ThumbnailControl::ResidencyIndicator::Resident
                                               : fThumbnailLoadingFile == file
                                                   ? ThumbnailControl::ResidencyIndicator::Loading
                                                   : ThumbnailControl::ResidencyIndicator::Hidden;
                        control.SetResidencyIndicator(index, indicator);
                        break;
                    }
                }
            }
        }
    }

    void Viewer::OnCountingColorsCompleted(const CountColorsData& result)
    {
        if (fSession.CompleteColorCount(result, GetImageInfoVisible()) && GetImageInfoVisible())
            ShowImageInfo();
    }

    void Viewer::HandleFileChange(const IFileWatcher::FileChangedEventArgs& data, bool refreshThumbnails)
    {
        OnFileChangedImpl(&data);
        if (data.fileOp == IFileWatcher::FileChangedOp::Modified && fSession.fBrowseSessionController &&
            fSession.fImageResidencyCache &&
            data.folderID == fSession.fBrowseSessionController->GetActiveFolderID())
        {
            const auto changedFile = (std::filesystem::path(data.folder) / data.fileName).native();
            fSession.fImageResidencyCache->removeResidency(changedFile,
                                                           ImageResidencyCacheItemType::Thumbnail);
            const auto clearThumbnail = [&changedFile](ThumbnailControl& control)
            {
                const auto& files = control.Files();
                for (size_t index = 0; index < files.size(); ++index)
                    if (files[index] == changedFile)
                        control.SetThumbnail(index, {});
            };
            clearThumbnail(fWindow.GetThumbnailControl());
            if (fThumbnailPopoutControl)
                clearThumbnail(*fThumbnailPopoutControl);

            if (fShowThumbnailPanel || fThumbnailPopoutWindow.IsVisible())
            {
                auto& control = fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                    ? *fThumbnailPopoutControl
                                    : fWindow.GetThumbnailControl();
                UpdateThumbnailRequests(control.GetViewport());
            }
        }
        BrowseSessionController::BrowseSessionResult result;
        if (fSession.fBrowseSessionController)
            result = fSession.fBrowseSessionController->OnFileChanged(data, refreshThumbnails);
        if (refreshThumbnails && (data.fileOp == IFileWatcher::FileChangedOp::Add ||
                                  data.fileOp == IFileWatcher::FileChangedOp::Remove ||
                                  data.fileOp == IFileWatcher::FileChangedOp::Rename))
            RefreshThumbnailFiles();
        UpdateTitle();
        ApplyBrowseSessionResult(result);
    }

    void Viewer::CompleteInitialFolderIndex(InitialFolderIndex& index)
    {
        if (DiscardObsoleteInitialFolderIndex())
            return;
        auto changes = std::exchange(fSession.fInitialFolderChanges, {});
        auto& browse = *fSession.fBrowseSessionController;
        if (!browse.CompleteInitialFolderIndex(std::move(index.snapshot), index.sortOrder))
            return;
        if (index.failure)
            ReportHandledException(index.failure);
        // The watch started before enumeration. Replay changes before publishing the thumbnail list.
        for (const auto& change : changes)
            HandleFileChange(change, false);

        if (index.openFolder)
            (void) browse.RequestInitialFolderImage();
#ifdef LWS_HAS_WAYLAND_BACKEND
        else if (browse.IsCurrentFile(GetOpenedFileName()) && IsOpenedImageIsAFile())
        {
            fStartupPrefetchFile = GetOpenedFileName();
            if (!fResizeInProgress)
                fResizeIdleTimer.SetInterval(250);
        }
#endif
        RefreshThumbnailFiles();
        UpdateTitle();
    }

    bool Viewer::DiscardObsoleteInitialFolderIndex()
    {
        if (fSession.fBrowseSessionController && fSession.fBrowseSessionController->IsInitialFolderIndexPending())
            return false;
        fSession.fDeferredInitialFolderIndex.reset();
        fSession.fInitialFolderChanges.clear();
        return true;
    }

    void Viewer::OnMessageFromBackgroundThread(ViewerCompletion& completion)
    {
        std::visit(
            [this](auto& data)
            {
                using T = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<T, FileAssociationNotice>)
                {
                    if (fShell.associationNotice)
                        fShell.associationNotice(data);
                }
                else if constexpr (std::is_same_v<T, IFileWatcher::FileChangedEventArgs>)
                {
                    const auto& browse = fSession.fBrowseSessionController;
                    if (browse && browse->IsInitialFolderIndexPending() && data.folderID == browse->GetActiveFolderID())
                        fSession.fInitialFolderChanges.push_back(std::move(data));
                    else
                        HandleFileChange(data);
                }
                else if constexpr (std::is_same_v<T, FileIndexResidencyReadyData>)
                    OnFileIndexResidencyReady(data.fileName, data.image);
                else if constexpr (std::is_same_v<T, CandidateResidencyReadyData>)
                {
                    const auto result = !fSession.fBrowseSessionController
                                            ? BrowseSessionController::BrowseSessionResult{}
                                        : data.folderLoad
                                            ? fSession.fBrowseSessionController->OnFolderOpenCandidateReady(data)
                                            : fSession.fBrowseSessionController->OnBrowseCandidateReady(data);
                    if (data.folderLoad && result.action == BrowseSessionController::BrowseSessionAction::DisplayImage)
                        RefreshThumbnailFiles();
                    ApplyBrowseSessionResult(result);
                }
                else if constexpr (std::is_same_v<T, InitialFolderIndex>)
                {
#ifdef LWS_HAS_WAYLAND_BACKEND
                    // Keep the scan result in the session so a replacement presenter can finish publishing it.
                    if (fResizeInProgress)
                    {
                        if (DiscardObsoleteInitialFolderIndex())
                            return;
                        fSession.fDeferredInitialFolderIndex = std::move(data);
                        return;
                    }
#endif
                    CompleteInitialFolderIndex(data);
                }
                else if constexpr (std::is_same_v<T, CountColorsData>)
                    OnCountingColorsCompleted(data);
                else if constexpr (std::is_same_v<T, ImageResidencyChanged>)
                    OnThumbnailResidencyChanged(data);
            },
            completion.data);
    }

    bool Viewer::JumpFiles(FolderFileList::index_type step)
    {
        return fSession.fBrowseSessionController != nullptr && fSession.fBrowseSessionController->JumpFiles(step);
    }

    bool Viewer::LoadClipboardText(const LLUtils::native_string_type& text)
    {
        // Rasterization is synchronous and GetBitmap returns its own image owner, so the helper needs no heap lifetime.
        TextRasterizer textImage(fFreeType.get());
        textImage.SetFontPath(fLabelManager.GetFontPath());
        textImage.SetText(text);
        textImage.SetDPI(static_cast<uint32_t>(std::lround(fDPIadjustmentFactor.x * 96.0)),
                         static_cast<uint32_t>(std::lround(fDPIadjustmentFactor.y * 96.0)));
        textImage.SetFontSize(10);
        textImage.SetOutlineWidth(0);
        textImage.SetTextColor({48, 48, 48, 255});
        textImage.SetUseMetaText(false);
        textImage.SetBackgroundColor(LLUtils::Color(255, 255, 255, 255));
        if (auto pixels = textImage.GetBitmap())
        {
            LoadOivImage(ViewerImage{.pixels = std::move(pixels), .source = ImageSource::ClipboardText});
            return true;
        }
        return false;
    }

    OperationResult Viewer::CopyVisibleToClipBoard()
    {
        OperationResult result = ImageEditPolicy::ValidateSelectionOperation(
            IsImageOpen(), fSelectionRect.GetSelectionRect().IsEmpty());
        if (result == OperationResult::Success)
        {
            result                               = OperationResult::UnkownError;
            LLUtils::RectI32 imageSpaceSelection = ClientToImageRounded(fSelectionRect.GetSelectionRect());
            auto cropped                         = IMUtil::ImageUtil::CropImage(
                fSession.fImageState.GetRetainedImage(ImageProcessingStage::RenderFormat), imageSpaceSelection);

            if (cropped != nullptr)
            {
                // 2. Flip the image vertically and convert it to BGRA for the clipboard.
                auto flipped = IMUtil::ImageUtil::Transform(
                    {IMUtil::AxisAlignedRotation::None, IMUtil::AxisAlignedFlip::Vertical}, cropped);
                if (flipped != nullptr && SetClipboardImage(flipped))
                    result = OperationResult::Success;
            }
        }
        return result;
    }

    OperationResult Viewer::CropVisibleImage()
    {
        OperationResult result = ImageEditPolicy::ValidateSelectionOperation(
            IsImageOpen(), fSelectionRect.GetSelectionRect().IsEmpty());
        if (result == OperationResult::Success)
        {
            result                        = OperationResult::UnkownError;
            LLUtils::RectI32 imageRectInt = ClientToImageRounded(fSelectionRect.GetSelectionRect());
            auto cropped                  = IMUtil::ImageUtil::CropImage(
                fSession.fImageState.GetRetainedImage(ImageProcessingStage::GeometricTransform), imageRectInt);

            if (cropped != nullptr)
            {
                auto oivCropped = ViewerImage{.pixels     = cropped,
                                              .metadata   = fSession.fImageState.GetOpenedImage()->metadata,
                                              .source     = ImageSource::GeneratedByLib,
                                              .sourceName = fSession.fImageState.GetOpenedImage()->sourceName};
                LoadOivImage(oivCropped);
                CancelSelection();
                result = OperationResult::Success;
            }
        }
        return result;
    }

    OperationResult Viewer::CutSelectedArea()
    {
        // Please note that currently this function works on the rasterized image, a more general solution is needed
        // to work on a previous stage image.
        OperationResult result = ImageEditPolicy::ValidateSelectionOperation(
            IsImageOpen(), fSelectionRect.GetSelectionRect().IsEmpty());
        if (result == OperationResult::Success)
        {
            result                        = OperationResult::UnkownError;
            auto rasterized               = fSession.fImageState.GetRetainedImage(ImageProcessingStage::RenderFormat);
            LLUtils::RectI32 subImageRect = ClientToImageRounded(fSelectionRect.GetSelectionRect());

            const LLUtils::RectI32 imageRect = {{0, 0},
                                                {static_cast<int32_t>(rasterized->GetWidth()),
                                                 static_cast<int32_t>(rasterized->GetHeight())}};

            subImageRect = subImageRect.Intersection(imageRect);

            if (subImageRect.IsEmpty() == false)
            {
                if (SetClipboardImage(IMUtil::ImageUtil::GetSubImage(rasterized, subImageRect)))
                {
                    auto& texelInfo = IMCodec::GetTexelInfo(
                        fSession.fImageState.GetRetainedImage(ImageProcessingStage::RenderFormat)
                            ->GetOriginalTexelFormat());
                    bool hasOpacityChannel = false;
                    for (auto& channel : texelInfo.channles)
                        if (channel.semantic == IMCodec::ChannelSemantic::Opacity)
                        {
                            hasOpacityChannel = true;
                            break;
                        }

                    const auto fillColor = hasOpacityChannel ? LLUtils::Color(0, 0, 0, 0)
                                                             : LLUtils::Color(0, 0, 0, 255);
                    auto colorFilled     = IMUtil::ImageUtil::FillColor(fSession.fImageState.GetRetainedImage(
                                                                            ImageProcessingStage::RenderFormat),
                                                                        subImageRect, fillColor);

                    if (colorFilled != nullptr)
                    {
                        auto oivColorFilled = ViewerImage{
                            .pixels     = colorFilled,
                            .metadata   = fSession.fImageState.GetOpenedImage()->metadata,
                            .source     = ImageSource::GeneratedByLib,
                            .sourceName = fSession.fImageState.GetOpenedImage()->sourceName};
                        auto lastState                    = fSession.fResetTransformationMode;
                        fSession.fResetTransformationMode = ResetTransformationMode::DoNothing;
                        LoadOivImage(oivColorFilled);
                        fSession.fResetTransformationMode = lastState;
                        CancelSelection();
                        result = OperationResult::Success;
                    }
                }
            }
        }
        return result;
    }

    void Viewer::CompleteInitialization()
    {
        fPostInitDeferredUntilShown = false;
        if (!fIsInitializationComplete)
        {
            fIsInitializationComplete = true;
            PostInitOperations();
        }
    }

    void Viewer::CompleteInitializationIfReady()
    {
        if (!fPostInitDeferredUntilShown)
            CompleteInitialization();
    }

    void Viewer::PerformReloadFile(const LLUtils::native_string_type& requestedFile)
    {
        HandleReloadAction(fFileReloadPolicy.OnPendingReloadRequested(requestedFile), requestedFile);
    }

    void Viewer::ProcessCurrentFileChanged()
    {
        HandleReloadAction(fFileReloadPolicy.OnCurrentFileChanged(GetOpenedFileName(), GetAppActive()),
                           GetOpenedFileName());
    }

    bool Viewer::LoadFileOrFolder(const LLUtils::native_string_type& filePath, IMCodec::PluginTraverseMode traverseMode)
    {
        const auto clientSize = fWindow.GetWindow().GetClientAreaMetrics().logical;
        return ProcessImageLoadResult(fSession.fImageOpenController->LoadFileOrFolder(
            filePath, traverseMode, ImageLoadContext{static_cast<int>(clientSize.x), static_cast<int>(clientSize.y)}));
    }

}  // namespace OIV
