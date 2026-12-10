#pragma once

#include <LWSSettings/SettingsEditor.hpp>
#include <IImagePlugin.h>
#include <LWS/Platform.hpp>
#include <functional>
#include <memory>

namespace OIV
{
    class ImageEncodeSettingsController
    {
      public:

        using Encode = std::function<IMCodec::ImageResult(const IMCodec::Parameters&)>;

        explicit ImageEncodeSettingsController(LWS::PlatformContext& platform);
        ~ImageEncodeSettingsController();
        LWSSettings::Status Show(const std::filesystem::path& outputPath,
                                 const IMCodec::ListParameterDescriptors& parameters, Encode encode);

      private:

        LWSSettings::Status Save(const LWSSettings::Values& values);
        LWS::PlatformContext& fPlatform;
        Encode fEncode;
        std::unique_ptr<LWSSettings::SettingsEditor> fEditor;
        LWSUI::Event<void()>::Connection fPersistence;
        LWSUI::Event<void()>::Connection fHidden;
        std::shared_ptr<int> fLifetime = std::make_shared<int>(0);
        std::shared_ptr<int> fEditorSession;
    };
}  // namespace OIV
