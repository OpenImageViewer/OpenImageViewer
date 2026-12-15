#include "Helpers/ShellCommandHandler.h"

#include <OIVAppCore/GoogleMapsUriPolicy.h>

#include <LLUtils/PlatformUtility.h>

#include <gio/gio.h>

#include <filesystem>
#include <vector>

namespace OIV
{
    namespace
    {
        bool IsUnavailableError(const GError* error)
        {
            return error != nullptr && error->domain == G_DBUS_ERROR &&
                   (error->code == G_DBUS_ERROR_SERVICE_UNKNOWN || error->code == G_DBUS_ERROR_NAME_HAS_NO_OWNER ||
                    error->code == G_DBUS_ERROR_UNKNOWN_INTERFACE || error->code == G_DBUS_ERROR_UNKNOWN_METHOD);
        }
    }  // namespace

    bool ShellCommandHandler::RevealFile(const LLUtils::native_string_type& fileName)
    {
        if (fileName.empty())
            return false;
        const std::filesystem::path path(fileName);
        GError* error{};
        char* targetUri = g_filename_to_uri(path.c_str(), nullptr, &error);
        char* parentUri = g_filename_to_uri(path.parent_path().c_str(), nullptr, nullptr);
        if (targetUri == nullptr || parentUri == nullptr)
        {
            g_clear_error(&error);
            g_free(targetUri);
            g_free(parentUri);
            return false;
        }

        GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
        const char* uris[]{targetUri, nullptr};
        GVariant* reply = bus != nullptr ? g_dbus_connection_call_sync(bus, "org.freedesktop.FileManager1",
                                                                       "/org/freedesktop/FileManager1",
                                                                       "org.freedesktop.FileManager1", "ShowItems",
                                                                       g_variant_new("(^ass)", uris, ""), nullptr,
                                                                       G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error)
                                         : nullptr;
        bool success    = reply != nullptr;
        if (!success && IsUnavailableError(error))
        {
            g_clear_error(&error);
            success = g_app_info_launch_default_for_uri(parentUri, nullptr, &error) != FALSE;
        }
        if (reply != nullptr)
            g_variant_unref(reply);
        if (bus != nullptr)
            g_object_unref(bus);
        g_clear_error(&error);
        g_free(targetUri);
        g_free(parentUri);
        return success;
    }

    LLUtils::native_string_type ShellCommandHandler::Execute(const CommandManager::CommandRequest& request,
                                                             const LLUtils::native_string_type& openedFileName,
                                                             const ViewerImage* openedImage)
    {
        const std::string command          = request.args.GetArgValue("cmd");
        LLUtils::native_string_type result = request.displayName;
        if (command == "openUrl")
        {
            const auto url = request.args.GetArgValue("url");
            GError* error{};
            if (!g_app_info_launch_default_for_uri(url.c_str(), nullptr, &error))
                result = "Unable to open the website";
            g_clear_error(&error);
        }
        else if (command == "newWindow")
        {
            std::vector<std::string> arguments{LLUtils::PlatformUtility::GetExePath()};
            if (!openedFileName.empty())
                arguments.emplace_back(openedFileName);

            // Pass the filename as one argv element so spaces and shell characters in paths remain literal.
            std::vector<char*> argv;
            argv.reserve(arguments.size() + 1);
            for (auto& argument : arguments)
                argv.push_back(argument.data());
            argv.push_back(nullptr);

            GError* error{};
            if (!g_spawn_async(nullptr, argv.data(), nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, &error))
                result = "Unable to open image in a new window";
            g_clear_error(&error);
        }
        else if (command == "openWithGoogleMaps")
        {
            const auto uri = GoogleMapsUriPolicy::BuildUri(openedImage);
            if (uri.has_value())
            {
                GError* error{};
                if (!g_app_info_launch_default_for_uri(uri->c_str(), nullptr, &error))
                    result = "Unable to open the website";
                g_clear_error(&error);
            }
            else
            {
                result = "No geo location data found";
            }
        }
        else if (command == "containingFolder" && !RevealFile(openedFileName))
        {
            result = "Unable to reveal the file";
        }
        return result;
    }
}  // namespace OIV
