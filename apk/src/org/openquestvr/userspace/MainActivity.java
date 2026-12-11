// SPDX-License-Identifier: GPL-3.0-or-later
//
// The open-quest-vr panel, in tabs (Launch, Linux, Network, Streaming, Reports) over a shared live status: options
// (among them the USB debug shell on Linux and carrying this headset's firmware and calibration to Linux), the root
// password, the Wi-Fi network (typed, or one of Android's saved networks: WifiSaved), the optics file and SSH (the
// user's public key, the headset's host key, extra source subnets) for Linux, a live status area (also kept in the
// app's log for the report), the Android version check against the pre-approved list shipped in the APK, the root
// request through Magisk's su, the Launch (Launcher, with the root script assets/oqvr/bin/launch.sh), the clean-up and
// report after the return (AfterReturn, BootReceiver), the firmware and calibration scan (Collect), the report's
// download and the read-write volume for Linux (Volume: create with a size at 25 % battery or more, check, delete).
//
// Root: without a grant, a prompt panel stands in front of every tab but Reports until root is granted or put off.
// The app only asks Magisk's su for a grant (Magisk shows its own prompt). It never installs or changes Magisk
// and never touches the boot image; how Magisk got onto the headset is the owner's business.
// The only permission is RECEIVE_BOOT_COMPLETED: the app cannot use the network, so nothing is ever uploaded.
package org.openquestvr.userspace;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.AssetFileDescriptor;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PersistableBundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;

import org.json.JSONObject;

public class MainActivity extends Activity {
    static final String PREFS = "options";
    static final String OPT_LOBBY = "lobby_autostart";
    static final String OPT_WIFI_OFF = "wifi_off_before_launch";
    static final String OPT_REPORT = AfterReturn.OPT_REPORT;
    static final String OPT_USB_SHELL = "usb_debug_shell";
    static final String OPT_FILES = "carry_firmware_calibration";
    static final String OPT_LOBBY_CTRL = "lobby_controllers";
    static final String OPT_LOBBY_6DOF = "lobby_6dof";
    static final String OPT_AUDIO = "audio";
    static final String OPT_MIC = "mic";
    static final String OPT_HAPTICS = "haptics";
    static final String OPT_PROXIMITY = "proximity";

    private TextView status;
    private ScrollView statusScroll;
    private Button rootButton;
    private EditText pwField;
    private Button pwButton;
    private Handler ui;
    private Button launchButton;
    private EditText ssidField;
    private EditText wpaField;
    private EditText fromField;
    private EditText pcField;
    private EditText volumeSize;
    private TextView volumeState;
    private TextView lastReturn;
    private TextView volumeBattery;
    private static final int PICK_OPTICS = 1;
    private static final int PICK_KEY = 2;
    private static final int OPTICS_MAX = 65536;

    static final String PREF_ROOT_OK = "root_granted";
    static final String[] TABS = {"Launch", "Linux", "Network", "Streaming", "Reports"};
    static final int TAB_REPORTS = 4;

    private final Button[] tabButtons = new Button[TABS.length];
    private final View[] tabPages = new View[TABS.length];
    private View rootPanel;
    private Button rootBig;
    private int tab;
    private boolean rooted;
    private boolean rootLater;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ui = new Handler(Looper.getMainLooper());
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        int pad = dp(16);

        // The tabs on top, the selected tab's page (or the root prompt) in the middle, the live status below.
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setBaselineAligned(false);
        bar.setPadding(pad, dp(8), pad, 0);
        for (int i = 0; i < TABS.length; i++) {
            final int which = i;
            Button b = new Button(this);
            b.setText(TABS[i]);
            styled(b);
            b.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    showTab(which);
                }
            });
            tabButtons[i] = b;
            bar.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        }
        page.addView(bar);

        FrameLayout content = new FrameLayout(this);
        tabPages[0] = scroll(launchTab(prefs));
        tabPages[1] = scroll(linuxTab(prefs));
        tabPages[2] = scroll(networkTab());
        tabPages[3] = scroll(streamingTab());
        tabPages[TAB_REPORTS] = scroll(reportsTab(prefs));
        for (View v : tabPages) {
            content.addView(v);
        }
        rootPanel = scroll(rootPrompt());
        content.addView(rootPanel);
        page.addView(content, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView statusTitle = new TextView(this);
        statusTitle.setText("Status");
        statusTitle.setTextSize(16);
        statusTitle.setPadding(pad, dp(4), pad, 0);
        page.addView(statusTitle);
        status = new TextView(this);
        status.setTypeface(Typeface.MONOSPACE);
        status.setTextIsSelectable(true);
        status.setPadding(pad, 0, pad, pad);
        statusScroll = new ScrollView(this);
        statusScroll.addView(status);
        page.addView(statusScroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 0.7f));

        setContentView(page);
        showTab(0);
        checkHeadset();
        // Root first: a grant remembered from before is checked again at once (Magisk asks only if it forgot it);
        // otherwise the prompt panel stands in front of every tab but Reports until root is granted.
        if (prefs.getBoolean(PREF_ROOT_OK, false)) {
            askRoot();
        } else {
            say("root: not asked yet (press \"Ask Magisk for root\")");
        }
        if (RootPassword.isSet(userDir())) {
            say("root password: set (only its hash is stored)");
        } else {
            say("root password: none yet, generating one");
            setPassword("");
        }
        say("Wi-Fi for Linux: " + (WifiCredential.isSet(userDir()) ? "saved" : "none"));
        say("optics: " + (new File(userDir(), "optics.json").isFile() ? "your file" : "made at launch from this headset's calibration"));
        saySsh();
        say("streaming pairing key: " + (pairingKeySet() ? "kept (a PC you paired knows this headset)"
                : "none yet (made at the first launch)"));
        sayPc(oneLine(readSmall(new File(userDir(), PcAddress.FILE))));
        if (prefs.getBoolean(Launcher.PREF_PENDING, false)) {
            say("a launch was armed before: its clean-up and report run now");
            background(new Runnable() {
                @Override
                public void run() {
                    AfterReturn.ifPending(MainActivity.this, sayer());
                    final SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
                    ui.post(new Runnable() {
                        @Override
                        public void run() {
                            showLastReturn(p);
                        }
                    });
                }
            });
        }
        File last = AfterReturn.latest(this);
        say("last report: " + (last == null ? "none" : last.getName() + " (\"Download report\" saves a copy)"));
    }

    // The last session's end on the Launch tab (UI thread).
    private void showLastReturn(SharedPreferences prefs) {
        String why = prefs.getString(AfterReturn.PREF_LAST_RETURN, null);
        lastReturn.setText("Last Linux session: " + (why == null ? "none read yet" : "ended: " + why));
    }

    // The selected tab's page, or the root prompt while root is missing (never in front of Reports).
    private void showTab(int which) {
        tab = which;
        boolean prompt = !rooted && !rootLater && which != TAB_REPORTS;
        for (int i = 0; i < TABS.length; i++) {
            tabPages[i].setVisibility(i == which && !prompt ? View.VISIBLE : View.GONE);
            tabButtons[i].setAlpha(i == which ? 1f : 0.55f);
            tabButtons[i].setTypeface(null, i == which ? Typeface.BOLD : Typeface.NORMAL);
        }
        rootPanel.setVisibility(prompt ? View.VISIBLE : View.GONE);
    }

    private ScrollView scroll(View v) {
        ScrollView s = new ScrollView(this);
        s.addView(v);
        return s;
    }

    private LinearLayout column() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(16);
        c.setPadding(pad, dp(8), pad, pad);
        return c;
    }

    private LinearLayout row() {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setBaselineAligned(false);
        return r;
    }

    private TextView heading(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(18);
        t.setPadding(0, dp(12), 0, dp(2));
        return t;
    }

    private TextView note(String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(13);
        t.setAlpha(0.75f);
        return t;
    }

    private Button plain(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setOnClickListener(l);
        return styled(b);
    }

    // Normal case (the default all-caps nearly doubles a label's width on the headset's narrow panel), one line,
    // less side padding.
    private Button styled(Button b) {
        b.setAllCaps(false);
        b.setSingleLine(true);
        b.setEllipsize(android.text.TextUtils.TruncateAt.END);
        b.setPadding(dp(8), b.getPaddingTop(), dp(8), b.getPaddingBottom());
        return b;
    }

    // Equal widths for the buttons of one row.
    private static LinearLayout.LayoutParams share() {
        return new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
    }

    private static LinearLayout shared(LinearLayout r) {
        for (int i = 0; i < r.getChildCount(); i++) {
            r.getChildAt(i).setLayoutParams(share());
        }
        return r;
    }

    private View rootPrompt() {
        LinearLayout c = column();
        c.setGravity(Gravity.CENTER_HORIZONTAL);
        c.setPadding(dp(32), dp(32), dp(32), dp(32));
        TextView t = new TextView(this);
        t.setText("Root needed");
        t.setTextSize(30);
        t.setGravity(Gravity.CENTER);
        c.addView(t);
        TextView m = new TextView(this);
        m.setText("Most of this app needs root from Magisk. Press the button, then allow this app in Magisk's prompt.");
        m.setTextSize(18);
        m.setGravity(Gravity.CENTER);
        m.setPadding(0, dp(12), 0, dp(24));
        c.addView(m);
        rootBig = plain("Ask Magisk for root", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                askRoot();
            }
        });
        rootBig.setTextSize(24);
        rootBig.setMinHeight(dp(96));
        c.addView(rootBig, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        TextView n = note("No Magisk? Setting it up is up to you; this app never installs it.");
        n.setGravity(Gravity.CENTER);
        n.setPadding(0, dp(16), 0, dp(8));
        c.addView(n);
        c.addView(plain("Not now", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                rootLater = true;
                showTab(tab);
            }
        }));
        return c;
    }

    private View launchTab(SharedPreferences prefs) {
        LinearLayout c = column();
        TextView title = new TextView(this);
        title.setText("open-quest-vr");
        title.setTextSize(24);
        c.addView(title);
        c.addView(note("Experimental developer build. Linux runs from RAM; hold the power key 3-6 s to return."));
        // Why the last Linux session ended (AfterReturn, after each return).
        lastReturn = new TextView(this);
        lastReturn.setTextSize(16);
        lastReturn.setPadding(0, dp(8), 0, 0);
        lastReturn.setTextIsSelectable(true);
        showLastReturn(prefs);
        c.addView(lastReturn);

        LinearLayout buttons = row();
        buttons.setPadding(0, dp(12), 0, dp(12));
        launchButton = styled(new Button(this));
        final boolean canLaunch = Launcher.available(this);
        launchButton.setText(canLaunch ? "Launch" : "Launch (no boot files in this build)");
        launchButton.setEnabled(canLaunch);
        launchButton.setTextSize(20);
        // A touch through an overlay drawn over the app (another app's window) never launches.
        launchButton.setFilterTouchesWhenObscured(true);
        launchButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmLaunch();
            }
        });
        c.addView(launchButton, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        rootButton = plain("Ask Magisk for root", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                askRoot();
            }
        });
        buttons.addView(rootButton, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        buttons.addView(button("Remove staged files", new Runnable() {
            @Override
            public void run() {
                if (launcher().cleanup(getSharedPreferences(PREFS, MODE_PRIVATE)
                        .getBoolean(AfterReturn.OPT_WIFI_RESTORE, true))) {
                    say("staged files: removed");
                }
            }
        }));
        c.addView(shared(buttons));

        c.addView(heading("Android Wi-Fi"));
        c.addView(option(prefs, OPT_WIFI_OFF, "Off before the launch", true));
        c.addView(option(prefs, AfterReturn.OPT_WIFI_RESTORE, "Back on after the return", true));
        return c;
    }

    private View linuxTab(SharedPreferences prefs) {
        LinearLayout c = column();
        c.addView(heading("Lobby"));
        c.addView(option(prefs, OPT_LOBBY, "Start the lobby after boot", true));
        c.addView(option(prefs, OPT_LOBBY_CTRL, "Controllers in the lobby", true));
        c.addView(option(prefs, OPT_LOBBY_6DOF, "6DoF tracking (needs the firmware and calibration)", true));

        c.addView(heading("Sound and sensors"));
        c.addView(soundChoice(prefs));
        c.addView(option(prefs, OPT_MIC, "Microphone", true));
        c.addView(option(prefs, OPT_HAPTICS, "Controller vibration", true));
        c.addView(option(prefs, OPT_PROXIMITY, "Proximity sleep (screen off when taken off)", true));

        c.addView(heading("Headset"));
        c.addView(option(prefs, OPT_FILES, "Give Linux this headset's firmware and calibration", true));
        c.addView(option(prefs, OPT_USB_SHELL, "USB debug shell (root shell over the cable)", false));

        c.addView(volumeSection(prefs));

        c.addView(heading("Root password (user root)"));
        LinearLayout pwRow = row();
        pwField = new EditText(this);
        pwField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        pwField.setHint("empty: a random 12-digit one");
        pwRow.addView(pwField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        pwButton = plain("Set root password", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setPassword(pwField.getText().toString());
            }
        });
        pwRow.addView(pwButton);
        c.addView(pwRow);

        c.addView(heading("Optics"));
        LinearLayout opticsRow = row();
        opticsRow.addView(plain("Load optics file", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pickOptics();
            }
        }));
        opticsRow.addView(plain("Use the headset's own", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(userDir(), "optics.json").delete();
                say("optics: made at launch from this headset's calibration");
            }
        }));
        c.addView(shared(opticsRow));
        return c;
    }

    // The read-write volume: one fixed-size file in Android's storage that Linux uses as its writable disk (create
    // with a size, check, delete; Check without a volume probes its place), its last result, the battery level and
    // whether the launch gives it to Linux.
    private View volumeSection(SharedPreferences prefs) {
        LinearLayout c = column();
        c.addView(heading("Read-write volume"));
        c.addView(note("Linux's writable storage: one file in Android's storage, made once with the size below. "
                + "Creating it writes the whole size to the headset's storage (battery " + Volume.MIN_BATTERY
                + " % or more). Deleting it removes everything Linux kept there."));
        volumeState = new TextView(this);
        volumeState.setText("Volume: " + prefs.getString(Volume.PREF_STATE, "not checked yet"));
        c.addView(volumeState);
        volumeBattery = new TextView(this);
        c.addView(volumeBattery);
        showBattery();
        LinearLayout r1 = row();
        volumeSize = new EditText(this);
        volumeSize.setInputType(InputType.TYPE_CLASS_NUMBER);
        volumeSize.setText(Integer.toString(Volume.DEFAULT_GIB));
        volumeSize.setHint("GiB, " + Volume.MIN_GIB + " to " + Volume.MAX_GIB);
        r1.addView(volumeSize, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        r1.addView(plain("Create (GiB)", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmVolumeCreate();
            }
        }));
        c.addView(r1);
        LinearLayout r2 = row();
        r2.addView(button("Check", new Runnable() {
            @Override
            public void run() {
                // Without a volume: whether its place would take one (read only)
                if ("no volume".equals(volumeJob("check").stop)) {
                    volumeJob("probe");
                }
            }
        }));
        r2.addView(plain("Delete", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmVolumeDelete();
            }
        }));
        c.addView(shared(r2));
        c.addView(option(prefs, Volume.OPT_FOR_LINUX, "Give Linux the read-write volume", false));
        return c;
    }

    // The battery level in percent from the system's sticky battery broadcast (no permission), -1 if unknown.
    private int batteryPercent() {
        Intent b = registerReceiver(null, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b == null) {
            return -1;
        }
        int level = b.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
        int scale = b.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, -1);
        return level < 0 || scale <= 0 ? -1 : level * 100 / scale;
    }

    private void showBattery() {
        final int pct = batteryPercent();
        ui.post(new Runnable() {
            @Override
            public void run() {
                volumeBattery.setText("Battery: " + (pct < 0 ? "unknown" : pct + " %")
                        + (Volume.batteryRefusal(pct) == null ? "" : " (too low to create a volume)"));
            }
        });
    }

    private void confirmVolumeCreate() {
        final String mib = Volume.sizeMib(volumeSize.getText().toString());
        if (mib == null) {
            say("volume: the size must be a whole number of GiB, " + Volume.MIN_GIB + " to " + Volume.MAX_GIB);
            return;
        }
        String refused = Volume.batteryRefusal(batteryPercent());
        showBattery();
        if (refused != null) {
            say("STOP volume: " + refused);
            return;
        }
        AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("Create a " + (Integer.parseInt(mib) / 1024) + " GiB volume?")
                .setMessage("This writes " + (Integer.parseInt(mib) / 1024) + " GiB to the headset's storage and takes "
                        + "several minutes. Keep the headset on and charged; the app stays open until it is done.")
                .setPositiveButton("Create", new android.content.DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(android.content.DialogInterface dialog, int which) {
                        background(new Runnable() {
                            @Override
                            public void run() {
                                // Checked again right before the write starts.
                                String why = Volume.batteryRefusal(batteryPercent());
                                if (why != null) {
                                    say("STOP volume: " + why);
                                    return;
                                }
                                volumeJob("create " + mib);
                            }
                        });
                    }
                })
                .setNegativeButton("Cancel", null)
                .create();
        d.show();
        d.getButton(AlertDialog.BUTTON_POSITIVE).setFilterTouchesWhenObscured(true);
    }

    private void confirmVolumeDelete() {
        AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("Delete the read-write volume?")
                .setMessage("Everything Linux kept on it is lost.")
                .setPositiveButton("Delete", new android.content.DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(android.content.DialogInterface dialog, int which) {
                        background(new Runnable() {
                            @Override
                            public void run() {
                                volumeJob("delete");
                            }
                        });
                    }
                })
                .setNegativeButton("Cancel", null)
                .create();
        d.show();
        d.getButton(AlertDialog.BUTTON_POSITIVE).setFilterTouchesWhenObscured(true);
    }

    // One volume tool run (off the UI thread); its summary becomes the screen's volume line.
    private Volume.Result volumeJob(String args) {
        final String verb = args.split(" ")[0];
        Volume.Result r = launcher().volume(args);
        final String state = verb + ": " + r.summary();
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(Volume.PREF_STATE, state).apply();
        showBattery();
        ui.post(new Runnable() {
            @Override
            public void run() {
                volumeState.setText("Volume: " + state);
            }
        });
        return r;
    }

    private View networkTab() {
        LinearLayout c = column();
        c.addView(heading("Wi-Fi for Linux (WPA2 personal)"));
        LinearLayout wifiRow = row();
        ssidField = new EditText(this);
        ssidField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        ssidField.setHint("network name");
        wifiRow.addView(ssidField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        wpaField = new EditText(this);
        wpaField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        wpaField.setHint("passphrase");
        wifiRow.addView(wpaField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        LinearLayout wifiButtons = row();
        wifiButtons.addView(plain("Save", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveWifi();
            }
        }));
        wifiButtons.addView(plain("Forget", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                WifiCredential.forget(userDir());
                say("Wi-Fi for Linux: none (Linux starts without Wi-Fi)");
            }
        }));
        c.addView(wifiRow);
        c.addView(shared(wifiButtons));
        c.addView(plain("Use one of Android's saved networks", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pickSavedWifi();
            }
        }));

        c.addView(heading("SSH for Linux (root over Wi-Fi)"));
        c.addView(note("Your ssh-ed25519 .pub key; the host key to pin shows in the status."));
        LinearLayout keyRow = row();
        keyRow.addView(plain("Load public key", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_KEY, "SSH key");
            }
        }));
        keyRow.addView(plain("Remove SSH keys", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(userDir(), SshSettings.KEYS).delete();
                new File(userDir(), SshSettings.HOST).delete();
                say("SSH for Linux: no keys (Linux starts no SSH server); the next key gets a new host key");
            }
        }));
        c.addView(shared(keyRow));
        c.addView(note("Extra subnets allowed to connect (up to 4; empty: the headset's own only)."));
        LinearLayout fromRow = row();
        fromField = new EditText(this);
        fromField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        fromField.setHint("e.g. 192.168.2.0/24");
        fromField.setText(oneLine(readSmall(new File(userDir(), SshSettings.FROM))));
        fromRow.addView(fromField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        fromRow.addView(plain("Save", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveFrom(fromField.getText().toString());
            }
        }));
        c.addView(fromRow);
        return c;
    }

    private View streamingTab() {
        LinearLayout c = column();
        c.addView(heading("Streaming from a PC (WiVRn)"));
        c.addView(note("Pair once: run `wivrnctl pair` on the PC and type its PIN in the lobby."));
        c.addView(plain("Forget pairing", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                forgetPairing();
            }
        }));
        c.addView(note("PC address: the lobby lists this PC from the start (needed when the PC is on another subnet; "
                + "empty: none)."));
        LinearLayout pcRow = row();
        pcField = new EditText(this);
        pcField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        pcField.setHint("e.g. 192.168.1.20 or 192.168.1.20:9757");
        pcField.setText(oneLine(readSmall(new File(userDir(), PcAddress.FILE))));
        pcRow.addView(pcField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        pcRow.addView(plain("Save", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                savePc(pcField.getText().toString());
            }
        }));
        c.addView(pcRow);
        CheckBox pcAuto = new CheckBox(this);
        pcAuto.setText("Connect automatically");
        pcAuto.setChecked(PcAddress.autoOn(readSmall(new File(userDir(), PcAddress.AUTO_FILE))));
        pcAuto.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton b, boolean on) {
                savePcAuto(on);
            }
        });
        c.addView(pcAuto);
        return c;
    }

    // Never behind the root prompt: downloading and deleting reports need no root.
    private View reportsTab(SharedPreferences prefs) {
        LinearLayout c = column();
        c.addView(heading("Reports (kept in the app; nothing is uploaded)"));
        LinearLayout reports = row();
        reports.addView(button("Make a report", new Runnable() {
            @Override
            public void run() {
                AfterReturn.make(MainActivity.this, sayer());
            }
        }));
        reports.addView(button("Download report", new Runnable() {
            @Override
            public void run() {
                try {
                    File f = AfterReturn.download(MainActivity.this);
                    say("report: saved as " + f.getAbsolutePath() + " (copy it off with adb pull or a file manager)");
                } catch (IOException e) {
                    say("report: not saved: " + e.getMessage());
                }
            }
        }));
        reports.addView(button("Delete reports", new Runnable() {
            @Override
            public void run() {
                say("reports: " + AfterReturn.deleteAll(MainActivity.this) + " deleted");
            }
        }));
        c.addView(shared(reports));
        c.addView(option(prefs, OPT_REPORT, "Make a report after the return", true));
        c.addView(option(prefs, AfterReturn.OPT_AT_BOOT, "Clean up and report when Android starts", true));

        c.addView(heading("Firmware and calibration"));
        c.addView(button("Check firmware and calibration", new Runnable() {
            @Override
            public void run() {
                try {
                    Collect found = AfterReturn.scan(MainActivity.this, launcher());
                    say(found.lines.get(0));
                    for (String w : found.warnings) {
                        say("WARNING " + w);
                    }
                } catch (Exception e) {
                    say("scan: failed: " + e.getMessage());
                }
            }
        }));
        return c;
    }

    private Launcher.Say sayer() {
        return new Launcher.Say() {
            @Override
            public void say(String line) {
                MainActivity.this.say(line);
            }
        };
    }

    private Launcher launcher() {
        return new Launcher(this, getSharedPreferences(PREFS, MODE_PRIVATE), sayer());
    }

    // A button that runs its job off the UI thread, one run at a time.
    private Button button(String label, final Runnable job) {
        final Button b = styled(new Button(this));
        b.setText(label);
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                b.setEnabled(false);
                background(new Runnable() {
                    @Override
                    public void run() {
                        try {
                            job.run();
                        } finally {
                            ui.post(new Runnable() {
                                @Override
                                public void run() {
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

    private void background(Runnable r) {
        new Thread(r).start();
    }

    // The launch only after a confirmation in a dialog (its button also ignores touches through an overlay).
    private void confirmLaunch() {
        AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("Launch Linux now?")
                .setMessage("The display goes dark and Linux starts from RAM. Hold the power key 3-6 s to return.")
                .setPositiveButton("Launch", new android.content.DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(android.content.DialogInterface dialog, int which) {
                        launch();
                    }
                })
                .setNegativeButton("Cancel", null)
                .create();
        d.show();
        d.getButton(AlertDialog.BUTTON_POSITIVE).setFilterTouchesWhenObscured(true);
    }

    private void launch() {
        final SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        final boolean lobby = prefs.getBoolean(OPT_LOBBY, true);
        final boolean wifiOff = prefs.getBoolean(OPT_WIFI_OFF, true);
        final boolean usbShell = prefs.getBoolean(OPT_USB_SHELL, false);
        final boolean files = prefs.getBoolean(OPT_FILES, true);
        final boolean lobbyCtrl = prefs.getBoolean(OPT_LOBBY_CTRL, true);
        final boolean lobby6dof = prefs.getBoolean(OPT_LOBBY_6DOF, true);
        final String audio = Launcher.audioSetting(prefs.getString(OPT_AUDIO, "speaker"));
        final boolean mic = prefs.getBoolean(OPT_MIC, true);
        final boolean haptics = prefs.getBoolean(OPT_HAPTICS, true);
        final boolean proximity = prefs.getBoolean(OPT_PROXIMITY, true);
        final boolean volume = prefs.getBoolean(Volume.OPT_FOR_LINUX, false);
        launchButton.setEnabled(false);
        background(new Runnable() {
            @Override
            public void run() {
                launcher().launch(userDir(), lobby, wifiOff, usbShell, files, lobbyCtrl, lobby6dof, audio, mic,
                        haptics, proximity, volume);
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        launchButton.setEnabled(true);
                    }
                });
            }
        });
    }

    // The passphrase is turned into the key off the UI thread (4096 rounds) and never kept.
    private void saveWifi() {
        final String ssid = ssidField.getText().toString();
        final String pass = wpaField.getText().toString();
        String why = WifiCredential.check(ssid, pass);
        if (why != null) {
            say("Wi-Fi for Linux: not saved: " + why);
            return;
        }
        wpaField.setText("");
        background(new Runnable() {
            @Override
            public void run() {
                try {
                    WifiCredential.store(userDir(), ssid, pass);
                    say("Wi-Fi for Linux: saved");
                } catch (Exception e) {
                    say("Wi-Fi for Linux: not saved (" + e.getClass().getSimpleName() + ")");
                }
            }
        });
    }

    // One of the networks Android has saved: the names come from wifinets.sh (root, Android's own Wi-Fi store); the
    // user picks one, then only that network's passphrase is read, turned into the key off the UI thread and
    // dropped. Neither the passphrase nor the network's name goes to the status, the log or a report.
    private void pickSavedWifi() {
        background(new Runnable() {
            @Override
            public void run() {
                try {
                    String o = AfterReturn.Root.capture(launcher().script("wifinets.sh"), "list", 1 << 16);
                    final List<WifiSaved.Net> nets = WifiSaved.list(o);
                    if (nets.isEmpty()) {
                        say("Wi-Fi for Linux: no saved networks of Android this app can read (type one above)");
                        return;
                    }
                    ui.post(new Runnable() {
                        @Override
                        public void run() {
                            chooseSavedWifi(nets);
                        }
                    });
                } catch (Exception e) {
                    say("Wi-Fi for Linux: Android's saved networks not read (" + e.getClass().getSimpleName() + ")");
                }
            }
        });
    }

    private void chooseSavedWifi(final List<WifiSaved.Net> nets) {
        String[] labels = new String[nets.size()];
        for (int i = 0; i < labels.length; i++) {
            WifiSaved.Net n = nets.get(i);
            labels[i] = n.label + (n.usable() ? "" : n.kind.equals("psk") || n.kind.equals("unreadable")
                    ? " (passphrase not readable: type it above)" : " (" + n.kind + ": not supported)");
        }
        new AlertDialog.Builder(this).setTitle("Android's saved networks")
                .setItems(labels, new android.content.DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(android.content.DialogInterface d, int which) {
                        useSavedWifi(nets.get(which));
                    }
                }).setNegativeButton("Cancel", null).show();
    }

    private void useSavedWifi(final WifiSaved.Net n) {
        if (!n.usable()) {
            say("Wi-Fi for Linux: not saved (that network is " + n.kind + "; WPA2 personal networks only)");
            return;
        }
        background(new Runnable() {
            @Override
            public void run() {
                try {
                    String o = AfterReturn.Root.capture(launcher().script("wifinets.sh"), "psk " + n.index, 1 << 16);
                    String pass = WifiSaved.passphrase(o, n.index);
                    o = null;
                    if (pass == null) {
                        say("Wi-Fi for Linux: that network's passphrase could not be read; type it above");
                        return;
                    }
                    String why = WifiCredential.check(n.ssid, pass);
                    if (why != null) {
                        say("Wi-Fi for Linux: not saved: " + why);
                        return;
                    }
                    WifiCredential.store(userDir(), n.ssid, pass);
                    pass = null;
                    say("Wi-Fi for Linux: saved (one of Android's saved networks)");
                } catch (Exception e) {
                    say("Wi-Fi for Linux: not saved (" + e.getClass().getSimpleName() + ")");
                }
            }
        });
    }

    // The optics file (schema oqvr-optics-1) through Android's document picker; no storage permission needed.
    private void pickOptics() {
        pick(PICK_OPTICS, "optics");
    }

    private void pick(int request, String what) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, request);
        } catch (ActivityNotFoundException e) {
            say(what + ": this headset has no document picker");
        }
    }

    // The picked document's bytes, at most max.
    private ByteArrayOutputStream readPicked(Intent data, int max) throws IOException {
        InputStream in = getContentResolver().openInputStream(data.getData());
        if (in == null) {
            throw new IOException("cannot open it");
        }
        ByteArrayOutputStream buf = new ByteArrayOutputStream();
        byte[] b = new byte[8192];
        int n;
        try {
            while ((n = in.read(b)) > 0) {
                buf.write(b, 0, n);
                if (buf.size() > max) {
                    throw new IOException("larger than " + max + " bytes");
                }
            }
        } finally {
            in.close();
        }
        return buf;
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        if (request == PICK_KEY) {
            loadKey(data);
            return;
        }
        if (request != PICK_OPTICS) {
            return;
        }
        try {
            ByteArrayOutputStream buf = readPicked(data, OPTICS_MAX);
            JSONObject o = new JSONObject(buf.toString("UTF-8"));
            if (!"oqvr-optics-1".equals(o.optString("schema"))) {
                throw new IOException("not an optics file (schema oqvr-optics-1)");
            }
            File dir = userDir();
            if (!dir.isDirectory() && !dir.mkdirs()) {
                throw new IOException("cannot make the settings directory");
            }
            File tmp = new File(dir, "optics.json.new");
            FileOutputStream out = new FileOutputStream(tmp);
            try {
                out.write(buf.toByteArray());
            } finally {
                out.close();
            }
            if (!tmp.renameTo(new File(dir, "optics.json"))) {
                tmp.delete();
                throw new IOException("cannot store it");
            }
            say("optics: your file (" + buf.size() + " bytes)");
        } catch (Exception e) {
            say("optics: not loaded: " + e.getMessage());
        }
    }

    // The user's public key(s) -> authorized_keys, and the host key made once if there is none yet. Only public keys
    // are shown (fingerprints, and the host key's line for known_hosts), on the screen only (show: never in the app's
    // log, so never in a report); the host key's private half stays in the settings directory and goes only into the
    // launch's archive.
    private void loadKey(Intent data) {
        try {
            String keys = SshSettings.authorizedKeys(readPicked(data, 2 * SshSettings.KEYS_BYTES).toString("UTF-8"));
            SshSettings.store(userDir(), SshSettings.KEYS, keys.getBytes("US-ASCII"));
            say("SSH for Linux: " + SshSettings.keyFingerprints(keys).size() + " key(s) loaded");
            for (String f : SshSettings.keyFingerprints(keys)) {
                show("SSH for Linux: key " + f);
            }
            if (hostBlob() == null) {
                SshSettings.store(userDir(), SshSettings.HOST, SshSettings.newHostKeyFile(new SecureRandom()));
                say("SSH for Linux: made the headset's host key");
            }
            saySsh();
        } catch (Exception e) {
            say("SSH for Linux: key not loaded: " + e.getMessage());
        }
    }

    // The host key's public blob, or null if there is no valid host key.
    private byte[] hostBlob() {
        File f = new File(userDir(), SshSettings.HOST);
        if (!f.isFile() || f.length() > 4096) {
            return null;
        }
        try {
            FileInputStream in = new FileInputStream(f);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] b = new byte[4096];
            int n;
            try {
                while ((n = in.read(b)) > 0) {
                    out.write(b, 0, n);
                }
            } finally {
                in.close();
            }
            return SshSettings.hostPublicBlob(out.toByteArray());
        } catch (IOException e) {
            return null;
        }
    }

    private void saySsh() {
        boolean keys = new File(userDir(), SshSettings.KEYS).isFile();
        byte[] host = hostBlob();
        if (!keys || host == null) {
            say("SSH for Linux: off (" + (!keys ? "no public key loaded" : "no host key: load the key again") + ")");
        } else {
            say("SSH for Linux: on (the host key to pin is shown on the screen only)");
            show("  host key " + SshSettings.fingerprint(host));
            show("  known_hosts: <headset address> " + SshSettings.publicLine(host));
        }
        String from = oneLine(readSmall(new File(userDir(), SshSettings.FROM)));
        say("SSH sources: the headset's own subnet" + (from.isEmpty() ? " only" : ", " + from));
    }

    private boolean pairingKeySet() {
        return WivrnKey.privateKey(Report.bytes(new File(userDir(), WivrnKey.FILE), WivrnKey.BYTES)) != null;
    }

    // A new pairing key in place of the old one (never shown or logged): every PC server pairs this headset anew.
    private void forgetPairing() {
        try {
            SshSettings.store(userDir(), WivrnKey.FILE, WivrnKey.newKeyFile(new SecureRandom()));
            say("streaming pairing key: new; pair again with a PIN (on the PC, `wivrnctl unpair` drops the old one)");
        } catch (IOException e) {
            say("streaming pairing key: not changed (" + e.getMessage() + ")");
        }
    }

    private void saveFrom(String text) {
        try {
            String f = SshSettings.fromText(text);
            if (f.isEmpty()) {
                new File(userDir(), SshSettings.FROM).delete();
            } else {
                SshSettings.store(userDir(), SshSettings.FROM, f.getBytes("US-ASCII"));
            }
            fromField.setText(oneLine(f));
            say("SSH sources: the headset's own subnet" + (f.isEmpty() ? " only" : ", " + oneLine(f)));
        } catch (IllegalArgumentException e) {
            say("SSH sources: not saved: " + e.getMessage());
        } catch (IOException e) {
            say("SSH sources: not saved (" + e.getMessage() + ")");
        }
    }

    private void savePc(String text) {
        try {
            String f = PcAddress.text(text);
            if (f.isEmpty()) {
                new File(userDir(), PcAddress.FILE).delete();
            } else {
                SshSettings.store(userDir(), PcAddress.FILE, f.getBytes("US-ASCII"));
            }
            pcField.setText(oneLine(f));
            sayPc(oneLine(f));
        } catch (IllegalArgumentException e) {
            say("PC address: not saved (not HOST or HOST:PORT)");
            show("  " + e.getMessage());
        } catch (IOException e) {
            say("PC address: not saved (" + e.getMessage() + ")");
        }
    }

    private void savePcAuto(boolean on) {
        try {
            SshSettings.store(userDir(), PcAddress.AUTO_FILE, PcAddress.autoText(on).getBytes("US-ASCII"));
            say("PC address: connect automatically " + (on ? "on" : "off"));
        } catch (IOException e) {
            say("PC address: connect automatically not saved (" + e.getMessage() + ")");
        }
    }

    // The address itself on the screen only (a host name could name the user; the app's log goes into reports).
    private void sayPc(String pc) {
        say("PC address: " + (pc.isEmpty() ? "none (the lobby finds a PC on its own subnet)"
                : "set (listed in the lobby from the start; connect automatically "
                + (PcAddress.autoOn(readSmall(new File(userDir(), PcAddress.AUTO_FILE))) ? "on" : "off") + ")"));
        if (!pc.isEmpty()) {
            show("  PC address " + pc);
        }
    }

    private static String oneLine(String s) {
        return s.trim().replace('\n', ' ');
    }

    // A small settings file's text, or "" if it is missing or unreadable.
    private static String readSmall(File f) {
        if (!f.isFile() || f.length() > 4096) {
            return "";
        }
        try {
            return readAll(new FileInputStream(f));
        } catch (IOException e) {
            return "";
        }
    }

    // The files the launch hands to Linux as its user settings.
    private File userDir() {
        return new File(getFilesDir(), "oqvr-user");
    }

    // An empty entry makes a random 12-digit password, shown once. Only the hash is kept; the plain password is never
    // written, logged or put in the status area. Hashing takes a moment (100000 rounds), so it runs off the UI thread.
    private void setPassword(String entered) {
        final boolean generated = entered.isEmpty();
        final SecureRandom rng = new SecureRandom();
        final String pw = generated ? RootPassword.generate(rng) : entered;
        String why = RootPassword.check(pw);
        if (why != null) {
            say("root password: not set: " + why);
            return;
        }
        pwField.setText("");
        pwButton.setEnabled(false);
        new Thread(new Runnable() {
            @Override
            public void run() {
                String result;
                boolean ok = false;
                try {
                    RootPassword.store(userDir(), RootPassword.hash(pw, rng));
                    ok = true;
                    result = "root password: set" + (generated ? " (generated; shown once)" : "")
                            + "; only its hash is stored";
                } catch (Exception e) {
                    result = "root password: not stored (" + e.getMessage() + "); the previous one, if any, stays";
                }
                say(result);
                final boolean show = ok && generated;
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        pwButton.setEnabled(true);
                        if (show) {
                            showOnce(pw);
                        }
                    }
                });
            }
        }).start();
    }

    // The generated password in a dialog kept out of screenshots and casting, with a Copy button: the copy is marked
    // sensitive (clipboard previews hide it) and cleared after CLIP_CLEAR_MS unless something else was copied since.
    private void showOnce(final String pw) {
        final AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("Root password for Linux")
                .setMessage(pw + "\n\nShown only now: write it down or copy it.")
                .setPositiveButton("Done", null)
                .setNeutralButton("Copy", null)
                .setCancelable(false)
                .create();
        d.getWindow().setFlags(WindowManager.LayoutParams.FLAG_SECURE, WindowManager.LayoutParams.FLAG_SECURE);
        d.show();
        d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                final ClipboardManager cb = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                ClipData clip = ClipData.newPlainText("root password", pw);
                markSensitive(clip.getDescription());
                cb.setPrimaryClip(clip);
                say("root password: copied to the clipboard (cleared in " + CLIP_CLEAR_MS / 1000 + " s)");
                ui.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        clearClip(cb, pw);
                    }
                }, CLIP_CLEAR_MS);
            }
        });
    }

    static final long CLIP_CLEAR_MS = 60000;
    // ClipDescription.EXTRA_IS_SENSITIVE (API 33; older Android ignores it). setExtras is API 24, after the
    // android.jar this builds against, so it is called by name.
    static final String EXTRA_IS_SENSITIVE = "android.content.extra.IS_SENSITIVE";

    static void markSensitive(ClipDescription d) {
        try {
            PersistableBundle b = new PersistableBundle();
            b.putBoolean(EXTRA_IS_SENSITIVE, true);
            ClipDescription.class.getMethod("setExtras", PersistableBundle.class).invoke(d, b);
        } catch (Exception e) {
            // an Android without extras: the copy still works, unmarked
        }
    }

    // The password off the clipboard, unless the clipboard now holds something else (or cannot be read: then cleared).
    private static void clearClip(ClipboardManager cb, String pw) {
        try {
            ClipData now = cb.getPrimaryClip();
            if (now != null && now.getItemCount() > 0) {
                CharSequence t = now.getItemAt(0).getText();
                if (t != null && !pw.contentEquals(t)) {
                    return;
                }
            }
            try {
                ClipboardManager.class.getMethod("clearPrimaryClip").invoke(cb);
            } catch (Exception e) {
                cb.setPrimaryClip(ClipData.newPlainText("", ""));
            }
        } catch (RuntimeException e) {
            // best effort
        }
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }

    // The sound on Linux: Speaker (the default), Headphones or Off, kept as audio = speaker|headphone|off.
    private View soundChoice(final SharedPreferences prefs) {
        final String[] values = {"speaker", "headphone", "off"};
        String[] labels = {"Speaker", "Headphones", "Off"};
        LinearLayout r = row();
        TextView t = new TextView(this);
        t.setText("Sound");
        t.setPadding(0, 0, dp(12), 0);
        r.addView(t);
        RadioGroup g = new RadioGroup(this);
        g.setOrientation(RadioGroup.HORIZONTAL);
        String cur = Launcher.audioSetting(prefs.getString(OPT_AUDIO, "speaker"));
        for (int i = 0; i < values.length; i++) {
            final String v = values[i];
            RadioButton b = new RadioButton(this);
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
                        prefs.edit().putString(OPT_AUDIO, v).apply();
                        say("option " + OPT_AUDIO + " = " + v);
                    }
                }
            });
        }
        r.addView(g);
        r.setPadding(0, dp(6), 0, dp(6));
        r.setGravity(Gravity.CENTER_VERTICAL);
        return r;
    }

    private Switch option(final SharedPreferences prefs, final String key, String label, boolean dflt) {
        Switch s = new Switch(this);
        s.setText(label);
        s.setChecked(prefs.getBoolean(key, dflt));
        s.setPadding(0, dp(6), 0, dp(6));
        s.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton b, boolean on) {
                prefs.edit().putBoolean(key, on).apply();
                say("option " + key + " = " + (on ? "on" : "off"));
            }
        });
        return s;
    }

    // One line in the live status area and the app's log, from any thread.
    void say(final String line) {
        AppLog.line(getFilesDir(), line);
        show(line);
    }

    // One line in the live status area only (never in the app's log, so never in a report), from any thread.
    void show(final String line) {
        final String stamp = new SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(new Date());
        ui.post(new Runnable() {
            @Override
            public void run() {
                status.append(stamp + "  " + line + "\n");
                statusScroll.post(new Runnable() {
                    @Override
                    public void run() {
                        statusScroll.fullScroll(View.FOCUS_DOWN);
                    }
                });
            }
        });
    }

    private static String readAll(InputStream in) throws IOException {
        try {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
            }
            return out.toString("UTF-8");
        } finally {
            in.close();
        }
    }

    private static String sha256(String s) {
        try {
            byte[] d = MessageDigest.getInstance("SHA-256").digest(s.getBytes("UTF-8"));
            StringBuilder b = new StringBuilder();
            for (byte x : d) {
                b.append(String.format(Locale.ROOT, "%02x", x & 0xff));
            }
            return b.toString();
        } catch (Exception e) {
            return "";
        }
    }

    // The Quest OS build against the APK's lists (Versions): tested, unverified or not supported yet, and whether the
    // APK carries a loader for this kernel. Never blocks: the launch's own checks and the loader's self-check decide.
    private void checkHeadset() {
        String kernel = System.getProperty("os.version", "");
        String procVersion = null;
        try {
            procVersion = readAll(new FileInputStream("/proc/version"));
        } catch (IOException e) {
            procVersion = null;
        }
        String procSha = procVersion == null ? "" : sha256(procVersion);
        say("app " + versionName() + ", Android " + Build.VERSION.RELEASE + " (SDK " + Build.VERSION.SDK_INT + ")");
        say("build " + Build.FINGERPRINT);
        say("kernel " + kernel + (procVersion == null ? " (/proc/version not readable)" : ""));
        String json;
        try {
            json = readAll(getAssets().open("oqvr/versions.json"));
        } catch (IOException e) {
            json = "";
        }
        say(Versions.check(json, Build.FINGERPRINT, Build.VERSION.INCREMENTAL, kernel, procSha));
        String map;
        try {
            map = readAll(getAssets().open(Launcher.LOADER_MAP));
        } catch (IOException e) {
            map = "";
        }
        say(Versions.loader(map, kernel, procSha));
        try {
            AssetFileDescriptor fd = getAssets().openFd("qkx/rootfs.sqfs");
            say("release image: " + fd.getLength() + " bytes in this APK");
            fd.close();
        } catch (IOException e) {
            say("release image: not in this APK");
        }
    }

    private String versionName() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    // Root through Magisk: run `su -c id`; Magisk shows its grant prompt the first time and remembers the answer.
    private void askRoot() {
        rootButton.setEnabled(false);
        rootBig.setEnabled(false);
        say("root: asking su (Magisk shows its prompt the first time)");
        new Thread(new Runnable() {
            @Override
            public void run() {
                String result;
                boolean ok = false;
                try {
                    Process p = Runtime.getRuntime().exec(new String[] {"su", "-c", "id"});
                    p.getOutputStream().close();
                    String out = readAll(p.getInputStream()).trim();
                    readAll(p.getErrorStream());
                    int rc = p.waitFor();
                    if (rc == 0 && out.startsWith("uid=0")) {
                        result = "root: granted (" + out.split(" ")[0] + ")";
                        ok = true;
                    } else {
                        result = "root: refused or failed (su exit " + rc + "): root through Magisk is required to launch; "
                                + "allow this app in Magisk and try again";
                    }
                } catch (IOException e) {
                    result = "root: no su on this headset: root through Magisk is required to launch. Setting up Magisk "
                            + "is up to you (this app never installs Magisk or changes the boot image)";
                } catch (InterruptedException e) {
                    result = "root: interrupted";
                }
                say(result);
                final boolean granted = ok;
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        rootButton.setEnabled(true);
                        rootBig.setEnabled(true);
                        rooted = granted;
                        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(PREF_ROOT_OK, granted).apply();
                        showTab(tab);
                    }
                });
            }
        }).start();
    }
}
