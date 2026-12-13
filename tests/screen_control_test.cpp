// Host unit test for ScreenController (no device needed):
//   xcrun clang++ -std=c++17 -I app/src/main/cpp -I third_party/chiaki-ng/lib/include \
//     app/src/main/cpp/screen_control.cpp tests/screen_control_test.cpp -o /tmp/sc_test && /tmp/sc_test
#include "screen_control.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
static ChiakiControllerState Pad(uint32_t buttons = 0, int16_t ly = 0, int16_t ry = 0) {
    ChiakiControllerState s; std::memset(&s, 0, sizeof(s)); s.buttons = buttons; s.left_y = ly; s.right_y = ry; return s;
}
int main() {
    const uint32_t chord = CHIAKI_CONTROLLER_BUTTON_L3 | CHIAKI_CONTROLLER_BUTTON_R3;
    ScreenController c(2.5f, ScreenController::FlatFovDeg(3.0f, 2.5f), true);
    assert(std::fabs(ScreenController::FlatFovDeg(5.42f, 3.54f) - 74.9f) < 0.2f);
    double t = 0;
    printf("default fov %.1f width %.2f\n", c.fov_deg(), c.width_m());
    // normal play forwards
    auto r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_CROSS), t); assert(r.forward && !c.adjusting());
    // chord held < 1 s: still forwarding, not adjusting
    for (int i = 0; i < 50; ++i) { t += 0.011; r = c.Update(Pad(chord), t); assert(r.forward && !c.adjusting()); }
    // keep holding past 1 s -> enters, send_idle once
    int idle = 0; for (int i = 0; i < 60; ++i) { t += 0.011; r = c.Update(Pad(chord), t); idle += r.send_idle; }
    assert(c.adjusting() && idle == 1 && !r.forward);
    c.Update(Pad(), t += 0.011);
    // left stick up for 1 s -> fov grows by ~40*(1-?) degrees
    float f0 = c.fov_deg(); for (int i = 0; i < 90; ++i) c.Update(Pad(0, -32767, 0), t += 0.0111);
    printf("fov after 1s up: %.1f (from %.1f)\n", c.fov_deg(), f0); assert(c.fov_deg() > f0 + 30);
    // right stick up -> farther, fov unchanged
    float d0 = c.distance_m(), fv = c.fov_deg(); for (int i = 0; i < 45; ++i) c.Update(Pad(0, 0, -32767), t += 0.0111);
    printf("distance %.2f -> %.2f, fov %.1f, width %.2f\n", d0, c.distance_m(), c.fov_deg(), c.width_m());
    assert(c.distance_m() > d0 && std::fabs(c.fov_deg() - fv) < 1e-4);
    // deadzone: small stick does nothing
    float f1 = c.fov_deg(); for (int i = 0; i < 30; ++i) c.Update(Pad(0, -6000, 0), t += 0.0111); assert(c.fov_deg() == f1);
    // triangle -> recenter request (edge triggered)
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_PYRAMID), t += 0.011); assert(r.recenter);
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_PYRAMID), t += 0.011); assert(!r.recenter);
    float head[3] = {0.1f, 1.2f, 0.3f}; c.Recenter(head, 3.14159265f / 2);  // turned left 90°
    float ctr[3], yaw; c.Placement(ctr, &yaw); printf("center %.2f %.2f %.2f yaw %.2f\n", ctr[0], ctr[1], ctr[2], yaw);
    assert(ctr[0] < head[0] - 1.0f && std::fabs(ctr[2] - head[2]) < 1e-3);  // screen to the viewer's left (-X)
    c.Update(Pad(), t += 0.011);
    // cross -> exit + save, and the cross itself must not reach the console
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_CROSS), t += 0.011); assert(!c.adjusting() && r.save && !r.forward);
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_CROSS), t += 0.011); assert(!r.forward);
    r = c.Update(Pad(), t += 0.011); assert(r.forward);
    // enter again, change, circle -> revert, no save
    float keep_fov = c.fov_deg();
    for (int i = 0; i < 100; ++i) c.Update(Pad(chord), t += 0.011);
    assert(c.adjusting()); c.Update(Pad(), t += 0.011);
    for (int i = 0; i < 40; ++i) c.Update(Pad(0, 32767, 0), t += 0.0111);
    assert(c.fov_deg() < keep_fov);
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_MOON), t += 0.011); assert(!c.adjusting() && !r.save);
    assert(c.fov_deg() == keep_fov);
    // clamp
    for (int i = 0; i < 100; ++i) c.Update(Pad(chord), t += 0.011); c.Update(Pad(), t += 0.011);
    for (int i = 0; i < 1000; ++i) c.Update(Pad(0, -32767, -32767), t += 0.0111);
    printf("clamped fov %.1f distance %.2f\n", c.fov_deg(), c.distance_m()); assert(c.fov_deg() <= 120.0f && c.distance_m() <= 8.0f);
    // square -> defaults; exit by holding chord again saves
    c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_BOX), t += 0.011);
    assert(std::fabs(c.fov_deg() - 61.9f) < 0.2f);
    int saves = 0; for (int i = 0; i < 100; ++i) { r = c.Update(Pad(chord), t += 0.011); saves += r.save; }
    assert(!c.adjusting() && saves == 1);
    // R1 toggles curved/flat; width follows (arc vs chord) while fov stays; toggle alone is a change to save
    c.Update(Pad(), t += 0.011);
    for (int i = 0; i < 100; ++i) c.Update(Pad(chord), t += 0.011); c.Update(Pad(), t += 0.011);
    assert(c.adjusting() && c.curved());
    float fov = c.fov_deg(), arc = c.width_m();
    c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_R1), t += 0.011); c.Update(Pad(), t += 0.011);
    assert(!c.curved() && c.fov_deg() == fov && c.width_m() != arc);
    printf("curved arc %.2f m -> flat chord %.2f m at %.1f deg\n", arc, c.width_m(), fov);
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_CROSS), t += 0.011); assert(r.save && !c.curved());
    // circle reverts the curvature too
    for (int i = 0; i < 100; ++i) c.Update(Pad(chord), t += 0.011); c.Update(Pad(), t += 0.011);
    c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_R1), t += 0.011); assert(c.curved());
    r = c.Update(Pad(CHIAKI_CONTROLLER_BUTTON_MOON), t += 0.011); assert(!c.curved() && !r.save);
    float a[3], y; c.Anchor(a, &y); assert(std::fabs(y - 3.14159265f / 2) < 1e-5);
    printf("all screen controller checks passed\n");
}
