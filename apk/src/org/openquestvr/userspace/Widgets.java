// SPDX-License-Identifier: GPL-3.0-or-later
//
// The views the tabs are made of: headings, notes, buttons, rows, the options kept in the preferences, and the
// confirmation of an action that cannot be taken back.
package org.openquestvr.userspace;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

final class Widgets {
    private final MainActivity activity;
    private final Context app;
    private final SharedPreferences prefs;

    Widgets(MainActivity activity) {
        this.activity = activity;
        app = activity.getApplicationContext();
        prefs = Settings.prefs(activity);
    }

    int dp(int v) {
        return (int) (v * activity.getResources().getDisplayMetrics().density + 0.5f);
    }

    ScrollView scroll(View v) {
        ScrollView s = new ScrollView(activity);
        s.addView(v);
        return s;
    }

    LinearLayout column() {
        LinearLayout c = new LinearLayout(activity);
        c.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        c.setPadding(pad, dp(8), pad, pad);
        return c;
    }

    LinearLayout row() {
        LinearLayout r = new LinearLayout(activity);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setBaselineAligned(false);
        return r;
    }

    TextView text(String text) {
        TextView t = new TextView(activity);
        t.setText(text);
        return t;
    }

    TextView heading(String text) {
        TextView t = text(text);
        t.setTextSize(18);
        t.setPadding(0, dp(12), 0, dp(2));
        return t;
    }

    TextView note(String text) {
        TextView t = text(text);
        t.setTextSize(13);
        t.setAlpha(0.75f);
        return t;
    }

    // One line of typed text without suggestions.
    EditText field(String hint) {
        return field(hint, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
    }

    EditText password(String hint) {
        return field(hint, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
    }

    EditText field(String hint, int type) {
        EditText e = new EditText(activity);
        e.setInputType(type);
        e.setHint(hint);
        return e;
    }

    Button plain(String label, View.OnClickListener l) {
        Button b = new Button(activity);
        b.setText(label);
        b.setOnClickListener(l);
        return styled(b);
    }

    // A button that runs its job off the UI thread, one run at a time.
    Button button(final String label, final Runnable job) {
        final Button b = styled(new Button(activity));
        b.setText(label);
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                b.setEnabled(false);
                Screen.background(app, label, new Runnable() {
                    @Override
                    public void run() {
                        try {
                            job.run();
                        } finally {
                            Screen.post(new Screen.Work() {
                                @Override
                                public void run(MainActivity a) {
                                    b.setEnabled(true);
                                }
                            });
                        }
                    }
                });
            }
        });
        return b;
    }

    // Normal case (the default all-caps nearly doubles a label's width on the headset's narrow panel), one line, less
    // side padding.
    Button styled(Button b) {
        b.setAllCaps(false);
        b.setSingleLine(true);
        b.setEllipsize(TextUtils.TruncateAt.END);
        b.setPadding(dp(8), b.getPaddingTop(), dp(8), b.getPaddingBottom());
        return b;
    }

    // An equal share of a row's width.
    static LinearLayout.LayoutParams share() {
        return new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
    }

    static LinearLayout.LayoutParams wide() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    static LinearLayout shared(LinearLayout r) {
        for (int i = 0; i < r.getChildCount(); i++) {
            r.getChildAt(i).setLayoutParams(share());
        }
        return r;
    }

    // An on|off option, kept under its key.
    Switch option(final String key, String label) {
        Switch s = new Switch(activity);
        s.setText(label);
        s.setChecked(prefs.getBoolean(key, SettingsStore.defaultOn(key)));
        s.setPadding(0, dp(6), 0, dp(6));
        s.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton b, boolean on) {
                prefs.edit().putBoolean(key, on).apply();
                Screen.say(app, "option " + key + " = " + (on ? "on" : "off"));
            }
        });
        return s;
    }

    // One of a few values, kept as key = value; cur: the value now.
    View choice(final String key, String title, final String[] values, String[] labels, String cur) {
        LinearLayout r = row();
        TextView t = text(title);
        t.setPadding(0, 0, dp(12), 0);
        r.addView(t);
        RadioGroup g = new RadioGroup(activity);
        g.setOrientation(RadioGroup.HORIZONTAL);
        for (int i = 0; i < values.length; i++) {
            final String v = values[i];
            RadioButton b = new RadioButton(activity);
            b.setText(labels[i]);
            b.setId(View.generateViewId());
            g.addView(b);
            if (v.equals(cur)) {
                b.setChecked(true);
            }
            b.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                @Override
                public void onCheckedChanged(CompoundButton bt, boolean on) {
                    if (on) {
                        prefs.edit().putString(key, v).apply();
                        Screen.say(app, "option " + key + " = " + v);
                    }
                }
            });
        }
        r.addView(g);
        r.setPadding(0, dp(6), 0, dp(6));
        r.setGravity(Gravity.CENTER_VERTICAL);
        return r;
    }

    // Asks before DO, which runs on the UI thread. The button ignores touches that pass through another app's window
    // drawn over this one.
    void confirm(String title, String message, String button, final Runnable action) {
        if (activity.isFinishing()) {
            return;
        }
        AlertDialog d = new AlertDialog.Builder(activity).setTitle(title).setMessage(message)
                .setPositiveButton(button, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        action.run();
                    }
                })
                .setNegativeButton("Cancel", null).create();
        activity.show(d);
        d.getButton(AlertDialog.BUTTON_POSITIVE).setFilterTouchesWhenObscured(true);
    }
}
