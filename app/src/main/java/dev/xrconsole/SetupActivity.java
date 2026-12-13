package dev.xrconsole;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.text.InputFilter;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * First-run setup, shown as a 2D window: (1) get the PSN account id: log in on a computer
 * (tools/xrconsole-login.html shows the code as a xrconsole:// QR code; the system scanner lets the
 * user copy it and this window picks it up from the clipboard), log in here in a WebView, or
 * type a known id,
 * (2) pick a PS5 found on the LAN (or type its IP), (3) enter the Link Device PIN and
 * register through libchiaki. Writes host / psn_account_id to xrconsole.conf and the
 * registration keys to xrconsole.keys, then returns to the VR activity.
 * The look (graphite canvas, modules, one teal action) comes from {@link Ui}.
 */
public class SetupActivity extends Activity {
    private static final String TAG = "XRConsole";
    private static final int STEPS = 3;

    static {
        System.loadLibrary("xrconsole");
    }

    /** Registers with the console via libchiaki and saves xrconsole.keys. Blocking, up to ~30 s.
     *  Returns "ok:<console name>" on success, otherwise an error message. */
    private static native String nativeRegister(String filesDir, String host, String psnAccountId, String pin);

    /** PS5s on the PSN account: "ok\n" + "uid\tname\t1|0" lines, or "error:<message>". Blocking. */
    private static native String nativeListPsnConsoles(String internalDir);

    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final ConsoleDiscovery discovery = new ConsoleDiscovery();
    private File filesDir;
    private ConfigFile config;
    private String accountId;
    private String host;
    private String hostName;
    private boolean loginHandled;
    private WifiManager.WifiLock wifiLock;
    /** Whether coming back to this window should look for a scanned setup link (step 1 only). */
    private boolean acceptClip;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        filesDir = getExternalFilesDir(null);
        if (filesDir == null) filesDir = getFilesDir();
        config = new ConfigFile(filesDir);
        accountId = config.get("psn_account_id");
        WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
        if (wifi != null) {
            // Same as during streaming: keeps the radio out of power save, which made every
            // connection to Sony from the headset start ~2 s late.
            wifiLock = wifi.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "xrconsole:setup");
            wifiLock.setReferenceCounted(false);
        }
        if (handleSetupLink(getIntent())) return;
        if (accountId == null) {
            showLoginChoice();
        } else {
            showConsoles();
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleSetupLink(intent);
    }

    private boolean handleSetupLink(Intent intent) {
        Uri data = intent == null ? null : intent.getData();
        if (data == null || !"xrconsole".equals(data.getScheme())) return false;
        handleSetupUri(data);
        return true;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        // The system QR scanner only offers "copy" for a xrconsole:// code, so pick it up from the
        // clipboard when the user comes back to this window.
        if (hasFocus && acceptClip) checkClipboard();
    }

    private void checkClipboard() {
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        ClipData clip = cm == null ? null : cm.getPrimaryClip();
        if (clip == null || clip.getItemCount() == 0) {
            Log.i(TAG, "clipboard: empty or not readable");
            return;
        }
        CharSequence cs = clip.getItemAt(0).coerceToText(this);
        String text = cs == null ? "" : cs.toString().trim();
        Uri uri = null;
        if (text.startsWith("xrconsole://setup")) {
            uri = Uri.parse(text);
        } else if (PsnLogin.codeFromRedirect(text) != null) {
            uri = Uri.parse("xrconsole://setup?code=" + Uri.encode(PsnLogin.codeFromRedirect(text)));
        }
        Log.i(TAG, "clipboard: " + text.length() + " chars, " + (uri != null ? "setup link" : "not a setup link"));
        if (uri == null) return;
        // A code works once: don't let it be picked up again on the next focus change.
        cm.clearPrimaryClip();
        handleSetupUri(uri);
    }

    /** xrconsole://setup?code=... (PSN code to exchange here) or ?account_id=... (already known). */
    private void handleSetupUri(Uri data) {
        acceptClip = false;
        String id = data.getQueryParameter("account_id");
        String code = PsnLogin.codeFromUserInput(data.getQueryParameter("code"));
        Log.i(TAG, "setup link received: " + (id != null ? "account id" : code != null ? "code" : "nothing usable"));
        if (id != null) {
            if (!PsnLogin.isValidAccountId(id)) {
                showRetry(1, "扫码登录", "二维码里的账号 ID 格式不对：" + id, this::showLoginChoice);
            } else {
                saveAccountId(id.trim(), error -> showRetry(1, "扫码登录", error, this::showLoginChoice));
            }
            return;
        }
        if (code == null) {
            showRetry(1, "扫码登录", "二维码里没有找到登录码：" + data, this::showLoginChoice);
            return;
        }
        discovery.stop();
        showMessage(1, "扫码登录", "已收到登录码，正在向 Sony 读取账号 ID。网络慢时可能要半分钟，请稍候…");
        exchangeCode(code, error -> showRetry(1, "扫码登录", error, this::showLoginChoice));
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (wifiLock != null) wifiLock.acquire();
    }

    @Override
    protected void onPause() {
        if (wifiLock != null) wifiLock.release();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        discovery.stop();
        worker.shutdownNow();
        super.onDestroy();
    }

    // ---- step 1: PSN account id ----------------------------------------------------------

    private void showLoginChoice() {
        discovery.stop();
        acceptClip = true;
        Page page = new Page(1, "登录你的 ", "PSN", " 账号",
                "需要读取你在 PS5 上使用的那个 PSN 账号的 ID。每个账号只需做一次。");
        page.add(option("在头显里登录", "推荐",
                "直接在这里打开 Sony 登录页，输入邮箱和密码，最快。",
                v -> showLogin()), 0);
        page.add(option("扫码登录", null,
                "头显里打不开 Sony 登录页，或者账号只能用 PS App 扫码登录时用：在电脑上打开 XRConsole 登录页登录 PSN，"
                        + "再用头显扫电脑屏幕上的二维码。",
                v -> showScanLogin()), 12);
        page.actions(accountId != null ? Ui.ghost(this, "返回", v -> showConsoles()) : null,
                Ui.ghost(this, "直接填写账号 ID", v -> showManualId()));
        page.show();
    }

    private void showScanLogin() {
        acceptClip = true;
        Page page = new Page(1, "在电脑上登录 ", "PSN", "，\n再用头显扫码", null);
        page.add(steps("怎么做",
                "在电脑浏览器里打开 XRConsole 登录页（和这个 App 一起发给你的 xrconsole-login.html），"
                        + "按页面提示登录 PSN。登录完成后页面上会出现一个二维码。",
                "点「打开扫码」，对准电脑屏幕上的二维码。",
                "扫到后点「复制」，再回到这个窗口，会自动继续。"), 0);
        page.actions(Ui.ghost(this, "返回", v -> showLoginChoice()),
                Ui.primary(this, "打开扫码", v -> openSystemScanner()));
        page.show();
    }

    private void openSystemScanner() {
        try {
            startActivity(new Intent("com.picoxr.qrcode.action.scan"));
        } catch (android.content.ActivityNotFoundException e) {
            showRetry(1, "扫码登录", "这台头显上没有系统扫码功能。可以改用「在头显里登录」。", this::showLoginChoice);
        }
    }

    private void showManualId() {
        acceptClip = true;
        Page page = new Page(1, "直接填写账号 ", "ID", "",
                "账号 ID 是 12 个字符左右、以 = 结尾的一串，例如 AbCdEfGhIjK=。"
                        + "获取成功后，它会显示在「选择 PS5」页面顶部。");
        page.add(Ui.sectionLabel(this, "PSN 账号 ID"), 0);
        EditText input = Ui.field(this, "例如 AbCdEfGhIjK=");
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setTypeface(Ui.MONO);
        input.setTextSize(22);
        input.setImeOptions(EditorInfo.IME_ACTION_DONE);
        if (accountId != null) input.setText(accountId);
        page.add(input, 10);
        TextView status = Ui.status(this);
        page.add(status, 14);
        Button ok = Ui.primary(this, "确定", v -> {
            String id = input.getText().toString().trim();
            if (!PsnLogin.isValidAccountId(id)) {
                status.setText("格式不对：账号 ID 应该是 12 个字符左右、以 = 结尾。");
                return;
            }
            saveAccountId(id, status::setText);
        });
        onDone(input, ok);
        page.actions(Ui.ghost(this, "返回", v -> showLoginChoice()), ok);
        page.show();
        input.requestFocus();
    }

    /** Runs the code exchange off the UI thread; on failure passes a user-facing message. */
    private void exchangeCode(String code, Consumer<String> onError) {
        worker.execute(() -> {
            String id;
            try {
                PsnLogin.Login login = PsnLogin.fetchLogin(code);
                id = login.accountId;
                try {
                    PsnLogin.saveTokens(getFilesDir(), login);
                } catch (IOException e) {
                    Log.w(TAG, "could not save PSN tokens: " + e);
                }
            } catch (PsnLogin.CodeRejectedException e) {
                runOnUiThread(() -> onError.accept("Sony 不接受这个登录码：可能已经过期或用过了。"
                        + "请在登录页点「重新开始」再登录一次，拿到新的二维码后尽快扫。"));
                return;
            } catch (PsnLogin.AnswerLostException e) {
                runOnUiThread(() -> onError.accept("请求已经发给 Sony，但一直没收到回复（" + e.getMessage()
                        + "）。这个登录码可能已经用掉了，请重新登录一次再试。"));
                return;
            } catch (IOException e) {
                runOnUiThread(() -> onError.accept("连不上 Sony 服务器（" + e.getMessage()
                        + "）。请检查头显的网络后重试。"));
                return;
            }
            runOnUiThread(() -> saveAccountId(id, onError));
        });
    }

    private void saveAccountId(String id, Consumer<String> onError) {
        try {
            config.set("psn_account_id", id);
        } catch (IOException e) {
            onError.accept("写配置失败：" + e.getMessage());
            return;
        }
        accountId = id;
        showConsoles();
    }

    private void showLogin() {
        discovery.stop();
        acceptClip = true;
        loginHandled = false;
        Page page = new Page(1, "在头显里登录 ", "PSN", "",
                "请登录 PS5 上使用的同一个 PSN 账号。只用于读取账号 ID，账号和密码不会被保存。"
                        + "如果页面一直打不开，返回后改用扫码登录。", false);
        WebView web = new WebView(this);
        WebSettings settings = web.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        // Look like a regular Chrome tab rather than an embedded WebView.
        settings.setUserAgentString(settings.getUserAgentString().replace("; wv", "")
                .replaceAll("Version/[0-9.]+ ", ""));
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                return handleRedirect(request.getUrl().toString());
            }

            @Override
            public void onPageStarted(WebView view, String url, Bitmap favicon) {
                if (handleRedirect(url)) view.stopLoading();
            }
        });
        // The login page in a rounded module-shaped frame.
        FrameLayout frame = new FrameLayout(this);
        frame.setBackground(Ui.rounded(Ui.MODULE, Ui.dp(this, 14)));
        frame.setClipToOutline(true);
        frame.addView(web, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        page.fill(frame);
        page.actions(Ui.ghost(this, "返回", v -> showLoginChoice()));
        page.show();
        web.loadUrl(PsnLogin.loginUrl());
    }

    private boolean handleRedirect(String url) {
        String code = PsnLogin.codeFromRedirect(url);
        if (code == null) return false;
        if (loginHandled) return true;
        loginHandled = true;
        showMessage(1, "在头显里登录 PSN", "正在向 Sony 换取账号 ID。网络慢时可能要半分钟，请稍候…");
        exchangeCode(code, error -> showRetry(1, "在头显里登录 PSN", "获取账号 ID 失败：" + error,
                this::showLoginChoice));
        return true;
    }

    // ---- step 2: pick a console ----------------------------------------------------------

    private void showConsoles() {
        acceptClip = false;
        Page page = new Page(2, "选择你的 ", "PS5", "",
                "在家：下面列出局域网里找到的 PS5（开机或待机），点一下，第一次要输 PIN。");

        // Account in use.
        LinearLayout account = Ui.module(this);
        account.addView(Ui.sectionLabel(this, "PSN 账号 ID"));
        TextView id = Ui.text(this, accountId, 20, Ui.INK, Ui.MONO);
        id.setTextIsSelectable(true);
        account.addView(id, Ui.matchWidth(this, 8));
        account.addView(Ui.meta(this, "换头显或重装时可以直接填写，不用再登录。"), Ui.matchWidth(this, 8));
        page.add(account, 0);

        // At home: consoles found on the LAN, or a typed address.
        LinearLayout lan = Ui.module(this);
        TextView searching = Ui.tag(this, "正在搜索", 0);
        lan.addView(Ui.moduleHeader(this, "在家 · 局域网", searching));
        List<ConsoleDiscovery.Console> consoles = new ArrayList<>();
        LinearLayout rows = rowList();
        rows.addView(emptyRow("正在局域网里搜索 PS5，开机或待机都能找到…"));
        lan.addView(rows, Ui.matchWidth(this, 10));

        lan.addView(Ui.hairline(this), Ui.matchWidth(this, 10));
        LinearLayout manual = new LinearLayout(this);
        manual.setOrientation(LinearLayout.HORIZONTAL);
        manual.setGravity(Gravity.CENTER_VERTICAL);
        EditText ip = Ui.field(this, "或手动输入 PS5 的 IP");
        ip.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        ip.setImeOptions(EditorInfo.IME_ACTION_GO);
        String savedHost = config.get("host");
        if (savedHost != null) ip.setText(savedHost);
        manual.addView(ip, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        Button useIp = Ui.ghost(this, "使用此 IP", v -> {
            String text = ip.getText().toString().trim();
            if (!text.isEmpty()) selectHost(text, text);
        });
        onDone(ip, useIp);
        LinearLayout.LayoutParams useIpLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        useIpLp.setMarginStart(Ui.dp(this, 12));
        manual.addView(useIp, useIpLp);
        lan.addView(manual, Ui.matchWidth(this, 18));
        page.add(lan, 12);

        page.add(psnSection(), 12);

        Button start = null;
        if ((savedHost != null && new File(filesDir, "xrconsole.keys").exists())
                || config.get("psn_console_uid") != null) {
            start = Ui.primary(this, "直接开始", v -> launchVr());
        }
        page.actions(Ui.ghost(this, "更换 PSN 账号", v -> showLoginChoice()), start);
        page.show();

        discovery.start(console -> runOnUiThread(() -> {
            boolean known = false;
            for (int i = 0; i < consoles.size(); i++) {
                if (consoles.get(i).hostId.equals(console.hostId)) {
                    consoles.set(i, console);
                    known = true;
                    break;
                }
            }
            if (!known) consoles.add(console);
            searching.setText("找到 " + consoles.size() + " 台");
            rows.removeAllViews();
            for (ConsoleDiscovery.Console c : consoles) {
                addRow(rows, consoleRow(c.name, c.ip,
                        Ui.tag(this, c.ready ? "已开机" : "待机中", c.ready ? Ui.INK : Ui.TERTIARY),
                        v -> selectHost(c.ip, c.name)));
            }
        }));
    }

    /** Consoles on the PSN account, for playing away from home (Remote Play over the internet). */
    private LinearLayout psnSection() {
        LinearLayout box = Ui.module(this);
        box.addView(Ui.moduleHeader(this, "不在家 · 通过 PSN", null));
        TextView status = Ui.meta(this, "");
        box.addView(status, Ui.matchWidth(this, 10));
        LinearLayout rows = rowList();
        box.addView(rows, Ui.matchWidth(this, 6));
        File internal = getFilesDir();
        if (!new File(internal, "psn_tokens").exists()) {
            status.setText("需要重新登录一次 PSN，保存通过 PSN 连接要用的登录凭据。");
            rows.addView(Ui.link(this, "重新登录 PSN  ›", v -> showLoginChoice()), linkLp());
            return box;
        }
        status.setText("正在从 PSN 读取这个账号下的 PS5…");
        worker.execute(() -> {
            String result = nativeListPsnConsoles(internal.getAbsolutePath());
            runOnUiThread(() -> showPsnConsoles(result, status, rows));
        });
        return box;
    }

    private void showPsnConsoles(String result, TextView status, LinearLayout rows) {
        if (result == null || !result.startsWith("ok")) {
            status.setText(result == null ? "读取 PSN 主机列表失败。" : result.replaceFirst("^error:", ""));
            rows.addView(Ui.link(this, "重新登录 PSN  ›", v -> showLoginChoice()), linkLp());
            return;
        }
        String current = config.get("psn_console_uid");
        int shown = 0;
        for (String line : result.split("\n")) {
            String[] f = line.split("\t", -1);
            if (f.length < 3 || f[0].length() != 64) continue;
            String uid = f[0];
            String name = f[1].isEmpty() ? "PS5" : f[1];
            boolean enabled = "1".equals(f[2]);
            TextView tag = !enabled ? Ui.tag(this, "未开启远程游玩", 0)
                    : uid.equals(current) ? Ui.tag(this, "已选", Ui.INK) : null;
            View row = consoleRow(name, enabled ? "通过 PSN 连接，不用 PIN" : "在 PS5 上开启远程游玩后再试", tag,
                    v -> selectPsnConsole(uid, name));
            row.setEnabled(enabled);
            addRow(rows, row);
            shown++;
        }
        status.setText(shown == 0 ? "这个 PSN 账号下没有找到 PS5。"
                : "点一下主机。之后在家会自动走局域网（需要上面注册过），不在家时通过 PSN 连接，不用 PIN。");
    }

    private void selectPsnConsole(String uid, String name) {
        try {
            config.set("psn_console_uid", uid);
            config.set("psn_console_name", name);
        } catch (IOException e) {
            showRetry(2, "通过 PSN 连接", "写配置失败：" + e.getMessage(), this::showConsoles);
            return;
        }
        discovery.stop();
        showMessage(2, "通过 PSN 连接", "已选择 " + name + "，正在进入游戏画面。通过 PSN 建立连接要十几秒。");
        getWindow().getDecorView().postDelayed(this::launchVr, 1500);
    }

    private void selectHost(String ip, String name) {
        discovery.stop();
        host = ip;
        hostName = name;
        showPin();
    }

    // ---- step 3: Link Device PIN + registration -----------------------------------------

    private void showPin() {
        acceptClip = false;
        Page page = new Page(3, "关联 ", hostName, "", null);
        page.add(steps(null,
                "在 PS5 上打开 设置 › 系统 › 远程游玩 › 关联设备。",
                "把屏幕上显示的 8 位数字输入到下面。注册完成前请保持该界面打开。"), 0);
        page.add(Ui.sectionLabel(this, "关联设备 PIN"), 24);
        EditText pin = Ui.field(this, "8 位数字");
        pin.setInputType(InputType.TYPE_CLASS_NUMBER);
        pin.setFilters(new InputFilter[] {new InputFilter.LengthFilter(8)});
        pin.setTypeface(Ui.MONO);
        pin.setTextSize(30);
        pin.setLetterSpacing(0.3f);
        pin.setGravity(Gravity.CENTER);
        pin.setMinHeight(Ui.dp(this, 72));
        pin.setImeOptions(EditorInfo.IME_ACTION_DONE);
        page.add(pin, 10);
        TextView status = Ui.status(this);
        page.add(status, 14);
        Button register = Ui.primary(this, "注册", null);
        register.setOnClickListener(v -> {
            String code = pin.getText().toString().trim();
            if (code.length() != 8) {
                status.setText("请输入 8 位数字");
                return;
            }
            register.setEnabled(false);
            status.setText("正在注册（最多约 30 秒）…");
            worker.execute(() -> {
                String result = nativeRegister(filesDir.getAbsolutePath(), host, accountId, code);
                runOnUiThread(() -> onRegistered(result, status, register));
            });
        });
        onDone(pin, register);
        page.actions(Ui.ghost(this, "返回", v -> showConsoles()), register);
        page.show();
        pin.requestFocus();
    }

    private void onRegistered(String result, TextView status, Button register) {
        if (result != null && result.startsWith("ok:")) {
            try {
                config.set("host", host);
            } catch (IOException e) {
                status.setText("注册成功，但写配置失败：" + e.getMessage());
                register.setEnabled(true);
                return;
            }
            status.setText("注册成功：" + result.substring(3) + "，正在进入游戏画面…");
            status.postDelayed(this::launchVr, 1000);
        } else {
            status.setText("注册失败：" + result + "\n请确认 PS5 上的关联设备界面仍然打开，必要时重新获取数字。");
            register.setEnabled(true);
        }
    }

    private void launchVr() {
        Intent intent = new Intent();
        intent.setClassName(getPackageName(), "android.app.NativeActivity");
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(intent);
        finish();
    }

    // ---- pages and pieces ----------------------------------------------------------------

    /**
     * One screen: a nav bar (title, step "01 / 03") over the graphite canvas, a step line, the
     * headline with its one serif word, an optional lead, the content, and an action row pinned
     * at the bottom.
     */
    private final class Page {
        final LinearLayout root;
        final LinearLayout body;
        final LinearLayout footer;

        Page(int step, String before, String accent, String after, String lead) {
            this(step, before, accent, after, lead, true);
        }

        Page(int step, String before, String accent, String after, String lead, boolean scroll) {
            root = new LinearLayout(SetupActivity.this);
            root.setOrientation(LinearLayout.VERTICAL);
            root.setBackground(Ui.canvas(SetupActivity.this));
            // targetSdk 35 draws edge to edge: keep content clear of system bars and the keyboard.
            root.setOnApplyWindowInsetsListener((v, insets) -> {
                android.graphics.Insets i = insets.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                v.setPadding(i.left, i.top, i.right, i.bottom);
                return WindowInsets.CONSUMED;
            });

            LinearLayout nav = new LinearLayout(SetupActivity.this);
            nav.setOrientation(LinearLayout.HORIZONTAL);
            nav.setGravity(Gravity.CENTER_VERTICAL);
            nav.setPadding(dp(20), 0, dp(20), 0);
            nav.addView(Ui.text(SetupActivity.this, "XRConsole", 18, Ui.INK, Ui.REGULAR));
            TextView sub = Ui.text(SetupActivity.this, "设置", 18, Ui.SECONDARY, Ui.LIGHT);
            sub.setPadding(dp(10), 0, 0, 0);
            nav.addView(sub, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            if (step > 0) {
                nav.addView(Ui.text(SetupActivity.this, String.format("%02d / %02d", step, STEPS), 14,
                        Ui.TERTIARY, Ui.MONO));
            }
            root.addView(nav, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(60)));
            root.addView(Ui.hairline(SetupActivity.this));

            LinearLayout col = Ui.column(SetupActivity.this, 760);
            col.setPadding(dp(20), dp(24), dp(20), dp(24));
            if (step > 0) col.addView(Ui.progress(SetupActivity.this, step, STEPS), Ui.matchWidth());
            col.addView(Ui.hero(SetupActivity.this, before, accent, after), Ui.matchWidth(SetupActivity.this, 24));
            if (lead != null) {
                TextView l = Ui.body(SetupActivity.this, lead);
                l.setTextColor(Ui.SECONDARY);
                col.addView(l, Ui.matchWidth(SetupActivity.this, 14));
            }
            body = new LinearLayout(SetupActivity.this);
            body.setOrientation(LinearLayout.VERTICAL);
            col.addView(body, scroll ? Ui.matchWidth(SetupActivity.this, 28)
                    : weighted(28));

            FrameLayout center = new FrameLayout(SetupActivity.this);
            center.addView(col, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    scroll ? ViewGroup.LayoutParams.WRAP_CONTENT : ViewGroup.LayoutParams.MATCH_PARENT,
                    Gravity.CENTER_HORIZONTAL));
            if (scroll) {
                ScrollView sv = new ScrollView(SetupActivity.this);
                sv.setFillViewport(true);
                sv.setOverScrollMode(View.OVER_SCROLL_NEVER);
                sv.addView(center);
                root.addView(sv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
            } else {
                root.addView(center, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
            }

            footer = new LinearLayout(SetupActivity.this);
            footer.setOrientation(LinearLayout.VERTICAL);
            footer.setVisibility(View.GONE);
            root.addView(footer, Ui.matchWidth());
        }

        void add(View v, int topMarginDp) {
            body.addView(v, Ui.matchWidth(SetupActivity.this, topMarginDp));
        }

        /** Content that takes the rest of the height (non-scrolling pages). */
        void fill(View v) {
            body.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        }

        void actions(View... buttons) {
            footer.removeAllViews();
            footer.addView(Ui.hairline(SetupActivity.this));
            LinearLayout col = Ui.column(SetupActivity.this, 760);
            col.setPadding(dp(20), dp(14), dp(20), dp(18));
            col.addView(Ui.actions(SetupActivity.this, buttons), Ui.matchWidth());
            FrameLayout center = new FrameLayout(SetupActivity.this);
            center.addView(col, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER_HORIZONTAL));
            footer.addView(center, Ui.matchWidth());
            footer.setVisibility(View.VISIBLE);
        }

        void show() {
            setContentView(root);
        }

        private LinearLayout.LayoutParams weighted(int topMarginDp) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
            lp.topMargin = dp(topMarginDp);
            return lp;
        }
    }

    private static final Pattern LATIN_WORD = Pattern.compile("[A-Za-z][A-Za-z0-9-]+");

    /** Headline for a message page: the first Latin word (PSN, PS5…) becomes the serif word. */
    private Page messagePage(int step, String title) {
        Matcher m = LATIN_WORD.matcher(title);
        if (m.find()) {
            return new Page(step, title.substring(0, m.start()), m.group(), title.substring(m.end()), null);
        }
        return new Page(step, title, "", "", null);
    }

    private void showMessage(int step, String title, String message) {
        Page page = messagePage(step, title);
        LinearLayout box = Ui.module(this);
        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        bar.setIndeterminateTintList(ColorStateList.valueOf(Ui.TEXT));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(Ui.HAIRLINE));
        box.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(4)));
        TextView t = Ui.body(this, message);
        t.setTextColor(Ui.INK);
        box.addView(t, Ui.matchWidth(this, 16));
        page.add(box, 0);
        page.show();
    }

    private void showRetry(int step, String title, String message, Runnable retry) {
        Page page = messagePage(step, title);
        LinearLayout box = Ui.module(this);
        box.addView(Ui.moduleHeader(this, "没有完成", null));
        TextView t = Ui.status(this);
        t.setText(message);
        box.addView(t, Ui.matchWidth(this, 12));
        page.add(box, 0);
        page.actions(Ui.primary(this, "重试", v -> retry.run()));
        page.show();
    }

    /** A step-1 choice: the whole module is the button. */
    private View option(String label, String tag, String explanation, View.OnClickListener onClick) {
        LinearLayout m = Ui.clickableModule(this, onClick);
        LinearLayout trailing = new LinearLayout(this);
        trailing.setOrientation(LinearLayout.HORIZONTAL);
        trailing.setGravity(Gravity.CENTER_VERTICAL);
        if (tag != null) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMarginEnd(dp(14));
            trailing.addView(Ui.tag(this, tag, Ui.TEAL), lp);
        }
        trailing.addView(Ui.chevron(this));
        m.addView(Ui.moduleHeader(this, label, trailing));
        TextView t = Ui.meta(this, explanation);
        t.setTextSize(15);
        t.setPadding(dp(25), 0, dp(24), 0);
        m.addView(t, Ui.matchWidth(this, 10));
        return m;
    }

    /** A module of numbered steps (mono 01, 02…) ruled with hairlines. */
    private LinearLayout steps(String header, String... lines) {
        LinearLayout m = Ui.module(this);
        if (header != null) m.addView(Ui.moduleHeader(this, header, null));
        for (int i = 0; i < lines.length; i++) {
            if (header != null || i > 0) m.addView(Ui.hairline(this), Ui.matchWidth(this, 14));
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            TextView n = Ui.text(this, String.format("%02d", i + 1), 14, Ui.TERTIARY, Ui.MONO);
            n.setPadding(0, dp(3), 0, 0);
            row.addView(n, new LinearLayout.LayoutParams(dp(40), ViewGroup.LayoutParams.WRAP_CONTENT));
            row.addView(Ui.body(this, lines[i]), new LinearLayout.LayoutParams(0,
                    ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            m.addView(row, Ui.matchWidth(this, (header != null || i > 0) ? 14 : 0));
        }
        return m;
    }

    /** Rows inside a module; the rows' hover backgrounds reach slightly past the module text. */
    private LinearLayout rowList() {
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        return rows;
    }

    private void addRow(LinearLayout rows, View row) {
        if (rows.getChildCount() > 0) rows.addView(Ui.hairline(this));
        LinearLayout.LayoutParams lp = Ui.matchWidth();
        lp.setMarginStart(-dp(12));
        lp.setMarginEnd(-dp(12));
        rows.addView(row, lp);
    }

    private View emptyRow(String text) {
        TextView t = Ui.meta(this, text);
        t.setTextSize(15);
        t.setPadding(0, dp(8), 0, dp(4));
        return t;
    }

    /** A console: name over a mono detail line, a state tag and a chevron. */
    private View consoleRow(String name, String detail, TextView tag, View.OnClickListener onClick) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12), dp(14), dp(12), dp(14));
        android.graphics.drawable.StateListDrawable bg = new android.graphics.drawable.StateListDrawable();
        android.graphics.drawable.GradientDrawable focused = Ui.rounded(Ui.MODULE_HOVER, dp(10));
        focused.setStroke(Math.max(1, dp(1)), Ui.INK);
        bg.addState(new int[] {android.R.attr.state_focused}, focused);
        bg.addState(new int[] {android.R.attr.state_hovered}, Ui.rounded(Ui.MODULE_HOVER, dp(10)));
        row.setBackground(bg);
        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(onClick);
        row.setStateListAnimator(Ui.pressFade());

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        text.addView(Ui.text(this, name, 18, Ui.INK, Ui.REGULAR));
        TextView d = Ui.text(this, detail, 14, Ui.SECONDARY, detail.matches("[0-9.:]+") ? Ui.MONO : Ui.REGULAR);
        text.addView(d, Ui.matchWidth(this, 6));
        row.addView(text, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (tag != null) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMarginEnd(dp(14));
            row.addView(tag, lp);
        }
        row.addView(Ui.chevron(this));
        return row;
    }

    private LinearLayout.LayoutParams linkLp() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(4);
        lp.setMarginStart(-dp(4));
        return lp;
    }

    /** The keyboard's done/go key presses {@code action}. */
    private static void onDone(EditText field, Button action) {
        field.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE || actionId == EditorInfo.IME_ACTION_GO) {
                if (action.isEnabled()) action.performClick();
                return true;
            }
            return false;
        });
    }

    private int dp(int v) {
        return Ui.dp(this, v);
    }
}
