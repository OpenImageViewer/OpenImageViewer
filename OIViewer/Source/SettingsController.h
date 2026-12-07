#pragma once
#include <LWSSettings/SettingsEditor.hpp>
#include <OIVAppCore/FileAssociationModel.h>
#include <set>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace OIV
{
    class SettingsProfile
    {
      public:

        LWSSettings::Status Load(LWSSettings::SettingsDocument& document, const std::filesystem::path& path);
        LWSSettings::Status Save(const std::filesystem::path& path, const LWSSettings::Values& values);

      private:

        nlohmann::json fOriginal;
        nlohmann::json fBaseline;
    };

    class SettingsController
    {
      public:

        using Apply = std::function<void(const std::string&, const LWSSettings::Value&)>;
        SettingsController(LWS::PlatformContext& platform, std::filesystem::path resources,
                           std::filesystem::path settings, Apply apply, std::set<std::string> extensions = {},
                           std::filesystem::path associationDirectory = {},
                           LWS::WindowPlacement windowPlacement = {{}, {640, 520}}, double positionScale = 1.0,
                           std::function<void(const LWS::WindowPlacement&, double)> placementChanged = {});
        LWSSettings::Status Show(LWS::Window* owner = nullptr, std::string_view target = {});
        void ApplyPending(const Apply& apply) const;
        void SetMainWindowMinimized(bool minimized);

      private:

        LWSSettings::Status LoadProfile();
        void UpdateWindowPlacement(LWS::Window& window);
        std::filesystem::path fTemplate;
        std::filesystem::path fSettings;
        LWS::WindowPlacement fWindowPlacement{{}, {640, 520}};
        double fWindowPositionScale = 1.0;
        std::function<void(const LWS::WindowPlacement&, double)> fPlacementChanged;
        SettingsProfile fProfile;
        Apply fApply;
        bool fLoaded = false;
        LWSSettings::Values fConfirmed;
        LWSSettings::Values fSaved;
        FileAssociationModel fAssociations;
        std::unique_ptr<LWSSettings::SettingsEditor> fEditor;
        LWSUI::Event<void(const LWSSettings::Change&)>::Connection fChange;
        LWSUI::Event<void()>::Connection fHidden;
        LWSUI::Event<void(const LWSUI::Input&, bool&)>::Connection fKeys;
        LWS::EventConnection fWindowEvents;
        LWS::Window* fObservedWindow{};
        std::optional<LWS::WindowShowState> fStateBeforeMainMinimize;
    };
}  // namespace OIV
