#include "Viewer.h"

#include <ImageUtil/ImageUtil.h>
#include <LWS/TextClipboard.hpp>
#include "ClipboardImage.h"

#include <LLUtils/Exception.h>

#include <gio/gio.h>
#include <gtk/gtk.h>

#include <limits>
#include <string>
#include <vector>

namespace OIV
{
    void Viewer::DeleteFile(const LLUtils::native_string_type& fileNameToRemove, bool permanently)
    {
        if (fileNameToRemove.empty())
            return;

        GFile* file                  = g_file_new_for_path(fileNameToRemove.c_str());
        GError* error                = nullptr;
        const bool removesOpenedFile = fileNameToRemove == GetOpenedFileName();
        if (removesOpenedFile)
            fRequestedFileForRemoval = fileNameToRemove;
        const gboolean removed = permanently ? g_file_delete(file, nullptr, &error)
                                             : g_file_trash(file, nullptr, &error);
        g_object_unref(file);

        if (removed != FALSE && removesOpenedFile)
        {
            ProcessRemovalOfOpenedFile(fileNameToRemove);
        }
        else if (removed == FALSE)
        {
            if (removesOpenedFile)
                fRequestedFileForRemoval.clear();
            std::string message = permanently ? "Unable to delete file" : "Unable to move file to trash";
            if (error != nullptr)
            {
                message += ": ";
                message += error->message;
                g_error_free(error);
            }
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::RuntimeError, message);
        }
    }

    void Viewer::PasteFromClipBoard(ClipboardPasteCompletion completion)
    {
        const auto sequence = ++fClipboardPasteSequence;
        const auto lifetime = fUiWeakLifetime;
        const auto finish = [this, lifetime, sequence, completion = std::move(completion)](
                                ClipboardPasteResult result) mutable
        {
            if (lifetime.expired())
                return;
            if (sequence != fClipboardPasteSequence)
                result = ClipboardPasteResult::Cancelled;
            if (completion)
                completion(result);
        };
        LWS::RequestClipboardMimeData(
            fWindow.GetWindow(), {"image/png", "image/jpeg", "image/webp", "image/bmp"},
            [this, lifetime, sequence, finish](LWS::ClipboardResult result, [[maybe_unused]] std::string mimeType,
                                               std::vector<std::byte> data) mutable
            {
                if (lifetime.expired())
                    return;
                if (sequence != fClipboardPasteSequence)
                {
                    finish(ClipboardPasteResult::Cancelled);
                    return;
                }
                if (result == LWS::ClipboardResult::Success && !data.empty())
                {
                    auto image = LinuxClipboard::DecodeImage(data);
                    if (image != nullptr)
                    {
                        LoadOivImage(ViewerImage{.pixels = std::move(image), .source = ImageSource::Clipboard});
                        finish(ClipboardPasteResult::Image);
                        return;
                    }
                }

                LWS::RequestClipboardMimeData(
                    fWindow.GetWindow(), {"text/plain;charset=utf-8", "text/plain"},
                    [this, lifetime, sequence, finish](LWS::ClipboardResult textResult, std::string,
                                                       std::vector<std::byte> textData) mutable
                    {
                        if (lifetime.expired())
                            return;
                        if (sequence != fClipboardPasteSequence)
                        {
                            finish(ClipboardPasteResult::Cancelled);
                            return;
                        }
                        if (textResult == LWS::ClipboardResult::Success && !textData.empty())
                        {
                            const std::string text(reinterpret_cast<const char*>(textData.data()), textData.size());
                            const LLUtils::native_string_type nativeText(text.c_str());
                            if (!nativeText.empty())
                            {
                                if (LoadClipboardText(nativeText))
                                {
                                    finish(ClipboardPasteResult::Text);
                                    return;
                                }
                            }
                        }
                        finish(ClipboardPasteResult::NothingUsable);
                    });
            });
    }

    bool Viewer::SetClipboardImage(IMCodec::ImageSharedPtr image)
    {
        if (gtk_init_check(nullptr, nullptr) == FALSE)
            return false;

        auto clipboardImage = IMUtil::ImageUtil::ConvertImageWithNormalization(image,
                                                                               IMCodec::TexelFormat::I_R8_G8_B8_A8,
                                                                               false);
        if (clipboardImage == nullptr)
            return false;

        if (clipboardImage->GetWidth() > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
            clipboardImage->GetHeight() > static_cast<uint32_t>(std::numeric_limits<int>::max()))
        {
            return false;
        }

        GdkPixbuf* pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, static_cast<int>(clipboardImage->GetWidth()),
                                           static_cast<int>(clipboardImage->GetHeight()));
        if (pixbuf == nullptr)
            return false;

        const int destinationRowStride = gdk_pixbuf_get_rowstride(pixbuf);
        const size_t rowBytes          = static_cast<size_t>(clipboardImage->GetWidth()) * 4;
        const size_t sourcePitch       = clipboardImage->GetRowPitchInBytes();
        const auto* sourcePixels       = clipboardImage->GetBuffer();
        auto* destinationPixels        = reinterpret_cast<std::byte*>(gdk_pixbuf_get_pixels(pixbuf));
        if (destinationRowStride <= 0 || static_cast<size_t>(destinationRowStride) < rowBytes ||
            sourcePitch < rowBytes || sourcePixels == nullptr || destinationPixels == nullptr)
        {
            g_object_unref(pixbuf);
            return false;
        }
        const size_t destinationPitch = static_cast<size_t>(destinationRowStride);
        for (uint32_t row = 0; row < clipboardImage->GetHeight(); ++row)
        {
            std::memcpy(destinationPixels + static_cast<size_t>(row) * destinationPitch,
                        sourcePixels + static_cast<size_t>(row) * sourcePitch, rowBytes);
        }

        GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_image(clipboard, pixbuf);
        gtk_clipboard_set_can_store(clipboard, nullptr, 0);
        gtk_clipboard_store(clipboard);
        g_object_unref(pixbuf);
        return true;
    }

    bool Viewer::ConfirmFileReload(const LLUtils::native_string_type& requestedFile)
    {
        bool accepted = false;
        if (gtk_init_check(nullptr, nullptr) != FALSE)
        {
            GtkWidget* dialog = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                                       GTK_BUTTONS_YES_NO, "Reload the file: %s?",
                                                       requestedFile.c_str());
            accepted          = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_YES;
            gtk_widget_destroy(dialog);
        }
        return accepted;
    }
}  // namespace OIV
