#pragma once

#include <chiaki/controller.h>

// In-headset screen adjustment driven by the gamepad (the DualSense is in the user's hands;
// the PICO controllers usually aren't).
//
// Hold L3+R3 for 1 s to enter adjust mode. While adjusting, nothing is sent to the console:
//   left stick up/down   screen size (horizontal field of view, 30°..120°)
//   right stick up/down  distance (1..8 m), keeping the field of view
//   R1  curved <-> flat
//   △  move the screen in front of where you are looking
//   □  back to the default size and distance
//   ✕ (or L3+R3 for 1 s again)  keep and leave      ○  undo this session's changes and leave
//
// The screen is described by where the viewer is (anchor + yaw), its distance and its
// horizontal field of view; a curved screen is a cylinder around the anchor, so its field of
// view is exactly the arc's angle. Pure logic (no OpenXR/Android): unit-tested on the host.
class ScreenController {
public:
    ScreenController(float distance_m, float fov_deg, bool curved);

    // Field of view of a flat screen `width` wide seen from `distance` (for old configs that
    // stored a width).
    static float FlatFovDeg(float width_m, float distance_m);

    struct Result {
        bool forward = false;    // send this frame's pad state to the console
        bool send_idle = false;  // send an all-released state once (entering adjust mode)
        bool recenter = false;   // caller should call Recenter() with the current head pose
        bool save = false;       // left adjust mode with changes to keep: persist the layout
    };
    Result Update(const ChiakiControllerState& pad, double now_s);

    // Puts the screen in front of the head: `head_pos` in LOCAL space, `head_yaw` radians
    // (0 = looking down -Z, positive = turned left).
    void Recenter(const float head_pos[3], float head_yaw);

    bool adjusting() const { return adjusting_; }
    bool curved() const { return curved_; }
    float distance_m() const { return distance_; }
    float fov_deg() const { return fov_deg_; }
    // Width of the screen surface: arc length when curved, chord width when flat.
    float width_m() const;
    // Viewer position the screen is placed around (LOCAL space) and the screen's yaw.
    void Anchor(float pos[3], float* yaw) const;
    // Centre of the (flat) screen in LOCAL space.
    void Placement(float center[3], float* yaw) const;

private:
    void Enter(Result* r);
    void Exit(Result* r, bool keep);

    float default_distance_;
    float default_fov_deg_;
    float distance_;
    float fov_deg_;
    bool curved_;
    float anchor_[3] = {0.0f, 0.0f, 0.0f};
    float yaw_ = 0.0f;

    bool adjusting_ = false;
    bool suppress_until_release_ = false;  // after leaving, don't leak ✕/○ to the console
    double chord_start_ = -1.0;
    bool chord_fired_ = false;
    uint32_t prev_buttons_ = 0;
    double last_time_ = -1.0;

    struct Saved {
        float distance, fov_deg, anchor[3], yaw;
        bool curved;
    } saved_{};
};
