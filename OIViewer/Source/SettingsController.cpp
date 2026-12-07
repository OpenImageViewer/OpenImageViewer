#include "SettingsController.h"
#include "UI/FileAssociationPanel.h"
#include "WindowPlacement.h"
#include <LWSSettings/SettingsStorage.hpp>
#include <OIVShared/AtomicFile.h>
#include <cmath>
#include <fstream>
#include <limits>
#include <span>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <LWS/Win32/WindowExtensions.hpp>
#endif

namespace OIV
{
    namespace
    {
        using Json = nlohmann::json;

        LWSSettings::Status ReadProfile(const std::filesystem::path& path, Json& result)
        {
            try
            {
                std::ifstream input(path, std::ios::binary);
                if (!input)
                    return std::unexpected(LWSSettings::Error{path.string(), "Cannot open settings profile"});
                input >> result;
                if (!result.is_object())
                    return std::unexpected(LWSSettings::Error{path.string(), "Settings profile must be an object"});
                return {};
            }
            catch (const std::exception& error)
            {
                return std::unexpected(LWSSettings::Error{path.string(), error.what()});
            }
        }

        const Json* FindValue(const Json& profile, const std::string& id)
        {
            const Json::json_pointer pointer("/" + id);
            return profile.contains(pointer) ? &profile.at(pointer) : nullptr;
        }

        void CollectValues(const std::vector<LWSSettings::Definition>& definitions, const Json& profile, Json& values)
        {
            for (const auto& definition : definitions)
            {
                if (const auto* group = std::get_if<LWSSettings::GroupDefinition>(&definition.content))
                {
                    CollectValues(group->children, profile, values);
                    continue;
                }
                if (!std::holds_alternative<LWSSettings::SettingDefinition>(definition.content))
                    continue;
                const auto& setting = std::get<LWSSettings::SettingDefinition>(definition.content);
                const Json* value   = FindValue(profile, setting.id);
                if (!value)
                    continue;
                Json normalized = *value;
                if (std::holds_alternative<LWSSettings::IntegerDefinition>(setting.specification) &&
                    normalized.is_number_float())
                {
                    const double number = normalized.get<double>();
                    if (std::isfinite(number) && std::trunc(number) == number &&
                        number >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                        number < -static_cast<double>(std::numeric_limits<int64_t>::min()))
                        normalized = static_cast<int64_t>(number);
                }
                values[setting.id] = std::move(normalized);
            }
        }
    }  // namespace

    LWSSettings::Status SettingsProfile::Load(LWSSettings::SettingsDocument& document,
                                              const std::filesystem::path& path)
    {
        Json profile;
        if (auto result = ReadProfile(path, profile); !result)
            return result;
        try
        {
            Json values = Json::object();
            CollectValues(document.Definitions(), profile, values);
            auto result = LWSSettings::SettingsStorage::LoadValues(document, {{"version", 1}, {"values", values}});
            if (!result)
                return result;
            fOriginal = std::move(profile);
            fBaseline = LWSSettings::SettingsStorage::EncodeValues(document.WorkingValues()).at("values");
            return {};
        }
        catch (const std::exception& error)
        {
            return std::unexpected(LWSSettings::Error{path.string(), error.what()});
        }
    }

    LWSSettings::Status SettingsProfile::Save(const std::filesystem::path& path, const LWSSettings::Values& values)
    {
        Json profile;
        if (auto result = ReadProfile(path, profile); !result)
            return result;
        try
        {
            const Json updated = LWSSettings::SettingsStorage::EncodeValues(values).at("values");
            for (const auto& [id, value] : updated.items())
            {
                if (fBaseline.contains(id) && fBaseline.at(id) == value)
                    continue;
                const auto* original = FindValue(fOriginal, id);
                const auto* current  = FindValue(profile, id);
                if ((original == nullptr) != (current == nullptr) || (original && *original != *current))
                    return std::unexpected(
                        LWSSettings::Error{id, "Setting changed on disk. Reopen settings before saving"});
                profile[Json::json_pointer("/" + id)] = value;
            }
            std::string text = profile.dump(2) + "\n";
            std::string crlf;
            for (char character : text)
            {
                if (character == '\n')
                    crlf += '\r';
                crlf += character;
            }
            WriteFileAtomically(path, std::as_bytes(std::span(crlf.data(), crlf.size())));
            fOriginal = std::move(profile);
            fBaseline = updated;
            return {};
        }
        catch (const std::exception& error)
        {
            return std::unexpected(LWSSettings::Error{path.string(), error.what()});
        }
    }

    SettingsController::SettingsController(LWS::PlatformContext& platform, std::filesystem::path resources,
                                           std::filesystem::path settings, Apply apply,
                                           std::set<std::string> extensions, std::filesystem::path associationDirectory,
                                           LWS::WindowPlacement windowPlacement, double positionScale,
                                           std::function<void(const LWS::WindowPlacement&, double)> placementChanged)
        : fTemplate(std::move(resources) / "Configuration" / "SettingsTemplate.json"), fSettings(std::move(settings)),
          fWindowPlacement(windowPlacement), fWindowPositionScale(positionScale),
          fPlacementChanged(std::move(placementChanged)), fApply(std::move(apply))
    {
        LWSSettings::EditorConfig config;
        config.customFactory = [this, &platform, extensions = std::move(extensions),
                                directory = associationDirectory.empty()
                                                ? fSettings.parent_path()
                                                : std::move(associationDirectory)](const auto& definition)
        {
            return definition.control == "file-associations"
                       ? MakeFileAssociationPanel(platform, directory, extensions, fAssociations)
                       : LWSSettings::CustomContent{};
        };
        config.title                = "OIViewer settings";
        config.size                 = fWindowPlacement.clientSize;
        config.revertOnClose        = true;
        config.document.valuesFile  = fSettings;
        config.document.writeValues = [this](const auto& path, const auto& values)
        {
            auto result = fProfile.Save(path, values);
            if (result)
                fSaved = values;
            return result;
        };
        fEditor = std::make_unique<LWSSettings::SettingsEditor>(platform, std::move(config));
        fKeys   = fEditor->OnUnhandledKeyDown.Connect(
            [this](const LWSUI::Input& input, bool& handled)
            {
                if (!handled && input.key == LWS::KeyCode::Escape && !input.repeat && !input.control && !input.shift &&
                    !input.alt)
                {
                    handled = true;
                    fEditor->Hide();
                }
            });
        fChange = fEditor->Document().OnChange.Connect(
            [this](const LWSSettings::Change& change)
            {
                if (change.domain == LWSSettings::ValueDomain::Applied &&
                    change.phase != LWSSettings::EditPhase::Preview)
                {
                    fConfirmed[change.id] = change.newValue;
                    fApply(change.id, change.newValue);
                }
            });
        fHidden = fEditor->OnHidden.Connect(
            [this]
            {
                // The file may have changed while edits were pending. Discarding must restore
                // its current values rather than the editor's original saved snapshot.
                const auto previous = fConfirmed;
                if (auto result = LoadProfile(); !result)
                {
                    fEditor->Document().OnError.Raise(result.error());
                    return;
                }
                for (const auto& [id, value] : fConfirmed)
                    if (const auto old = previous.find(id); old == previous.end() || old->second != value)
                        fApply(id, value);
            });
    }

    LWSSettings::Status SettingsController::LoadProfile()
    {
        fLoaded = false;
        if (auto result = fProfile.Load(fEditor->Document(), fSettings); !result)
            return result;
        fConfirmed = fSaved = fEditor->Document().WorkingValues();
        fLoaded             = true;
        return {};
    }

    LWSSettings::Status SettingsController::Show(LWS::Window* owner, std::string_view target)
    {
        const bool wasVisible = fEditor->IsVisible();
        if (!wasVisible)
        {
            fLoaded        = false;
            auto& document = fEditor->Document();
            if (auto result = LWSSettings::SettingsStorage::LoadTemplateFile(document, fTemplate); !result)
                return result;
            if (auto result = LoadProfile(); !result)
                return result;
        }
        if (auto result = fEditor->Show(); !result)
            return result;
        if (auto* host = fEditor->View() ? fEditor->View()->Host() : nullptr)
        {
            auto& window = host->Window();
            if (fObservedWindow != &window)
            {
                fWindowEvents = {};
                auto events = window.Listen(
                    [this, target = &window](const LWS::AnyEvent& event)
                    {
                        if (!std::holds_alternative<LWS::EventClientAreaSizeChanged>(event) &&
                            !std::holds_alternative<LWS::EventMove>(event))
                            return LWS::EventResponse::Unhandled;
                        if (target->GetShowState() != LWS::WindowShowState::Restored)
                            return LWS::EventResponse::Unhandled;
                        UpdateWindowPlacement(*target);
                        return LWS::EventResponse::Unhandled;
                    });
                if (events)
                {
                    fWindowEvents = std::move(*events);
                    fObservedWindow = &window;
                }
            }
        }
        if (!target.empty() && !fEditor->View()->RevealSetting(target))
            return std::unexpected(LWSSettings::Error{std::string(target), "Cannot reveal setting"});
        const auto activated = fEditor->RequestActivation();
        if (activated != LWS::Result::Success && activated != LWS::Result::NotSupported)
            return std::unexpected(LWSSettings::Error{"window", "Cannot activate settings window"});
        if (fEditor->View() && fEditor->View()->Host())
        {
            auto& window = fEditor->View()->Host()->Window();
            if (!wasVisible && fWindowPlacement.position)
            {
                std::ignore = RestoreWindowPlacement(
                    window, {.position = fWindowPlacement.position, .clientSize = fWindowPlacement.clientSize},
                    fWindowPositionScale);
                if (owner && !IsWindowAtLeastHalfVisibleOnWorkArea(window))
                    std::ignore = LWS::PlaceWindowNear(window, *owner);
            }
            else if (owner)
                std::ignore = LWS::PlaceWindowNear(window, *owner);
        }
        return {};
    }

    void SettingsController::ApplyPending(const Apply& apply) const
    {
        if (!fLoaded)
            return;
        for (const auto& [id, value] : fConfirmed)
            if (const auto saved = fSaved.find(id); saved != fSaved.end() && saved->second != value)
                apply(id, value);
    }

    void SettingsController::SetMainWindowMinimized(bool minimized)
    {
        auto* window = fEditor && fEditor->View() && fEditor->View()->Host()
                          ? &fEditor->View()->Host()->Window()
                          : nullptr;
        if (!window || !window->IsCreated())
            return;
        if (minimized && fEditor->IsVisible() && window->GetShowState() != LWS::WindowShowState::Minimized)
        {
            UpdateWindowPlacement(*window);
            fStateBeforeMainMinimize = window->GetShowState();
            std::ignore = window->RequestShowState(LWS::WindowShowState::Minimized);
        }
        else if (!minimized && fStateBeforeMainMinimize)
        {
            const auto restoreState = *fStateBeforeMainMinimize;
            fStateBeforeMainMinimize.reset();
            std::ignore = RestoreWindowPlacement(
                *window, {.position = fWindowPlacement.position, .clientSize = fWindowPlacement.clientSize},
                fWindowPositionScale);
            std::ignore = window->RequestShowState(restoreState);
        }
    }

    void SettingsController::UpdateWindowPlacement(LWS::Window& window)
    {
        auto placement = window.GetPlacement();
        if (placement.clientSize.x <= 0 || placement.clientSize.y <= 0)
            return;
        double positionScale = 1.0;
#ifdef LWS_HAS_WIN32_BACKEND
        if (const auto dpi = LWS::Win32::GetDpi(window); dpi && *dpi != 0)
            positionScale = *dpi / 96.0;
#endif
        const bool positionChanged = placement.position.has_value() != fWindowPlacement.position.has_value() ||
                                     (placement.position && fWindowPlacement.position &&
                                      (placement.position->x != fWindowPlacement.position->x ||
                                       placement.position->y != fWindowPlacement.position->y));
        if (positionChanged ||
            placement.clientSize.x != fWindowPlacement.clientSize.x ||
            placement.clientSize.y != fWindowPlacement.clientSize.y || positionScale != fWindowPositionScale)
        {
            fWindowPlacement = placement;
            fWindowPositionScale = positionScale;
            if (fPlacementChanged)
                fPlacementChanged(fWindowPlacement, fWindowPositionScale);
        }
    }
}  // namespace OIV
