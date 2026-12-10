#include "ImageEncodeSettingsController.h"

#include <LLUtils/StringUtility.h>

#include <charconv>
#include <limits>
#include <string>
#include <variant>

namespace OIV
{
    namespace
    {
        std::string Narrow(const IMCodec::string_type& value)
        {
            return LLUtils::StringUtility::ConvertString<std::string>(value);
        }

        IMCodec::string_type Widen(const std::string& value)
        {
            return LLUtils::StringUtility::ConvertString<IMCodec::string_type>(value);
        }

        template <typename T>
        bool Parse(std::string_view value, T& result)
        {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
            return error == std::errc{} && end == value.data() + value.size();
        }

        LWSSettings::Definition MakeDefinition(const IMCodec::ParameterDescriptor& parameter)
        {
            using namespace LWSSettings;
            const auto id = Narrow(parameter.name);
            SettingDefinition setting;
            setting.id          = id;
            setting.label       = Narrow(parameter.displayName);
            setting.description = Narrow(parameter.description);

            if (parameter.type == LLUTILS_TEXT("double"))
            {
                double value{}, minimum{}, maximum{};
                if (!Parse(Narrow(parameter.defaultValue), value) || !Parse(Narrow(parameter.min), minimum) ||
                    !Parse(Narrow(parameter.max), maximum))
                    throw std::invalid_argument("Invalid numeric encoder parameter descriptor: " + id);
                setting.specification = DecimalDefinition{.defaultValue = value,
                                                          .minimum      = minimum,
                                                          .maximum      = maximum,
                                                          .step         = 1.0,
                                                          .presentation = NumericPresentation::Slider};
            }
            else if (parameter.type == LLUTILS_TEXT("integer"))
            {
                int64_t value{}, minimum{}, maximum{};
                if (!Parse(Narrow(parameter.defaultValue), value) || !Parse(Narrow(parameter.min), minimum) ||
                    !Parse(Narrow(parameter.max), maximum))
                    throw std::invalid_argument("Invalid integer encoder parameter descriptor: " + id);
                setting.specification = IntegerDefinition{.defaultValue = value,
                                                          .minimum      = minimum,
                                                          .maximum      = maximum,
                                                          .step         = 1,
                                                          .presentation = NumericPresentation::Numeric};
            }
            else if (parameter.type == LLUTILS_TEXT("bool"))
            {
                const auto value = Narrow(parameter.defaultValue);
                if (value != "true" && value != "false")
                    throw std::invalid_argument("Invalid boolean encoder parameter descriptor: " + id);
                setting.specification = BooleanDefinition{.defaultValue = value == "true"};
            }
            else if (parameter.type == LLUTILS_TEXT("choice"))
            {
                ChoiceDefinition choice{.defaultValue = Narrow(parameter.defaultValue)};
                for (const auto& [label, value] : parameter.choices)
                    choice.options.push_back({Narrow(label), Narrow(value)});
                if (choice.options.empty())
                    throw std::invalid_argument("Choice encoder parameter has no options: " + id);
                setting.specification = std::move(choice);
            }
            else
                throw std::invalid_argument("Unsupported encoder parameter type: " + id);

            return Definition{.content = std::move(setting)};
        }
    }  // namespace

    ImageEncodeSettingsController::ImageEncodeSettingsController(LWS::PlatformContext& platform) : fPlatform(platform)
    {
    }

    ImageEncodeSettingsController::~ImageEncodeSettingsController()
    {
        fLifetime.reset();
        fEditorSession.reset();
        fEncode = {};
    }

    LWSSettings::Status ImageEncodeSettingsController::Show(const std::filesystem::path& outputPath,
                                                            const IMCodec::ListParameterDescriptors& parameters,
                                                            Encode encode)
    {
        if (fEditor && fEditor->IsVisible())
            return std::unexpected(LWSSettings::Error{"window", "An encoder settings dialog is already open"});
        fPersistence = {};
        fHidden = {};
        fEditor.reset();
        fEncode = {};

        LWSSettings::EditorConfig config;
        config.title               = "Save image options";
        config.size                = {600, 680};
        config.revertOnClose       = true;
        config.document.valuesFile = outputPath;
        // LWSSettings' Save action is the encode confirmation; closing before it discards the draft only.
        config.document.writeValues = [this](const auto&, const auto& values) { return Save(values); };
        fEditor                     = std::make_unique<LWSSettings::SettingsEditor>(fPlatform, std::move(config));

        try
        {
            LWSSettings::GroupDefinition group;
            group.id    = "encoding";
            group.label = "Encoding options";
            LWSSettings::GroupDefinition advanced;
            advanced.id    = "advanced";
            advanced.label = "Advanced options";
            for (const auto& parameter : parameters)
                (parameter.advanced ? advanced.children : group.children).push_back(MakeDefinition(parameter));
            if (!advanced.children.empty())
                group.children.push_back(LWSSettings::Definition{.content = std::move(advanced)});
            if (auto replaced = fEditor->Document().ReplaceDefinitions(
                    {LWSSettings::Definition{.content = std::move(group)}});
                !replaced)
                return replaced;
        }
        catch (const std::exception& error)
        {
            return std::unexpected(LWSSettings::Error{"parameters", error.what()});
        }

        // The encode closure owns the save snapshot only while this editor session can retry the encode.
        // TODO(test): Verify release on cancel/save/setup failure and retention across encode retry with a weak image ref.
        fEncode         = std::move(encode);
        fEditorSession = std::make_shared<int>(0);
        fHidden = fEditor->OnHidden.Connect([this, session = std::weak_ptr(fEditorSession)]
        {
            if (!session.expired())
            {
                fEncode = {};
                fEditorSession.reset();
            }
        });
        fPersistence = fEditor->Document().OnPersistenceChanged.Connect(
            [this, lifetime = std::weak_ptr(fLifetime), session = std::weak_ptr(fEditorSession)]
            {
                if (lifetime.expired() || session.expired() || !fEditor ||
                    fEditor->Document().Persistence().state != LWSSettings::PersistenceState::Saved)
                    return;
                // Hide after the save operation unwinds to avoid changing windows during document notification.
                std::ignore = fPlatform.PostTask(
                    [this, lifetime, session]
                    {
                        if (!lifetime.expired() && !session.expired() && fEditor)
                            fEditor->Hide();
                    });
            });
        auto shown = fEditor->Show();
        if (!shown)
        {
            fEncode = {};
            fEditorSession.reset();
            fHidden = {};
        }
        return shown;
    }

    LWSSettings::Status ImageEncodeSettingsController::Save(const LWSSettings::Values& values)
    {
        IMCodec::Parameters parameters;
        for (const auto& [id, value] : values)
        {
            const auto key = Widen(id);
            if (const auto* v = std::get_if<bool>(&value))
                parameters.SetCustom(key, *v);
            else if (const auto* v = std::get_if<int64_t>(&value))
            {
                if (*v < std::numeric_limits<int>::min() || *v > std::numeric_limits<int>::max())
                    return std::unexpected(LWSSettings::Error{id, "Encoder value is outside the supported range"});
                parameters.SetCustom(key, static_cast<int>(*v));
            }
            else if (const auto* v = std::get_if<double>(&value))
                parameters.SetCustom(key, *v);
            else if (const auto* v = std::get_if<std::string>(&value))
                parameters.SetCustom(key, Widen(*v));
        }

        const auto result = fEncode ? fEncode(parameters) : IMCodec::ImageResult::UnknownError;
        if (result != IMCodec::ImageResult::Success)
            return std::unexpected(LWSSettings::Error{"encode", "Unable to encode the image with these options"});
        return {};
    }
}  // namespace OIV
