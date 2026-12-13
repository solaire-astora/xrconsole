#include "screen_control.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr double kChordHoldSeconds = 1.0;
constexpr uint32_t kChord = CHIAKI_CONTROLLER_BUTTON_L3 | CHIAKI_CONTROLLER_BUTTON_R3;
constexpr float kDeadzone = 0.25f;
constexpr float kMinFovDeg = 30.0f;
constexpr float kMaxFovDeg = 120.0f;
constexpr float kFovRateDegPerS = 40.0f;   // at full stick deflection
constexpr float kMinDistanceM = 1.0f;
constexpr float kMaxDistanceM = 8.0f;
constexpr float kDistanceRatePerS = 0.9f;  // exponential: ~2.5x per second at full deflection
constexpr float kPi = 3.14159265358979f;

float Stick(int16_t v) {
    const float f = static_cast<float>(v) / 32767.0f;
    if (std::fabs(f) < kDeadzone) return 0.0f;
    // rescale so motion starts at 0 just outside the deadzone
    return (f > 0 ? f - kDeadzone : f + kDeadzone) / (1.0f - kDeadzone);
}

}  // namespace

float ScreenController::FlatFovDeg(float width_m, float distance_m) {
    return 2.0f * std::atan(width_m / (2.0f * distance_m)) * 180.0f / kPi;
}

ScreenController::ScreenController(float distance_m, float fov_deg, bool curved)
    : default_distance_(std::clamp(distance_m, kMinDistanceM, kMaxDistanceM)),
      default_fov_deg_(std::clamp(fov_deg, kMinFovDeg, kMaxFovDeg)),
      distance_(default_distance_),
      fov_deg_(default_fov_deg_),
      curved_(curved) {}

float ScreenController::width_m() const {
    const float fov = fov_deg_ * kPi / 180.0f;
    return curved_ ? distance_ * fov : 2.0f * distance_ * std::tan(fov / 2.0f);
}

void ScreenController::Anchor(float pos[3], float* yaw) const {
    std::memcpy(pos, anchor_, sizeof(anchor_));
    *yaw = yaw_;
}

void ScreenController::Placement(float center[3], float* yaw) const {
    // forward for a yaw about +Y (right-handed, -Z forward) is (-sin, 0, -cos)
    center[0] = anchor_[0] - std::sin(yaw_) * distance_;
    center[1] = anchor_[1];
    center[2] = anchor_[2] - std::cos(yaw_) * distance_;
    *yaw = yaw_;
}

void ScreenController::Recenter(const float head_pos[3], float head_yaw) {
    std::memcpy(anchor_, head_pos, sizeof(anchor_));
    yaw_ = head_yaw;
}

void ScreenController::Enter(Result* r) {
    adjusting_ = true;
    saved_.distance = distance_;
    saved_.fov_deg = fov_deg_;
    std::memcpy(saved_.anchor, anchor_, sizeof(anchor_));
    saved_.yaw = yaw_;
    saved_.curved = curved_;
    r->send_idle = true;
}

void ScreenController::Exit(Result* r, bool keep) {
    adjusting_ = false;
    suppress_until_release_ = true;
    if (keep) {
        r->save = distance_ != saved_.distance || fov_deg_ != saved_.fov_deg || curved_ != saved_.curved;
    } else {
        distance_ = saved_.distance;
        fov_deg_ = saved_.fov_deg;
        std::memcpy(anchor_, saved_.anchor, sizeof(anchor_));
        yaw_ = saved_.yaw;
        curved_ = saved_.curved;
    }
}

ScreenController::Result ScreenController::Update(const ChiakiControllerState& pad, double now_s) {
    Result r;
    const double dt = last_time_ < 0 ? 0.0 : std::clamp(now_s - last_time_, 0.0, 0.1);
    last_time_ = now_s;

    // L3+R3 held for a second toggles adjust mode.
    if ((pad.buttons & kChord) == kChord) {
        if (chord_start_ < 0) chord_start_ = now_s;
        if (!chord_fired_ && now_s - chord_start_ >= kChordHoldSeconds) {
            chord_fired_ = true;
            if (adjusting_) {
                Exit(&r, true);
            } else {
                Enter(&r);
            }
        }
    } else {
        chord_start_ = -1.0;
        chord_fired_ = false;
    }

    if (adjusting_) {
        const uint32_t pressed = pad.buttons & ~prev_buttons_;
        if (pressed & CHIAKI_CONTROLLER_BUTTON_PYRAMID) r.recenter = true;
        if (pressed & CHIAKI_CONTROLLER_BUTTON_R1) curved_ = !curved_;
        if (pressed & CHIAKI_CONTROLLER_BUTTON_BOX) {
            distance_ = default_distance_;
            fov_deg_ = default_fov_deg_;
        }
        if (pressed & CHIAKI_CONTROLLER_BUTTON_CROSS) {
            Exit(&r, true);
        } else if (pressed & CHIAKI_CONTROLLER_BUTTON_MOON) {
            Exit(&r, false);
        } else {
            // Android axes: up is negative.
            const float size = -Stick(pad.left_y);
            const float depth = -Stick(pad.right_y);
            fov_deg_ = std::clamp(fov_deg_ + size * kFovRateDegPerS * static_cast<float>(dt), kMinFovDeg, kMaxFovDeg);
            distance_ = std::clamp(distance_ * std::exp(depth * kDistanceRatePerS * static_cast<float>(dt)),
                                   kMinDistanceM, kMaxDistanceM);
        }
    }
    prev_buttons_ = pad.buttons;

    if (!adjusting_) {
        if (suppress_until_release_ && pad.buttons == 0) suppress_until_release_ = false;
        r.forward = !suppress_until_release_;
    }
    return r;
}
