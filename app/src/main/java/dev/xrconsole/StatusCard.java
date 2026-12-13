package dev.xrconsole;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.text.Layout;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.style.TypefaceSpan;
import android.util.Log;

import java.nio.ByteBuffer;

/**
 * The picture on the VR screen while nothing is streaming (status_screen.cpp): a graphite card in
 * the setup window's style that says what the app is waiting for. Called from the native thread;
 * draws into a bitmap and copies its RGBA bytes into a buffer the native side uploads with GLES.
 */
final class StatusCard {
    private StatusCard() {}

    // Must match ScreenStatus in status_screen.h.
    private static final int WAITING_FOR_CONFIG = 0;
    private static final int WORKING = 1;

    // Drawn in a 1920 x 1080 design space, scaled to the surface.
    private static final float W = 1920f, H = 1080f, MARGIN = 160f;

    /** Fills {@code out} (width * height * 4 bytes) with RGBA pixels; false on failure. */
    static boolean render(ByteBuffer out, int width, int height, int status) {
        try {
            Bitmap bmp = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(bmp);
            canvas.drawColor(Ui.CANVAS);
            float s = Math.min(width / W, height / H);
            canvas.translate((width - W * s) / 2f, (height - H * s) / 2f);
            canvas.scale(s, s);
            draw(canvas, status);
            out.rewind();
            bmp.copyPixelsToBuffer(out);  // ARGB_8888 is stored as R, G, B, A bytes
            bmp.recycle();
            return true;
        } catch (RuntimeException e) {
            Log.e("XRConsole", "status card: " + e);
            return false;
        }
    }

    private static void draw(Canvas c, int status) {
        final String state, tag, before, accent, after, body;
        final int dot;
        if (status == WAITING_FOR_CONFIG) {
            state = "等待设置";
            tag = "需要你操作";
            dot = Ui.TEAL;
            before = "在设置窗口里连接你的 ";
            accent = "PS5";
            after = "";
            body = "「XRConsole 设置」窗口已在前方打开：登录 PSN、选择主机、输入关联 PIN，完成后这里会自动开始。"
                    + "窗口关掉了的话，可以从应用列表里再打开「XRConsole 设置」。";
        } else if (status == WORKING) {
            state = "正在连接";
            tag = "进行中";
            dot = Ui.INK;
            before = "马上就好，正在唤醒 ";
            accent = "PS5";
            after = "";
            body = "正在唤醒主机并建立连接，通常几秒；通过 PSN 连接要十几秒。PS5 处于待机状态也可以。";
        } else {
            state = "暂时连不上";
            tag = "稍后自动重试";
            dot = Ui.TERTIARY;
            before = "检查一下 ";
            accent = "PS5";
            after = " 和网络";
            body = "几秒后会自动重试。请确认 PS5 已开机或处于待机、已开启远程游玩，并且和头显在同一个网络；"
                    + "不在家时，请在「XRConsole 设置」里选择通过 PSN 连接。";
        }

        Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        TextPaint text = new TextPaint(Paint.ANTI_ALIAS_FLAG);

        // Grid on the canvas only; the module covers it.
        Paint grid = new Paint();
        grid.setColor(Ui.GRID);
        grid.setStrokeWidth(2f);
        for (float x = 48; x < W; x += 48) c.drawLine(x, 0, x, H, grid);
        for (float y = 48; y < H; y += 48) c.drawLine(0, y, W, y, grid);

        // Nav: product name, hairline.
        text.setColor(Ui.INK);
        text.setTypeface(Ui.REGULAR);
        text.setTextSize(44);
        c.drawText("XRConsole", MARGIN, 140, text);
        float nameWidth = text.measureText("XRConsole");
        text.setColor(Ui.SECONDARY);
        text.setTypeface(Ui.LIGHT);
        c.drawText("远程游玩", MARGIN + nameWidth + 20, 140, text);
        fill.setColor(Ui.HAIRLINE);
        c.drawRect(MARGIN, 184, W - MARGIN, 186, fill);

        // The module.
        final float top = 250, bottom = 830, pad = 72;
        fill.setColor(Ui.MODULE);
        c.drawRoundRect(new RectF(MARGIN, top, W - MARGIN, bottom), 36, 36, fill);

        // Header: glyph, state, and a tag with a dot on the right.
        float base = top + pad + 34;
        text.setColor(Ui.INK);
        text.setTypeface(Ui.REGULAR);
        text.setTextSize(34);
        c.drawText(Ui.GLYPH, MARGIN + pad, base, text);
        text.setTypeface(Ui.MEDIUM);
        text.setTextSize(40);
        c.drawText(state, MARGIN + pad + 56, base, text);
        drawTag(c, tag, dot, W - MARGIN - pad, base);

        fill.setColor(Ui.HAIRLINE);
        c.drawRect(MARGIN + pad, base + 40, W - MARGIN - pad, base + 42, fill);

        // Headline with its one serif word, then the explanation.
        final int textWidth = (int) (W - 2 * MARGIN - 2 * pad);
        SpannableStringBuilder hero = new SpannableStringBuilder(before);
        int start = hero.length();
        hero.append(accent);
        hero.setSpan(new TypefaceSpan(Ui.SERIF_ITALIC), start, hero.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        hero.append(after);
        text.setColor(Ui.INK);
        text.setTypeface(Ui.LIGHT);
        text.setTextSize(88);
        text.setLetterSpacing(-0.02f);
        StaticLayout heroLayout = layout(hero, text, textWidth, 1.05f);
        c.save();
        c.translate(MARGIN + pad, base + 92);
        heroLayout.draw(c);
        c.restore();

        TextPaint bodyPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        bodyPaint.setColor(Ui.SECONDARY);
        bodyPaint.setTypeface(Ui.REGULAR);
        bodyPaint.setTextSize(38);
        StaticLayout bodyLayout = layout(body, bodyPaint, textWidth, 1.45f);
        c.save();
        c.translate(MARGIN + pad, base + 92 + heroLayout.getHeight() + 36);
        bodyLayout.draw(c);
        c.restore();

        // Controller hint under the module.
        TextPaint hint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        hint.setTypeface(Ui.MONO);
        hint.setTextSize(30);
        hint.setColor(Ui.TEXT);
        float y = bottom + 96;
        c.drawText("L3 + R3", MARGIN, y, hint);
        float x = MARGIN + hint.measureText("L3 + R3") + 24;
        hint.setTypeface(Ui.REGULAR);
        hint.setColor(Ui.TERTIARY);
        c.drawText("同时按住 1 秒，调整屏幕大小、距离和弯曲", x, y, hint);
    }

    /** Outlined tag, right edge at {@code right}, text baseline at {@code baseline}. */
    private static void drawTag(Canvas c, String label, int dot, float right, float baseline) {
        TextPaint t = new TextPaint(Paint.ANTI_ALIAS_FLAG);
        t.setTypeface(Ui.REGULAR);
        t.setTextSize(30);
        t.setColor(Ui.TEXT);
        final float padX = 24, dotSize = 12, gap = 14;
        float w = padX + dotSize + gap + t.measureText(label) + padX;
        RectF box = new RectF(right - w, baseline - 44, right, baseline + 16);
        Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(2f);
        stroke.setColor(Ui.OUTLINE);
        c.drawRoundRect(box, 16, 16, stroke);
        Paint d = new Paint(Paint.ANTI_ALIAS_FLAG);
        d.setColor(dot);
        c.drawCircle(box.left + padX + dotSize / 2f, box.centerY(), dotSize / 2f, d);
        c.drawText(label, box.left + padX + dotSize + gap, baseline, t);
    }

    private static StaticLayout layout(CharSequence s, TextPaint paint, int width, float spacing) {
        return StaticLayout.Builder.obtain(s, 0, s.length(), paint, width)
                .setAlignment(Layout.Alignment.ALIGN_NORMAL)
                .setLineSpacing(0f, spacing)
                .setIncludePad(false)
                .build();
    }
}
