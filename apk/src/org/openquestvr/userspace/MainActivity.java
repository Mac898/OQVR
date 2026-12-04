// SPDX-License-Identifier: GPL-3.0-or-later
//
// The open-quest-vr panel: options (among them the USB debug shell on Linux and carrying this headset's firmware and
// calibration to Linux), the root password, the Wi-Fi network (typed, or one of Android's saved networks: WifiSaved),
// the optics file and SSH (the user's public key, the headset's host key, extra source subnets) for Linux, a live status
// area (also kept in the app's log for the report), the Android version check against the pre-approved list shipped
// in the APK, the root request through Magisk's su, the Launch (Launcher, with the root script
// assets/oqvr/bin/launch.sh), the clean-up and report after the return (AfterReturn, BootReceiver), the firmware and
// calibration scan (Collect) and the report's download.
//
// Root: the app only asks Magisk's su for a grant (Magisk shows its own prompt). It never installs or changes Magisk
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
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;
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
    private static final int PICK_OPTICS = 1;
    private static final int PICK_KEY = 2;
    private static final int OPTICS_MAX = 65536;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ui = new Handler(Looper.getMainLooper());
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        int pad = dp(16);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("open-quest-vr");
        title.setTextSize(24);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("Developer build, experimental. Starts Linux on this headset from Android, with root from "
                + "Magisk. Linux runs from RAM; hold the power key 3-6 s to return to Android. The launch stages its "
                + "files in Android's /data/local/tmp and removes them after the return; no partition is written.");
        sub.setPadding(0, dp(4), 0, dp(12));
        root.addView(sub);

        root.addView(option(prefs, OPT_LOBBY, "Start the lobby after Linux boots", true));
        root.addView(option(prefs, OPT_LOBBY_CTRL,
                "Controllers in the lobby (point at a PC server, the keyboard and the pairing PIN; off: none)", true));
        root.addView(option(prefs, OPT_LOBBY_6DOF,
                "6DoF tracking in the lobby (head and controllers, from this headset's own calibration: needs the "
                        + "firmware and calibration option below; off, or no calibration: 3DoF)", true));
        root.addView(option(prefs, OPT_WIFI_OFF, "Turn Android Wi-Fi off before the launch", true));
        root.addView(option(prefs, AfterReturn.OPT_WIFI_RESTORE,
                "Turn Android Wi-Fi back on after the return (if the launch turned it off)", true));
        root.addView(option(prefs, OPT_REPORT,
                "Make a report after the return (kept in the app; you download it; nothing is uploaded)", true));
        root.addView(option(prefs, AfterReturn.OPT_AT_BOOT,
                "Do the clean-up and report when Android starts (off: when this app opens)", true));
        root.addView(option(prefs, OPT_FILES,
                "Give Linux this headset's own firmware and calibration (copied from Android at each launch; only "
                        + "files matching the build's list are used)", true));
        root.addView(option(prefs, OPT_USB_SHELL,
                "USB debug shell on Linux (a root shell over the USB cable's network; off: none)", false));

        TextView pwTitle = new TextView(this);
        pwTitle.setText("Root password for Linux (SSH and the USB console, user root)");
        pwTitle.setPadding(0, dp(12), 0, 0);
        root.addView(pwTitle);
        LinearLayout pwRow = new LinearLayout(this);
        pwRow.setOrientation(LinearLayout.HORIZONTAL);
        pwField = new EditText(this);
        pwField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        pwField.setHint("empty: a random 12-digit one");
        pwRow.addView(pwField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        pwButton = new Button(this);
        pwButton.setText("Set root password");
        pwButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setPassword(pwField.getText().toString());
            }
        });
        pwRow.addView(pwButton);
        root.addView(pwRow);

        TextView wifiTitle = new TextView(this);
        wifiTitle.setText("Wi-Fi network for Linux (WPA2 personal; only the derived key is kept)");
        wifiTitle.setPadding(0, dp(12), 0, 0);
        root.addView(wifiTitle);
        LinearLayout wifiRow = new LinearLayout(this);
        wifiRow.setOrientation(LinearLayout.HORIZONTAL);
        ssidField = new EditText(this);
        ssidField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        ssidField.setHint("network name");
        wifiRow.addView(ssidField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        wpaField = new EditText(this);
        wpaField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        wpaField.setHint("passphrase");
        wifiRow.addView(wpaField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        Button wifiSave = new Button(this);
        wifiSave.setText("Save");
        wifiSave.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveWifi();
            }
        });
        wifiRow.addView(wifiSave);
        Button wifiForget = new Button(this);
        wifiForget.setText("Forget");
        wifiForget.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                WifiCredential.forget(userDir());
                say("Wi-Fi for Linux: none (Linux starts without Wi-Fi)");
            }
        });
        wifiRow.addView(wifiForget);
        root.addView(wifiRow);
        Button wifiPick = new Button(this);
        wifiPick.setText("Use one of Android's saved networks");
        wifiPick.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pickSavedWifi();
            }
        });
        root.addView(wifiPick);

        LinearLayout opticsRow = new LinearLayout(this);
        opticsRow.setOrientation(LinearLayout.HORIZONTAL);
        Button opticsLoad = new Button(this);
        opticsLoad.setText("Load optics file");
        opticsLoad.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pickOptics();
            }
        });
        opticsRow.addView(opticsLoad);
        Button opticsClear = new Button(this);
        opticsClear.setText("Use the image's optics");
        opticsClear.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(userDir(), "optics.json").delete();
                say("optics: the image's default");
            }
        });
        opticsRow.addView(opticsClear);
        root.addView(opticsRow);

        TextView sshTitle = new TextView(this);
        sshTitle.setText("SSH for Linux (root over Wi-Fi)");
        sshTitle.setPadding(0, dp(12), 0, 0);
        root.addView(sshTitle);
        TextView sshHelp = new TextView(this);
        sshHelp.setText("Load your public key (an ssh-ed25519 .pub file); the app then makes the headset's host key "
                + "once and shows it here to pin on your PC. Extra subnets: up to 4 private subnets (A.B.C.D/N) that "
                + "may also connect, besides the one the headset joins; empty: that one only. They only widen who may "
                + "connect: a login still needs your key or the root password.");
        sshHelp.setTextSize(12);
        root.addView(sshHelp);
        LinearLayout keyRow = new LinearLayout(this);
        keyRow.setOrientation(LinearLayout.HORIZONTAL);
        Button keyLoad = new Button(this);
        keyLoad.setText("Load public key");
        keyLoad.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_KEY, "SSH key");
            }
        });
        keyRow.addView(keyLoad);
        Button keyForget = new Button(this);
        keyForget.setText("Remove SSH keys");
        keyForget.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(userDir(), SshSettings.KEYS).delete();
                new File(userDir(), SshSettings.HOST).delete();
                say("SSH for Linux: no keys (Linux starts no SSH server); the next key gets a new host key");
            }
        });
        keyRow.addView(keyForget);
        root.addView(keyRow);
        LinearLayout fromRow = new LinearLayout(this);
        fromRow.setOrientation(LinearLayout.HORIZONTAL);
        fromField = new EditText(this);
        fromField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        fromField.setHint("extra subnets, e.g. 192.168.2.0/24");
        fromField.setText(oneLine(readSmall(new File(userDir(), SshSettings.FROM))));
        fromRow.addView(fromField, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        Button fromSave = new Button(this);
        fromSave.setText("Save");
        fromSave.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveFrom(fromField.getText().toString());
            }
        });
        fromRow.addView(fromSave);
        root.addView(fromRow);

        TextView wvTitle = new TextView(this);
        wvTitle.setText("Streaming from a PC (WiVRn)");
        wvTitle.setPadding(0, dp(12), 0, 0);
        root.addView(wvTitle);
        TextView wvHelp = new TextView(this);
        wvHelp.setText("The lobby lists the WiVRn servers on your network. Pair once: run `wivrnctl pair` on the PC and "
                + "type the PIN it shows on the lobby's keypad. The headset keeps the same pairing key on every launch, "
                + "so the PC knows it from then on. Forget pairing makes a new key: every PC asks for a PIN again.");
        wvHelp.setTextSize(12);
        root.addView(wvHelp);
        Button wvForget = new Button(this);
        wvForget.setText("Forget pairing");
        wvForget.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                forgetPairing();
            }
        });
        root.addView(wvForget);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setPadding(0, dp(12), 0, dp(12));
        rootButton = new Button(this);
        rootButton.setText("Ask Magisk for root");
        rootButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                askRoot();
            }
        });
        buttons.addView(rootButton);
        launchButton = new Button(this);
        final boolean canLaunch = Launcher.available(this);
        launchButton.setText(canLaunch ? "Launch" : "Launch (no boot files in this build)");
        launchButton.setEnabled(canLaunch);
        // A touch through an overlay drawn over the app (another app's window) never launches.
        launchButton.setFilterTouchesWhenObscured(true);
        launchButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmLaunch();
            }
        });
        buttons.addView(launchButton);
        buttons.addView(button("Remove staged files", new Runnable() {
            @Override
            public void run() {
                if (launcher().cleanup(getSharedPreferences(PREFS, MODE_PRIVATE)
                        .getBoolean(AfterReturn.OPT_WIFI_RESTORE, true))) {
                    say("staged files: removed");
                }
            }
        }));
        root.addView(buttons);

        LinearLayout reports = new LinearLayout(this);
        reports.setOrientation(LinearLayout.HORIZONTAL);
        reports.setPadding(0, 0, 0, dp(12));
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
        reports.addView(button("Check firmware and calibration", new Runnable() {
            @Override
            public void run() {
                try {
                    Collect c = AfterReturn.scan(MainActivity.this, launcher());
                    say(c.lines.get(0));
                    for (String w : c.warnings) {
                        say("WARNING " + w);
                    }
                } catch (Exception e) {
                    say("scan: failed: " + e.getMessage());
                }
            }
        }));
        root.addView(reports);

        // The settings scroll in the upper half, the status in the lower half.
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        ScrollView controls = new ScrollView(this);
        controls.addView(root);
        page.addView(controls, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView statusTitle = new TextView(this);
        statusTitle.setText("Status");
        statusTitle.setTextSize(18);
        statusTitle.setPadding(pad, dp(4), pad, 0);
        page.addView(statusTitle);

        status = new TextView(this);
        status.setTypeface(Typeface.MONOSPACE);
        status.setTextIsSelectable(true);
        status.setPadding(pad, 0, pad, pad);
        statusScroll = new ScrollView(this);
        statusScroll.addView(status);
        page.addView(statusScroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        setContentView(page);
        checkHeadset();
        if (RootPassword.isSet(userDir())) {
            say("root password: set (only its hash is stored)");
        } else {
            say("root password: none yet, generating one");
            setPassword("");
        }
        say("Wi-Fi for Linux: " + (WifiCredential.isSet(userDir()) ? "saved" : "none"));
        say("optics: " + (new File(userDir(), "optics.json").isFile() ? "your file" : "the image's default"));
        saySsh();
        say("streaming pairing key: " + (pairingKeySet() ? "kept (a PC you paired knows this headset)"
                : "none yet (made at the first launch)"));
        if (getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(Launcher.PREF_PENDING, false)) {
            say("a launch was armed before: its clean-up and report run now");
            background(new Runnable() {
                @Override
                public void run() {
                    AfterReturn.ifPending(MainActivity.this, sayer());
                }
            });
        }
        File last = AfterReturn.latest(this);
        say("last report: " + (last == null ? "none" : last.getName() + " (\"Download report\" saves a copy)"));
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
        final Button b = new Button(this);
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
                .setMessage("Android stops its tracking and cameras, the display goes dark and Linux starts from RAM. "
                        + "To return to Android, hold the power key 3-6 s.")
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
        launchButton.setEnabled(false);
        background(new Runnable() {
            @Override
            public void run() {
                launcher().launch(userDir(), lobby, wifiOff, usbShell, files, lobbyCtrl, lobby6dof);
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
                .setMessage(pw + "\n\nLog in as root with it over SSH or at the USB console. It is shown only now: "
                        + "write it down or copy it. You can set another one at any time.")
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
        say("root: not asked yet (press \"Ask Magisk for root\")");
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
        say("root: asking su (Magisk shows its prompt the first time)");
        new Thread(new Runnable() {
            @Override
            public void run() {
                String result;
                try {
                    Process p = Runtime.getRuntime().exec(new String[] {"su", "-c", "id"});
                    p.getOutputStream().close();
                    String out = readAll(p.getInputStream()).trim();
                    readAll(p.getErrorStream());
                    int rc = p.waitFor();
                    if (rc == 0 && out.startsWith("uid=0")) {
                        result = "root: granted (" + out.split(" ")[0] + ")";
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
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        rootButton.setEnabled(true);
                    }
                });
            }
        }).start();
    }
}
