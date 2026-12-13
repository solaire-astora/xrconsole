#include "psn_auth.h"

#include <curl/curl.h>
#include <dirent.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>

#include "log.h"

namespace {

// Same client as PsnLogin.java (the official Remote Play Windows client, as chiaki-ng uses).
constexpr char kClientId[] = "ba495a24-818c-472b-b12d-ff231c1b5745";
constexpr char kClientSecret[] = "mvaiZkRsAsI1IBkY";
constexpr char kTokenUrl[] = "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/token";
constexpr char kScope[] =
    "psn:clientapp referenceDataService:countryConfig.read pushNotification:webSocket.desktop.connect "
    "sessionManager:remotePlaySession.system.update";
constexpr char kRedirect[] = "https://remoteplay.dl.playstation.net/remoteplay/redirect";
constexpr char kTokenFile[] = "/psn_tokens";
constexpr int64_t kRefreshMarginSeconds = 300;

std::mutex g_token_mutex;  // SetupActivity's worker and the VR side share the file

struct Tokens {
    std::string access;
    std::string refresh;
    int64_t expires_at = 0;
};

bool LoadTokens(const std::string& dir, Tokens* out) {
    std::ifstream in(dir + kTokenFile);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "access_token") out->access = value;
        else if (key == "refresh_token") out->refresh = value;
        else if (key == "expires_at") out->expires_at = std::strtoll(value.c_str(), nullptr, 10);
    }
    return !out->refresh.empty();
}

bool SaveTokens(const std::string& dir, const Tokens& t) {
    const std::string path = dir + kTokenFile, tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        out << "access_token=" << t.access << "\nrefresh_token=" << t.refresh << "\nexpires_at=" << t.expires_at
            << "\n";
        if (!out) return false;
    }
    chmod(tmp.c_str(), 0600);
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

// Just enough JSON for Sony's flat token response.
bool JsonString(const std::string& json, const char* key, std::string* out) {
    const std::string pattern = std::string("\"") + key + "\"";
    size_t p = json.find(pattern);
    if (p == std::string::npos) return false;
    p = json.find(':', p + pattern.size());
    if (p == std::string::npos) return false;
    p = json.find('"', p);
    if (p == std::string::npos) return false;
    const size_t end = json.find('"', p + 1);
    if (end == std::string::npos) return false;
    *out = json.substr(p + 1, end - p - 1);
    return true;
}

bool JsonInt(const std::string& json, const char* key, int64_t* out) {
    const std::string pattern = std::string("\"") + key + "\"";
    size_t p = json.find(pattern);
    if (p == std::string::npos) return false;
    p = json.find(':', p + pattern.size());
    if (p == std::string::npos) return false;
    *out = std::strtoll(json.c_str() + p + 1, nullptr, 10);
    return true;
}

size_t AppendCb(char* data, size_t size, size_t n, void* user) {
    static_cast<std::string*>(user)->append(data, size * n);
    return size * n;
}

std::string Escape(CURL* curl, const char* s) {
    char* e = curl_easy_escape(curl, s, 0);
    std::string out = e ? e : "";
    curl_free(e);
    return out;
}

bool Refresh(Tokens* t, std::string* error) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        *error = "curl_easy_init failed";
        return false;
    }
    const std::string body = "grant_type=refresh_token&refresh_token=" + Escape(curl, t->refresh.c_str()) +
                             "&scope=" + Escape(curl, kScope) + "&redirect_uri=" + Escape(curl, kRedirect);
    std::string response;
    curl_easy_setopt(curl, CURLOPT_URL, kTokenUrl);
    curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
    curl_easy_setopt(curl, CURLOPT_USERNAME, kClientId);
    curl_easy_setopt(curl, CURLOPT_PASSWORD, kClientSecret);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, AppendCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    const CURLcode res = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    double total = 0;
    curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &total);
    curl_easy_cleanup(curl);
    LOGI("PSN token refresh: %s, HTTP %ld, %.0f ms", curl_easy_strerror(res), status, total * 1000);
    if (res != CURLE_OK) {
        *error = std::string("连不上 Sony：") + curl_easy_strerror(res);
        return false;
    }
    Tokens fresh;
    int64_t expires_in = 0;
    if (status != 200 || !JsonString(response, "access_token", &fresh.access) ||
        !JsonInt(response, "expires_in", &expires_in)) {
        // 400/401 means the refresh token is no longer accepted: a new login is needed.
        *error = "Sony 拒绝刷新登录（HTTP " + std::to_string(status) + "），请重新登录 PSN";
        return false;
    }
    if (!JsonString(response, "refresh_token", &fresh.refresh)) fresh.refresh = t->refresh;
    fresh.expires_at = static_cast<int64_t>(std::time(nullptr)) + expires_in;
    *t = fresh;
    return true;
}

bool AppendPemBlocks(const std::string& file, std::string* out) {
    std::ifstream in(file);
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    static const std::string kBegin = "-----BEGIN CERTIFICATE-----", kEnd = "-----END CERTIFICATE-----";
    bool any = false;
    for (size_t p = text.find(kBegin); p != std::string::npos; p = text.find(kBegin, p)) {
        const size_t e = text.find(kEnd, p);
        if (e == std::string::npos) break;
        out->append(text, p, e + kEnd.size() - p);
        out->push_back('\n');
        p = e + kEnd.size();
        any = true;
    }
    return any;
}

}  // namespace

void PrepareCaBundle(const std::string& internal_dir) {
    static std::once_flag once;
    std::call_once(once, [&] {
        // Android 14+ updates the CA store through the Conscrypt APEX; older releases use /system.
        std::string bundle;
        int count = 0;
        for (const char* store : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
            DIR* d = opendir(store);
            if (!d) continue;
            while (dirent* e = readdir(d)) {
                if (e->d_name[0] == '.') continue;
                if (AppendPemBlocks(std::string(store) + "/" + e->d_name, &bundle)) count++;
            }
            closedir(d);
            if (count > 0) break;
        }
        const std::string path = internal_dir + "/cacert.pem";
        std::ofstream out(path, std::ios::trunc);
        out << bundle;
        if (!out || count == 0) {
            LOGE("CA bundle: %d certificates, could not write %s", count, path.c_str());
            return;
        }
        LOGI("CA bundle: %d system certificates in %s", count, path.c_str());
    });
}

bool HasPsnTokens(const std::string& internal_dir) {
    std::lock_guard<std::mutex> lock(g_token_mutex);
    Tokens t;
    return LoadTokens(internal_dir, &t);
}

std::string FreshPsnAccessToken(const std::string& internal_dir, std::string* error) {
    std::lock_guard<std::mutex> lock(g_token_mutex);
    Tokens t;
    if (!LoadTokens(internal_dir, &t)) {
        *error = "还没有 PSN 登录凭据，请先登录 PSN";
        return "";
    }
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    if (!t.access.empty() && t.expires_at - now > kRefreshMarginSeconds) return t.access;
    if (!Refresh(&t, error)) return "";
    if (!SaveTokens(internal_dir, t)) LOGW("could not save the refreshed PSN tokens");
    return t.access;
}
