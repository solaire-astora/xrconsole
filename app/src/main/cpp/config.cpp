#include "config.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>
#include <map>
#include <utility>
#include <vector>

namespace {

// Writes `text` to a temporary file next to `path`, then renames it over `path`. Replacing needs
// write access to the directory only (the app's own files dir), not to the old file, which may
// have been pushed with adb and belong to another user; and a failed write leaves the old file.
bool ReplaceFile(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        out << text;
        out.flush();
        if (!out.good()) {
            std::remove(tmp.c_str());
            return false;
        }
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

std::string Trim(const std::string& s) {
    const char* ws = " \t\r\n";
    const size_t b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

std::map<std::string, std::string> ReadKeyValues(const std::string& path) {
    std::map<std::string, std::string> kv;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
    }
    return kv;
}

std::string BytesToHex(const uint8_t* bytes, size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 0xf]);
    }
    return out;
}

}  // namespace

bool HexToBytes(const std::string& hex, uint8_t* out, size_t len) {
    if (hex.size() != len * 2) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned v = 0;
        if (std::sscanf(hex.c_str() + 2 * i, "%2x", &v) != 1) return false;
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

Config LoadConfig(const std::string& dir) {
    Config c;
    const auto kv = ReadKeyValues(dir + "/xrconsole.conf");
    auto get = [&kv](const char* key) -> const std::string* {
        const auto it = kv.find(key);
        return it == kv.end() || it->second.empty() ? nullptr : &it->second;
    };
    if (auto v = get("host")) c.host = *v;
    if (auto v = get("psn_account_id")) c.psn_account_id = *v;
    if (auto v = get("pin")) c.pin = *v;
    if (auto v = get("login_pin")) c.login_pin = *v;
    if (auto v = get("codec")) c.h265 = (*v != "h264");
    if (auto v = get("resolution")) c.resolution = std::atoi(v->c_str());
    if (auto v = get("fps")) c.fps = std::atoi(v->c_str());
    if (auto v = get("bitrate_kbps")) c.bitrate_kbps = std::atoi(v->c_str());
    if (auto v = get("wakeup")) c.wakeup = (*v != "0" && *v != "false");
    if (auto v = get("screen_distance_m")) c.screen_distance_m = std::strtof(v->c_str(), nullptr);
    if (auto v = get("screen_fov_deg")) {
        c.screen_fov_deg = std::strtof(v->c_str(), nullptr);
    } else if (auto w = get("screen_width_m")) {
        // older configs stored the width of a flat screen
        const float width = std::strtof(w->c_str(), nullptr);
        c.screen_fov_deg = 2.0f * std::atan(width / (2.0f * c.screen_distance_m)) * 180.0f / 3.14159265f;
    }
    if (auto v = get("screen_curved")) c.screen_curved = (*v != "0" && *v != "false");
    if (auto v = get("test_video")) c.test_video = *v;
    if (auto v = get("psn_console_uid")) c.psn_console_uid = *v;
    if (auto v = get("psn_console_name")) c.psn_console_name = *v;
    if (auto v = get("psn_port_guessing")) c.psn_port_guessing = (*v == "1" || *v == "true");
    if (auto v = get("chiaki_verbose")) c.chiaki_verbose = (*v == "1" || *v == "true");

    const auto keys = ReadKeyValues(dir + "/xrconsole.keys");
    if (auto it = keys.find("regist_key"); it != keys.end()) c.regist_key_hex = it->second;
    if (auto it = keys.find("rp_key"); it != keys.end()) c.rp_key_hex = it->second;
    return c;
}

bool SaveScreenLayout(const std::string& dir, float distance_m, float fov_deg, bool curved) {
    const std::string path = dir + "/xrconsole.conf";
    auto key_of = [](const std::string& line) {
        const std::string body = line.substr(0, line.find('#'));
        const size_t eq = body.find('=');
        return eq == std::string::npos ? std::string() : Trim(body.substr(0, eq));
    };
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        // The file is rewritten from what is read here: if it exists but can't be read, writing
        // would drop the user's other settings, so don't.
        if (!in.is_open() && access(path.c_str(), F_OK) == 0) return false;
        std::string line;
        while (std::getline(in, line)) {
            if (key_of(line) != "screen_width_m") lines.push_back(line);  // superseded by screen_fov_deg
        }
        if (in.bad()) return false;
    }
    char distance[32], fov[32];
    std::snprintf(distance, sizeof(distance), "%.2f", distance_m);
    std::snprintf(fov, sizeof(fov), "%.1f", fov_deg);
    const std::pair<const char*, const char*> values[] = {
        {"screen_distance_m", distance}, {"screen_fov_deg", fov}, {"screen_curved", curved ? "1" : "0"}};
    for (const auto& [key, value] : values) {
        bool replaced = false;
        for (auto& line : lines) {
            if (key_of(line) == key) {
                line = std::string(key) + "=" + value;
                replaced = true;
                break;
            }
        }
        if (!replaced) lines.push_back(std::string(key) + "=" + value);
    }
    std::string text;
    for (const auto& line : lines) text += line + "\n";
    return ReplaceFile(path, text);
}

bool SaveKeys(const std::string& dir, const uint8_t regist_key[16], const uint8_t rp_key[16]) {
    return ReplaceFile(dir + "/xrconsole.keys",
                       "# written by XRConsole after registering with the console; delete to register again\n"
                       "regist_key=" + BytesToHex(regist_key, 16) + "\n" +
                       "rp_key=" + BytesToHex(rp_key, 16) + "\n");
}
