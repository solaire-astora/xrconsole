#include "gamepad.h"

#include <android/keycodes.h>

#include <algorithm>
#include <cstring>

namespace {

// Same mapping chiaki-ng's Android client uses for a DualSense.
uint32_t ButtonForKey(int32_t key) {
    switch (key) {
        case AKEYCODE_BUTTON_A: return CHIAKI_CONTROLLER_BUTTON_CROSS;
        case AKEYCODE_BUTTON_B: return CHIAKI_CONTROLLER_BUTTON_MOON;
        case AKEYCODE_BUTTON_X: return CHIAKI_CONTROLLER_BUTTON_BOX;
        case AKEYCODE_BUTTON_Y: return CHIAKI_CONTROLLER_BUTTON_PYRAMID;
        case AKEYCODE_BUTTON_L1: return CHIAKI_CONTROLLER_BUTTON_L1;
        case AKEYCODE_BUTTON_R1: return CHIAKI_CONTROLLER_BUTTON_R1;
        case AKEYCODE_BUTTON_THUMBL: return CHIAKI_CONTROLLER_BUTTON_L3;
        case AKEYCODE_BUTTON_THUMBR: return CHIAKI_CONTROLLER_BUTTON_R3;
        case AKEYCODE_BUTTON_SELECT: return CHIAKI_CONTROLLER_BUTTON_SHARE;
        case AKEYCODE_BUTTON_START: return CHIAKI_CONTROLLER_BUTTON_OPTIONS;
        case AKEYCODE_BUTTON_MODE:
        case AKEYCODE_BUTTON_C: return CHIAKI_CONTROLLER_BUTTON_PS;
        case AKEYCODE_DPAD_UP: return CHIAKI_CONTROLLER_BUTTON_DPAD_UP;
        case AKEYCODE_DPAD_DOWN: return CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN;
        case AKEYCODE_DPAD_LEFT: return CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT;
        case AKEYCODE_DPAD_RIGHT: return CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT;
        default: return 0;
    }
}

bool IsGamepadSource(int32_t source) {
    return (source & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD ||
           (source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK;
}

int16_t SignedAxis(float v) {
    return static_cast<int16_t>(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
}

uint8_t UnsignedAxis(float v) {
    return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f);
}

}  // namespace

Gamepad::Gamepad() {
    chiaki_controller_state_set_idle(&last_);
}

bool Gamepad::OnInputEvent(const AInputEvent* event) {
    const int32_t source = AInputEvent_getSource(event);
    const int32_t type = AInputEvent_getType(event);

    if (type == AINPUT_EVENT_TYPE_KEY) {
        const int32_t key = AKeyEvent_getKeyCode(event);
        const bool down = AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_DOWN;
        if (key == AKEYCODE_BUTTON_L2 || key == AKEYCODE_BUTTON_R2) {
            (key == AKEYCODE_BUTTON_L2 ? l2_key_ : r2_key_) = down;
            return true;
        }
        const uint32_t button = ButtonForKey(key);
        // D-pad keycodes also come from keyboards/remotes; only take them from gamepads.
        const bool is_dpad = key >= AKEYCODE_DPAD_UP && key <= AKEYCODE_DPAD_RIGHT;
        if (!button || (is_dpad && !IsGamepadSource(source))) return false;
        if (down) {
            key_buttons_ |= button;
        } else {
            key_buttons_ &= ~button;
        }
        return true;
    }

    if (type == AINPUT_EVENT_TYPE_MOTION && IsGamepadSource(source)) {
        left_x_ = SignedAxis(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, 0));
        left_y_ = SignedAxis(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Y, 0));
        right_x_ = SignedAxis(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Z, 0));
        right_y_ = SignedAxis(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RZ, 0));
        float l2 = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_LTRIGGER, 0);
        if (l2 == 0.0f) l2 = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_BRAKE, 0);
        float r2 = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RTRIGGER, 0);
        if (r2 == 0.0f) r2 = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_GAS, 0);
        l2_axis_ = UnsignedAxis(l2);
        r2_axis_ = UnsignedAxis(r2);

        const float hat_x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_X, 0);
        const float hat_y = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_Y, 0);
        hat_buttons_ = 0;
        if (hat_x < -0.5f) hat_buttons_ |= CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT;
        if (hat_x > 0.5f) hat_buttons_ |= CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT;
        if (hat_y < -0.5f) hat_buttons_ |= CHIAKI_CONTROLLER_BUTTON_DPAD_UP;
        if (hat_y > 0.5f) hat_buttons_ |= CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN;
        return true;
    }
    return false;
}

bool Gamepad::Poll(ChiakiControllerState* out) {
    ChiakiControllerState s;
    chiaki_controller_state_set_idle(&s);
    s.buttons = key_buttons_ | hat_buttons_;
    s.l2_state = l2_key_ ? 255 : l2_axis_;
    s.r2_state = r2_key_ ? 255 : r2_axis_;
    s.left_x = left_x_;
    s.left_y = left_y_;
    s.right_x = right_x_;
    s.right_y = right_y_;
    *out = s;
    if (chiaki_controller_state_equals(&s, &last_)) return false;
    last_ = s;
    return true;
}
