#if defined(OIV_TEST_PLATFORM_LINUX)

    #include <catch2/catch_test_macros.hpp>

    #include <SrcPlatform/Linux/LinuxKeyBindings.h>
    #include <OIVAppCore/ConfigurationLoader.h>
    #include <OIVAppCore/ViewCommandPolicy.h>

    #include <algorithm>
    #include <filesystem>

namespace
{
    struct BindingCase
    {
        const char* configuredCombination;
        LWS::KeyCode key;
        OIV::LinuxKeyModifiers modifiers{};
    };
}  // namespace

TEST_CASE("Linux resolves configured key names from LWS events", "[oiviewer][platform][linux][keys]")
{
    const std::vector<BindingCase> cases{
        {"F1", LWS::KeyCode::F1},
        {"1", LWS::KeyCode::Digit1},
        {"Grave", LWS::KeyCode::Tilde},
        {"Shift+Grave", LWS::KeyCode::Tilde, {.shift = true}},
        {"Control+Shift+O", LWS::KeyCode::O, {.control = true, .shift = true}},
        {"Control+T", LWS::KeyCode::T, {.control = true}},
        {"Alt+Enter", LWS::KeyCode::Enter, {.alt = true}},
        {"Shift+Escape", LWS::KeyCode::Escape, {.shift = true}},
        {"RBracket", LWS::KeyCode::RightBracket},
        {"Numpad8", LWS::KeyCode::Numpad8},
        {"Add", LWS::KeyCode::NumpadAdd},
        {"KeyPadDivide", LWS::KeyCode::NumpadDivide},
        {"GREYDELETE", LWS::KeyCode::Delete},
        {"GREYRIGHT", LWS::KeyCode::Right},
        {"GREYPGDN", LWS::KeyCode::PageDown},
    };

    OIV::LinuxKeyBindings bindings;
    for (const BindingCase& item : cases)
        bindings.AddBinding(item.configuredCombination, item.configuredCombination);

    for (const BindingCase& item : cases)
    {
        CAPTURE(item.configuredCombination);
        const std::vector<std::string> commands = bindings.Resolve(item.key, item.modifiers);
        REQUIRE(std::ranges::find(commands, item.configuredCombination) != commands.end());
    }
}

TEST_CASE("Linux key bindings require exact modifiers and retain duplicate commands",
          "[oiviewer][platform][linux][keys]")
{
    OIV::LinuxKeyBindings bindings;
    bindings.AddBinding("Control+O", "open-first");
    bindings.AddBinding("Control+O", "open-second");

    REQUIRE(bindings.Resolve(LWS::KeyCode::O, {}).empty());
    REQUIRE(bindings.Resolve(LWS::KeyCode::O, {.control = true, .shift = true}).empty());
    REQUIRE(bindings.Resolve(LWS::KeyCode::Unknown, {.control = true}).empty());
    REQUIRE(bindings.Resolve(LWS::KeyCode::O, {.control = true}) ==
            std::vector<std::string>{"open-first", "open-second"});
}

TEST_CASE("Linux routes repeated subimage and folder browsing bindings by image context",
          "[oiviewer][platform][linux][keyboard]")
{
    OIV::LinuxKeyBindings bindings;
    for (const auto& binding :
         OIV::ConfigurationLoader::LoadKeyBindings(std::filesystem::path(OIV_TEST_CONFIGURATION_DIR)))
        bindings.AddBinding(binding.KeyCombinationName, binding.GroupID);

    const auto up = bindings.Resolve(LWS::KeyCode::Up, {});
    REQUIRE(up == std::vector<std::string>{"AnimationSpeedUp", "PreviousSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(up, false) ==
          std::vector<std::string>{"PreviousSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(up, true) ==
          std::vector<std::string>{"AnimationSpeedUp"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(up, false, true) ==
          std::vector<std::string>{"PreviousSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(up, true, true) ==
          std::vector<std::string>{"AnimationSpeedUp"});

    const auto down = bindings.Resolve(LWS::KeyCode::Down, {});
    REQUIRE(down == std::vector<std::string>{"AnimationSpeedDown", "NextSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(down, false) ==
          std::vector<std::string>{"NextSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(down, true) ==
          std::vector<std::string>{"AnimationSpeedDown"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(down, false, true) ==
          std::vector<std::string>{"NextSubImage"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(down, true, true) ==
          std::vector<std::string>{"AnimationSpeedDown"});

    const auto right = bindings.Resolve(LWS::KeyCode::Right, {});
    REQUIRE(right == std::vector<std::string>{"NextImageInFolder"});
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(right, false) == right);
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(right, true) == right);
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(right, false, true) == right);
    CHECK(OIV::ViewCommandPolicy::ResolveKeyboardCommandBindings(right, true, true) == right);
}

#endif
