package dev.xrconsole;

import android.net.Uri;
import android.util.Base64;
import android.util.Log;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * PSN login for Remote Play, the way chiaki-ng's desktop client does it
 * (gui/src/psnaccountid.cpp): log in on Sony's page, catch the redirect carrying an
 * authorization code, exchange it for a token and read the account's user_id from the
 * token info. Uses the official Remote Play Windows client's id, as chiaki does; that is
 * fine for a personal prototype but not for anything shipped.
 *
 * The login page can be opened anywhere (headset WebView, or a phone browser with the
 * user typing the code into the headset); only the code exchange has to run here.
 */
final class PsnLogin {
    static final String REDIRECT_PAGE = "https://remoteplay.dl.playstation.net/remoteplay/redirect";
    private static final String CLIENT_ID = "ba495a24-818c-472b-b12d-ff231c1b5745";
    private static final String CLIENT_SECRET = "mvaiZkRsAsI1IBkY";
    private static final String TOKEN_URL = "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/token";
    private static final String SCOPE = "psn:clientapp referenceDataService:countryConfig.read "
            + "pushNotification:webSocket.desktop.connect sessionManager:remotePlaySession.system.update";

    // A single request from a headset on a poor route to Sony took 8-10 s (TLS alone ~6 s),
    // so leave plenty of room: a code that times out after being sent is usually burnt.
    private static final int CONNECT_TIMEOUT_MS = 20000;
    private static final int READ_TIMEOUT_MS = 45000;
    private static final int ATTEMPTS = 3;
    private static final String TAG = "XRConsole";

    private static final Pattern CODE_IN_TEXT = Pattern.compile("[?&]code=([^&#\\s]+)");
    private static final Pattern CODE_CHARS = Pattern.compile("[A-Za-z0-9._~-]{4,128}");

    /** Sony refused the code: mistyped, expired or already used. A new login is needed. */
    static final class CodeRejectedException extends IOException {
        CodeRejectedException(String message) {
            super(message);
        }
    }

    /** The code was sent but no answer came back, so it may already be used up. */
    static final class AnswerLostException extends IOException {
        AnswerLostException(IOException cause) {
            super(cause.toString(), cause);
        }
    }

    private static final class HttpStatusException extends IOException {
        final int status;

        HttpStatusException(int status, String body) {
            super("HTTP " + status + ": " + body);
            this.status = status;
        }
    }

    /** What a login yields: the account id, and the tokens Remote Play over PSN needs. */
    static final class Login {
        final String accountId;
        final String accessToken;
        final String refreshToken;
        final long expiresIn;

        Login(String accountId, String accessToken, String refreshToken, long expiresIn) {
            this.accountId = accountId;
            this.accessToken = accessToken;
            this.refreshToken = refreshToken;
            this.expiresIn = expiresIn;
        }
    }

    private PsnLogin() {}

    /**
     * The login link, with a fresh client device id ({@code duid}) as chiaki-ng adds it: tokens
     * from a login without one are refused by PSN's remote play session API. tools/xrconsole-login.html
     * builds the same link.
     */
    static String loginUrl() {
        return "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/authorize"
                + "?service_entity=urn:service-entity:psn&response_type=code"
                + "&client_id=" + CLIENT_ID
                + "&redirect_uri=" + REDIRECT_PAGE
                + "&scope=" + Uri.encode(SCOPE)
                + "&request_locale=en_US&ui=pr&service_logo=ps&layout_type=popup&smcid=remoteplay"
                + "&prompt=always&PlatformPrivacyWs1=minimal"
                + "&duid=" + newClientDuid();
    }

    /** libchiaki's chiaki_holepunch_generate_client_device_uid: a fixed prefix + 16 random bytes. */
    static String newClientDuid() {
        byte[] b = new byte[16];
        new SecureRandom().nextBytes(b);
        StringBuilder sb = new StringBuilder("0000000700410080");
        for (byte x : b) sb.append(String.format("%02x", x & 0xff));
        return sb.toString();
    }

    /**
     * Stores the tokens for the native side (psn_auth.cpp reads and refreshes them) in the app's
     * internal files dir, readable by this app only.
     */
    static void saveTokens(File internalDir, Login login) throws IOException {
        long expiresAt = System.currentTimeMillis() / 1000 + login.expiresIn;
        String text = "access_token=" + login.accessToken + "\nrefresh_token=" + login.refreshToken
                + "\nexpires_at=" + expiresAt + "\n";
        File tmp = new File(internalDir, "psn_tokens.tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
        if (!tmp.renameTo(new File(internalDir, "psn_tokens"))) throw new IOException("rename psn_tokens failed");
    }

    /** Returns the authorization code if {@code url} is the post-login redirect, else null. */
    static String codeFromRedirect(String url) {
        if (url == null || !url.startsWith(REDIRECT_PAGE)) return null;
        String code = Uri.parse(url).getQueryParameter("code");
        return code == null || code.isEmpty() ? null : code;
    }

    /** Accepts what a user types or pastes: the bare code, or the whole redirect address. */
    static String codeFromUserInput(String input) {
        if (input == null) return null;
        String s = input.trim();
        Matcher m = CODE_IN_TEXT.matcher(s);
        if (m.find()) s = Uri.decode(m.group(1));
        return CODE_CHARS.matcher(s).matches() ? s : null;
    }

    /** True if {@code id} is a base64 account id as stored in xrconsole.conf (8 bytes). */
    static boolean isValidAccountId(String id) {
        if (id == null) return false;
        try {
            return Base64.decode(id.trim(), Base64.DEFAULT).length == 8;
        } catch (IllegalArgumentException e) {
            return false;
        }
    }

    /** Blocking: exchanges the code; the account id is the base64 of the 8-byte little-endian user_id. */
    static Login fetchLogin(String code) throws IOException {
        try {
            String body = "grant_type=authorization_code"
                    + "&code=" + enc(code)
                    + "&scope=" + enc(SCOPE)
                    + "&redirect_uri=" + enc(REDIRECT_PAGE);
            String tokenText;
            try {
                // An authorization code works once: only retry while nothing has been sent.
                tokenText = request("token", TOKEN_URL, "POST", body, false);
            } catch (HttpStatusException e) {
                if (e.status == 400 || e.status == 401) throw new CodeRejectedException(e.getMessage());
                throw e;
            }
            JSONObject token = new JSONObject(tokenText);
            String accessToken = token.getString("access_token");
            JSONObject info = new JSONObject(request("token info", TOKEN_URL + "/" + accessToken, "GET", null, true));
            long userId = Long.parseLong(info.getString("user_id"));
            byte[] bytes = new byte[8];
            for (int i = 0; i < 8; i++) bytes[i] = (byte) (userId >>> (8 * i));
            return new Login(Base64.encodeToString(bytes, Base64.NO_WRAP), accessToken,
                    token.optString("refresh_token", ""), token.optLong("expires_in", 0));
        } catch (org.json.JSONException | NumberFormatException e) {
            throw new IOException("unexpected PSN response: " + e.getMessage(), e);
        }
    }

    /** {@code label} is what gets logged: the URL may carry a token. */
    private static String request(String label, String url, String method, String formBody, boolean idempotent)
            throws IOException {
        IOException last = null;
        for (int attempt = 0; attempt < ATTEMPTS; attempt++) {
            HttpURLConnection conn = (HttpURLConnection) new URL(url).openConnection();
            boolean sent = false;
            long start = System.nanoTime();
            long connected = 0;
            try {
                conn.setRequestMethod(method);
                conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
                conn.setReadTimeout(READ_TIMEOUT_MS);
                String basic = Base64.encodeToString(
                        (CLIENT_ID + ":" + CLIENT_SECRET).getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP);
                conn.setRequestProperty("Authorization", "Basic " + basic);
                if (formBody != null) {
                    conn.setDoOutput(true);
                    conn.setRequestProperty("Content-Type", "application/x-www-form-urlencoded");
                }
                conn.connect(); // TCP + TLS only; the request itself goes out below
                sent = true;
                connected = System.nanoTime();
                if (formBody != null) {
                    try (OutputStream out = conn.getOutputStream()) {
                        out.write(formBody.getBytes(StandardCharsets.UTF_8));
                    }
                }
                int status = conn.getResponseCode();
                InputStream in = status < 400 ? conn.getInputStream() : conn.getErrorStream();
                String text = in == null ? "" : readAll(in);
                Log.i(TAG, "PSN " + label + ": attempt " + (attempt + 1) + ", connect " + ms(start, connected)
                        + " ms, total " + ms(start, System.nanoTime()) + " ms, HTTP " + status);
                if (status >= 400) throw new HttpStatusException(status, text);
                return text;
            } catch (HttpStatusException e) {
                throw e;
            } catch (IOException e) {
                Log.w(TAG, "PSN " + label + ": attempt " + (attempt + 1) + " failed after "
                        + ms(start, System.nanoTime()) + " ms (" + (sent ? "after" : "before")
                        + " sending): " + e);
                if (sent && !idempotent) throw new AnswerLostException(e);
                last = e;
            } finally {
                conn.disconnect();
            }
        }
        throw last;
    }

    private static long ms(long from, long to) {
        return to == 0 ? -1 : (to - from) / 1000000;
    }

    private static String readAll(InputStream in) throws IOException {
        try (InputStream s = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = s.read(buf)) > 0) out.write(buf, 0, n);
            return out.toString("UTF-8");
        }
    }

    private static String enc(String s) {
        try {
            return URLEncoder.encode(s, "UTF-8");
        } catch (java.io.UnsupportedEncodingException e) {
            throw new AssertionError(e);
        }
    }
}
