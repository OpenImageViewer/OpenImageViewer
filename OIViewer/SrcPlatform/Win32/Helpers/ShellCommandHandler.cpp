#include "Helpers/ShellCommandHandler.h"

#include "PhotoshopFinder.h"

#include <Windows.h>
#include <ShlObj.h>

#include <OIVAppCore/GoogleMapsUriPolicy.h>

#include <LLUtils/PlatformUtility.h>
#include <LLUtils/StringUtility.h>

namespace OIV
{
    bool ShellCommandHandler::RevealFile(const LLUtils::native_string_type& path)
    {
        if (path.empty())
            return false;
        PIDLIST_ABSOLUTE item = ILCreateFromPathW(path.c_str());
        if (item == nullptr)
            return false;
        const HRESULT result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        ILFree(item);
        return SUCCEEDED(result);
    }

    LLUtils::native_string_type ShellCommandHandler::Execute(const CommandManager::CommandRequest& request,
                                                             const LLUtils::native_string_type& openedFileName,
                                                             const ViewerImage* openedImage)
    {
        const std::string command          = request.args.GetArgValue("cmd");
        LLUtils::native_string_type result = LLUtils::StringUtility::ToWString(request.displayName);

        if (command == "openUrl")
        {
            const auto url = LLUtils::StringUtility::ToNativeString(request.args.GetArgValue("url"));
            if (reinterpret_cast<INT_PTR>(
                    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWDEFAULT)) <= 32)
                result = LLUTILS_TEXT("Unable to open the website");
        }
        else if (command == "newWindow")
        {
            ShellExecute(nullptr, LLUTILS_TEXT("open"),
                         LLUtils::StringUtility::ToNativeString(LLUtils::PlatformUtility::GetExePath()).c_str(),
                         openedFileName.c_str(), nullptr, SW_SHOWDEFAULT);
        }
        else if (command == "openPhotoshop")
        {
            const LLUtils::native_string_type photoshopApplicationPath = PhotoshopFinder::FindPhotoshop();
            if (photoshopApplicationPath.empty() == false)
                ShellExecute(nullptr, LLUTILS_TEXT("open"), photoshopApplicationPath.c_str(), openedFileName.c_str(),
                             nullptr, SW_SHOWDEFAULT);
        }
        else if (command == "openWithGoogleMaps")
        {
            const auto uri = GoogleMapsUriPolicy::BuildUri(openedImage);
            if (uri.has_value())
            {
                ShellExecute(nullptr, LLUTILS_TEXT("open"), uri->c_str(), nullptr, nullptr, SW_SHOWDEFAULT);
            }
            else
                result = LLUTILS_TEXT("No geo location data found");
        }
        else if (command == "containingFolder")
        {
            if (openedFileName.empty() == false)
                if (!RevealFile(openedFileName))
                    result = LLUTILS_TEXT("Unable to reveal the file");
        }
        else if (command == "openWith")
        {
            if (openedFileName.empty() == false)
                ShellExecute(nullptr, LLUTILS_TEXT("open"),
                             LLUtils::StringUtility::ToNativeString(request.args.GetArgValue("app")).c_str(),
                             openedFileName.c_str(), nullptr, SW_SHOWDEFAULT);
        }

        return result;
    }
}  // namespace OIV
