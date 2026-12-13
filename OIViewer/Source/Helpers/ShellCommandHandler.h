#pragma once

#include <OIVAppCore/CommandManager.h>

#include <OIVAppCore/ViewerImage.h>

#include <string>

namespace OIV
{
    class ShellCommandHandler
    {
      public:

        [[nodiscard]] static bool RevealFile(const LLUtils::native_string_type& path);
        static LLUtils::native_string_type Execute(const CommandManager::CommandRequest& request,
                                                   const LLUtils::native_string_type& openedFileName,
                                                   const ViewerImage* openedImage);
    };
}  // namespace OIV
