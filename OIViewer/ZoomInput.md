# Zoom input behavior

Mouse wheel and keyboard zoom have separate sensitivity settings and separate adaptive motion state. A burst of wheel events therefore does not change the amount added by a keyboard zoom burst, and keyboard activity does not change wheel zoom.

Both sensitivity settings are percentages. `100` is the default; supported values range from `10` to `400`. The settings are `input/wheelzoomsensitivity` and `input/keyboardzoomsensitivity` in `Settings.json` and in the Settings UI.

Keyboard sensitivity applies to keyboard bindings that execute the Zoom In and Zoom Out command groups. The same command groups can also be invoked from menus; menu invocations use the standard zoom step because they have no keyboard input cadence. Untagged `cmd_zoom` requests, including host requests, also use the standard zoom step and do not accumulate adaptive state. Wheel events use the wheel setting whether they arrive through Windows Raw Input, LWS, or Wayland.
