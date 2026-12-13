#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Settings live in the app's external files dir
// (/sdcard/Android/data/dev.xrconsole/files), so they can be edited with adb push:
//   xrconsole.conf  written by the user (see README / xrconsole.conf.example)
//   xrconsole.keys  written by the app after registering with the console
struct Config {
    std::string host;            // console IP
    std::string psn_account_id;  // base64 of the 8-byte PSN account id
    std::string pin;             // 8-digit PIN from PS5 "Link Device"; only for the first registration
    std::string login_pin;       // optional PS5 login passcode
    bool h265 = true;
    int resolution = 1080;       // 360 / 540 / 720 / 1080
    int fps = 60;                // 30 / 60
    int bitrate_kbps = 0;        // 0 = chiaki's preset for the resolution
    bool wakeup = true;          // send a wake-up packet before connecting
    float screen_distance_m = 2.5f;
    float screen_fov_deg = 62.0f;    // horizontal field of view; adjustable in the headset (L3+R3)
    bool screen_curved = true;       // cylinder around the viewer; false = flat quad
    std::string test_video;      // debug: play this mp4 (relative to the files dir) instead of streaming
    // Remote Play over the internet: the console's PSN device id (64 hex chars) from the PSN
    // device list, used when the console isn't found on the local network.
    std::string psn_console_uid;
    std::string psn_console_name;
    bool psn_port_guessing = false;  // advertise guessed ports too (for NATs that rewrite ports)
    bool chiaki_verbose = false;     // debug: libchiaki's verbose/debug log lines

    std::string regist_key_hex;  // 16 bytes, from registration
    std::string rp_key_hex;      // 16 bytes ("morning"), from registration

    bool HasKeys() const { return regist_key_hex.size() == 32 && rp_key_hex.size() == 32; }
};

Config LoadConfig(const std::string& dir);
bool SaveKeys(const std::string& dir, const uint8_t regist_key[16], const uint8_t rp_key[16]);
// Writes the screen distance / field of view / curvature into xrconsole.conf, keeping every
// other line (and dropping the old screen_width_m key).
bool SaveScreenLayout(const std::string& dir, float distance_m, float fov_deg, bool curved);
bool HexToBytes(const std::string& hex, uint8_t* out, size_t len);
