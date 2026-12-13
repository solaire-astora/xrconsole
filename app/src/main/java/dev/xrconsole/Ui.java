package dev.xrconsole;

import android.animation.ObjectAnimator;
import android.animation.StateListAnimator;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.TypefaceSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * The setup window's look, after the "Graphite Query" style: a graphite canvas with a faint square
 * grid, flat dark modules, light-weight white type with one italic serif word per screen, and a
 * single teal pill as the only colour. Built in code like the rest of the setup UI.
 */
final class Ui {
    private Ui() {}

    // Palette (dark).
    static final int CANVAS = 0xFF141414;
    static final int GRID = 0xFF1E2122;
    static final int MODULE = 0xFF1F1F1F;
    static final int MODULE_HOVER = 0xFF262727;
    static final int CHIP = 0xFF2A2C2D;
    static final int HAIRLINE = 0xFF2B2B2B;
    static final int OUTLINE = 0xFF4A4A4A;
    static final int INK = 0xFFF5F5F3;
    static final int TEXT = 0xFFD9D9D6;
    static final int SECONDARY = 0xFF9A9A97;
    static final int TERTIARY = 0xFF6A6A68;
    static final int TEAL = 0xFF22B8CF;
    static final int TEAL_INK = 0xFF0B2A30;

    static final Typeface LIGHT = Typeface.create("sans-serif-light", Typeface.NORMAL);
    static final Typeface REGULAR = Typeface.create("sans-serif", Typeface.NORMAL);
    static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    static final Typeface SERIF_ITALIC = Typeface.create(Typeface.SERIF, Typeface.ITALIC);
    static final Typeface MONO = Typeface.MONOSPACE;

    /** The module-header glyph (a text asterisk, not the emoji one). */
    static final String GLYPH = "✱";

    static int dp(Context c, float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                c.getResources().getDisplayMetrics()));
    }

    // ---- text -------------------------------------------------------------------------------

    static TextView text(Context c, CharSequence s, float sp, int color, Typeface face) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setTypeface(face);
        t.setIncludeFontPadding(false);
        return t;
    }

    static TextView body(Context c, CharSequence s) {
        TextView t = text(c, s, 17, TEXT, REGULAR);
        t.setLineSpacing(dp(c, 6), 1f);
        return t;
    }

    static TextView meta(Context c, CharSequence s) {
        TextView t = text(c, s, 14, SECONDARY, REGULAR);
        t.setLineSpacing(dp(c, 4), 1f);
        return t;
    }

    static TextView sectionLabel(Context c, CharSequence s) {
        TextView t = text(c, s, 13, TERTIARY, MEDIUM);
        t.setLetterSpacing(0.03f);
        return t;
    }

    /** An error or status line: a plain Ink sentence, no colour (Graphite Query has no red). */
    static TextView status(Context c) {
        TextView t = text(c, "", 16, INK, REGULAR);
        t.setLineSpacing(dp(c, 5), 1f);
        return t;
    }

    /**
     * The screen headline: light sans, with {@code accent} (one word, ideally Latin, e.g. "PSN")
     * set in an italic serif. Pass an empty accent for none.
     */
    static TextView hero(Context c, String before, String accent, String after) {
        SpannableStringBuilder s = new SpannableStringBuilder(before);
        if (!TextUtils.isEmpty(accent)) {
            int start = s.length();
            s.append(accent);
            s.setSpan(new TypefaceSpan(SERIF_ITALIC), start, s.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        s.append(after);
        TextView t = text(c, s, 32, INK, LIGHT);
        t.setLetterSpacing(-0.02f);
        t.setLineSpacing(dp(c, 4), 1f);
        return t;
    }

    // ---- surfaces ---------------------------------------------------------------------------

    /** The canvas: graphite with a 24dp square grid of 1px lines, felt rather than seen. */
    static Drawable canvas(Context c) {
        return new GridDrawable(dp(c, 24));
    }

    static GradientDrawable rounded(int fill, float radiusPx) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(radiusPx);
        return d;
    }

    static GradientDrawable outlined(Context c, int stroke, float radiusPx) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(0x00000000);
        d.setStroke(Math.max(1, dp(c, 1)), stroke);
        d.setCornerRadius(radiusPx);
        return d;
    }

    /** Module: a flat dark block, 14dp corners, no border or shadow. */
    static LinearLayout module(Context c) {
        LinearLayout m = new LinearLayout(c);
        m.setOrientation(LinearLayout.VERTICAL);
        m.setBackground(rounded(MODULE, dp(c, 14)));
        int p = dp(c, 18);
        m.setPadding(p, p, p, p);
        return m;
    }

    /**
     * A module you can click as a whole: lighter on hover (the headset's ray pointer), an Ink
     * outline when focused (gamepad), dimmed while pressed.
     */
    static LinearLayout clickableModule(Context c, View.OnClickListener onClick) {
        LinearLayout m = module(c);
        float r = dp(c, 14);
        StateListDrawable bg = new StateListDrawable();
        GradientDrawable focused = rounded(MODULE_HOVER, r);
        focused.setStroke(Math.max(1, dp(c, 1)), INK);
        bg.addState(new int[] {android.R.attr.state_focused}, focused);
        bg.addState(new int[] {android.R.attr.state_hovered}, rounded(MODULE_HOVER, r));
        bg.addState(new int[] {}, rounded(MODULE, r));
        m.setBackground(bg);
        m.setClickable(true);
        m.setFocusable(true);
        m.setOnClickListener(onClick);
        m.setStateListAnimator(pressFade());
        return m;
    }

    /** Module header: glyph, medium label, optional trailing view (a tag or a chevron). */
    static LinearLayout moduleHeader(Context c, String label, View trailing) {
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        TextView glyph = text(c, GLYPH, 15, INK, REGULAR);
        row.addView(glyph);
        TextView l = text(c, label, 18, INK, MEDIUM);
        l.setPadding(dp(c, 10), 0, 0, 0);
        row.addView(l, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        if (trailing != null) row.addView(trailing);
        return row;
    }

    static TextView chevron(Context c) {
        return text(c, "›", 24, SECONDARY, LIGHT);
    }

    /**
     * A 1dp rule. Its height is fixed in onMeasure, so it stays 1dp whatever LayoutParams it is
     * added with (a WRAP_CONTENT height would make a plain View take all the space left).
     */
    static View hairline(Context c) {
        final int thickness = Math.max(1, dp(c, 1));
        View v = new View(c) {
            @Override
            protected void onMeasure(int widthSpec, int heightSpec) {
                setMeasuredDimension(getDefaultSize(getSuggestedMinimumWidth(), widthSpec), thickness);
            }
        };
        v.setBackgroundColor(HAIRLINE);
        v.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, thickness));
        return v;
    }

    /** Outlined tag chip; with {@code dot} a small leading dot (teal = needs input, Ink = done). */
    static TextView tag(Context c, String label, int dot) {
        TextView t = text(c, label, 13, TEXT, REGULAR);
        t.setBackground(outlined(c, OUTLINE, dp(c, 8)));
        t.setPadding(dp(c, 10), dp(c, 5), dp(c, 10), dp(c, 5));
        if (dot != 0) {
            GradientDrawable d = new GradientDrawable();
            d.setShape(GradientDrawable.OVAL);
            d.setColor(dot);
            int s = dp(c, 6);
            d.setSize(s, s);
            t.setCompoundDrawablesRelativeWithIntrinsicBounds(d, null, null, null);
            t.setCompoundDrawablePadding(dp(c, 7));
        }
        return t;
    }

    /** Three-part step line under the header: done and current steps filled in Text. */
    static LinearLayout progress(Context c, int step, int of) {
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 1; i <= of; i++) {
            View seg = new View(c);
            seg.setBackground(rounded(i <= step ? TEXT : HAIRLINE, dp(c, 1)));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(c, 2), 1f);
            if (i > 1) lp.setMarginStart(dp(c, 6));
            row.addView(seg, lp);
        }
        return row;
    }

    // ---- controls ---------------------------------------------------------------------------

    /** Primary action: the one teal capsule on the screen. */
    static Button primary(Context c, String label, View.OnClickListener onClick) {
        Button b = pill(c, label, onClick);
        b.setTextColor(TEAL_INK);
        b.setTypeface(MEDIUM);
        StateListDrawable bg = new StateListDrawable();
        GradientDrawable focused = rounded(TEAL, dp(c, 27));
        focused.setStroke(dp(c, 2), INK);
        bg.addState(new int[] {android.R.attr.state_focused}, focused);
        bg.addState(new int[] {}, rounded(TEAL, dp(c, 27)));
        b.setBackground(bg);
        return b;
    }

    /** Secondary action: an outlined capsule, usually to the left of the primary one. */
    static Button ghost(Context c, String label, View.OnClickListener onClick) {
        Button b = pill(c, label, onClick);
        b.setTextColor(INK);
        b.setTypeface(REGULAR);
        float r = dp(c, 27);
        StateListDrawable bg = new StateListDrawable();
        GradientDrawable focused = outlined(c, INK, r);
        GradientDrawable hovered = outlined(c, SECONDARY, r);
        hovered.setColor(0x14FFFFFF);
        bg.addState(new int[] {android.R.attr.state_focused}, focused);
        bg.addState(new int[] {android.R.attr.state_hovered}, hovered);
        bg.addState(new int[] {}, outlined(c, OUTLINE, r));
        b.setBackground(bg);
        return b;
    }

    /** A borderless text action, for small secondary choices inside a module. */
    static Button link(Context c, String label, View.OnClickListener onClick) {
        Button b = new Button(c);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        b.setTextColor(new ColorStateList(new int[][] {{android.R.attr.state_hovered}, {}}, new int[] {INK, TEXT}));
        b.setTypeface(REGULAR);
        b.setBackground(null);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(dp(c, 40));
        b.setMinimumHeight(dp(c, 40));
        b.setPadding(dp(c, 4), 0, dp(c, 4), 0);
        b.setStateListAnimator(pressFade());
        if (onClick != null) b.setOnClickListener(onClick);
        return b;
    }

    private static Button pill(Context c, String label, View.OnClickListener onClick) {
        Button b = new Button(c);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17);
        b.setMinHeight(dp(c, 54));
        b.setMinimumHeight(dp(c, 54));
        b.setMinWidth(dp(c, 120));
        b.setMinimumWidth(dp(c, 120));
        b.setPadding(dp(c, 18), 0, dp(c, 18), 0);
        b.setSingleLine(true);
        b.setEllipsize(TextUtils.TruncateAt.END);
        b.setStateListAnimator(pressFade());
        if (onClick != null) b.setOnClickListener(onClick);
        return b;
    }

    /** Outlined text field: 1dp outline, 6dp corners, never filled; Ink outline when focused. */
    static EditText field(Context c, String hint) {
        EditText e = new EditText(c);
        e.setHint(hint);
        e.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        e.setTextColor(INK);
        e.setHintTextColor(SECONDARY);
        e.setTypeface(REGULAR);
        e.setSingleLine(true);
        float r = dp(c, 6);
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] {android.R.attr.state_focused}, outlined(c, INK, r));
        bg.addState(new int[] {}, outlined(c, OUTLINE, r));
        e.setBackground(bg);
        e.setMinHeight(dp(c, 54));
        e.setMinimumHeight(dp(c, 54));
        e.setPadding(dp(c, 16), 0, dp(c, 16), 0);
        return e;
    }

    /**
     * Row of actions: ghost(s) then primary, 12dp apart. Two or more share the row equally (the
     * setup window is only ~430dp wide); a single one sits on the right.
     */
    static LinearLayout actions(Context c, View... buttons) {
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        int count = 0;
        for (View b : buttons) if (b != null) count++;
        boolean first = true;
        for (View b : buttons) {
            if (b == null) continue;
            LinearLayout.LayoutParams lp = count > 1
                    ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                    : new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                            ViewGroup.LayoutParams.WRAP_CONTENT);
            if (!first) lp.setMarginStart(dp(c, 12));
            row.addView(b, lp);
            first = false;
        }
        return row;
    }

    static LinearLayout.LayoutParams matchWidth() {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
    }

    static LinearLayout.LayoutParams matchWidth(Context c, int topMarginDp) {
        LinearLayout.LayoutParams lp = matchWidth();
        lp.topMargin = dp(c, topMarginDp);
        return lp;
    }

    /** A vertical column that is never wider than {@code maxDp}; centre it in a FrameLayout. */
    static LinearLayout column(Context c, int maxDp) {
        final int max = dp(c, maxDp);
        LinearLayout col = new LinearLayout(c) {
            @Override
            protected void onMeasure(int widthSpec, int heightSpec) {
                if (MeasureSpec.getSize(widthSpec) > max) {
                    widthSpec = MeasureSpec.makeMeasureSpec(max, MeasureSpec.EXACTLY);
                }
                super.onMeasure(widthSpec, heightSpec);
            }
        };
        col.setOrientation(LinearLayout.VERTICAL);
        return col;
    }

    /** Pressed: opacity 0.6; disabled: 0.35. */
    static StateListAnimator pressFade() {
        StateListAnimator s = new StateListAnimator();
        s.addState(new int[] {-android.R.attr.state_enabled}, ObjectAnimator.ofFloat(null, "alpha", 0.35f).setDuration(0));
        s.addState(new int[] {android.R.attr.state_pressed}, ObjectAnimator.ofFloat(null, "alpha", 0.6f).setDuration(60));
        s.addState(new int[] {}, ObjectAnimator.ofFloat(null, "alpha", 1f).setDuration(120));
        return s;
    }

    /** Graphite canvas with a square grid; the grid is only ever behind the modules. */
    private static final class GridDrawable extends Drawable {
        private final Paint line = new Paint();
        private final int step;

        GridDrawable(int step) {
            this.step = Math.max(8, step);
            line.setColor(GRID);
            line.setStrokeWidth(1f);
        }

        @Override
        public void draw(Canvas canvas) {
            Rect b = getBounds();
            canvas.drawColor(CANVAS);
            for (int x = b.left + step; x < b.right; x += step) canvas.drawLine(x + .5f, b.top, x + .5f, b.bottom, line);
            for (int y = b.top + step; y < b.bottom; y += step) canvas.drawLine(b.left, y + .5f, b.right, y + .5f, line);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter colorFilter) {}
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }
}
