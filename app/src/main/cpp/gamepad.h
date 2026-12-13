#pragma once

#include <android/input.h>
#include <chiaki/controller.h>

#include <cstdint>

// Maps Android gamepad events (e.g. a DualSense paired over Bluetooth) to chiaki's
// controller state. Main thread only.
class Gamepad {
public:
    Gamepad();

    // Returns true if the event came from a gamepad; it is then consumed so the system
    // does not turn e.g. BUTTON_B into BACK.
    bool OnInputEvent(const AInputEvent* event);

    // Writes the current state and returns true if it changed since the last call.
    bool Poll(ChiakiControllerState* out);

private:
    uint32_t key_buttons_ = 0;  // from key events
    uint32_t hat_buttons_ = 0;  // d-pad from AXIS_HAT_X/Y
    bool l2_key_ = false;
    bool r2_key_ = false;
    uint8_t l2_axis_ = 0;
    uint8_t r2_axis_ = 0;
    int16_t left_x_ = 0, left_y_ = 0, right_x_ = 0, right_y_ = 0;
    ChiakiControllerState last_;
};
