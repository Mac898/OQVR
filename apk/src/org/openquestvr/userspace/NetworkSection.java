// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Network and Streaming pages: Linux's Wi-Fi network (typed, or one of Android's saved networks), SSH (the user's
// public key, the headset's host key, extra source subnets), the PC to stream from and the pairing key. Everything here
// is a file of the user's settings; after a change the settings are written to their place (Settings.save).
package org.openquestvr.userspace;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.LinearLayout;

import java.io.File;
import java.io.IOException;
import java.nio.charset.Charset;
import java.security.SecureRandom;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

final class NetworkSection {
    private static final Charset ASCII = Charset.forName("US-ASCII");
    private static final int SMALL = 4096;
    // Changes are stored in the order they were made, one after the other, off the UI thread.
    private static final ExecutorService SAVES = Executors.newSingleThreadExecutor();

    private final MainActivity activity;
    private final Context app;
    private final Widgets w;
    private final File userDir;
    private EditText ssid;
    private EditText passphrase;
    private EditText country;
    private EditText from;
    private EditText pc;

    NetworkSection(MainActivity activity, Widgets w) {
        this.activity = activity;
        this.w = w;
        app = activity.getApplicationContext();
        userDir = Settings.userDir(app);
    }

    private void say(String line) {
        Screen.say(app, line);
    }

    private void background(String what, Runnable job) {
        Screen.background(app, what, job);
    }

    private static void save(Runnable job) {
        SAVES.execute(job);
    }

    // What is set now, in the status area at the start. Off the UI thread: the SSH host key's public half is computed.
    void sayAll() {
        say("Wi-Fi for Linux: " + (WifiCredential.isSet(userDir) ? "saved" : "none"));
        saySsh(app);
        say("streaming pairing key: " + (WivrnKey.privateKey(Bytes.file(new File(userDir, WivrnKey.FILE),
                WivrnKey.BYTES)) != null ? "kept (a PC you paired knows this headset)"
                : "none yet (made at the first launch)"));
        sayPc(oneLine(read(PcAddress.FILE)));
    }

    // --- the pages ----------------------------------------------------------------------------------------------------

    View network() {
        LinearLayout c = w.column();
        c.addView(w.heading("Wi-Fi for Linux"));
        c.addView(w.note("A network with a WPA2 passphrase."));
        LinearLayout wifi = w.row();
        ssid = w.field("network name");
        wifi.addView(ssid, Widgets.share());
        passphrase = w.password("passphrase");
        wifi.addView(passphrase, Widgets.share());
        c.addView(wifi);
        FlowRow buttons = w.flow();
        buttons.addView(w.plain("Save", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                saveTypedWifi();
            }
        }));
        buttons.addView(w.button("Use a network from Android", new Runnable() {
            @Override
            public void run() {
                listSavedWifi();
            }
        }));
        buttons.addView(w.plain("Forget", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                WifiCredential.forget(userDir);
                say("Wi-Fi for Linux: none (Linux starts without Wi-Fi)");
                Settings.changed(app);
            }
        }));
        c.addView(buttons);
        c.addView(w.text("Country"));
        c.addView(w.note("Where you use the headset, in two letters. Empty: the one Android uses."));
        country = w.field("e.g. DE");
        country.setText(Settings.prefs(app).getString(WifiCountry.KEY, ""));
        c.addView(saved(country, new Runnable() {
            @Override
            public void run() {
                saveCountry(country.getText().toString());
            }
        }));

        c.addView(w.heading("Android's Wi-Fi"));
        c.addView(w.option(SettingsStore.WIFI_OFF, "Off before the launch"));
        c.addView(w.option(AfterReturn.OPT_WIFI_RESTORE, "Back on after the return"));

        c.addView(w.heading("SSH"));
        c.addView(w.note("Load your ssh-ed25519 .pub key for a root shell over Wi-Fi. The log shows the host key."));
        FlowRow keys = w.flow();
        keys.addView(w.plain("Load public key", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                activity.pick(MainActivity.PICK_KEY, "SSH key");
            }
        }));
        keys.addView(w.plain("Remove SSH keys", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(userDir, SshSettings.KEYS).delete();
                new File(userDir, SshSettings.HOST).delete();
                say("SSH for Linux: no keys (Linux starts no SSH server); the next key gets a new host key");
                Settings.changed(app);
            }
        }));
        c.addView(keys);
        return c;
    }

    // On the Advanced page.
    void addSubnets(LinearLayout c) {
        c.addView(w.heading("Extra SSH subnets"));
        c.addView(w.note("Up to 4 that may also connect; empty: the headset's own only."));
        from = w.field("e.g. 192.168.2.0/24");
        from.setText(oneLine(read(SshSettings.FROM)));
        c.addView(saved(from, new Runnable() {
            @Override
            public void run() {
                saveFrom(from.getText().toString());
            }
        }));
    }

    View streaming() {
        LinearLayout c = w.column();
        c.addView(w.heading("PC address"));
        c.addView(w.note("Needed for Steam Link (a number), and for WiVRn when the PC is on another subnet."));
        pc = w.field("e.g. 192.168.1.20 or 192.168.1.20:9757");
        pc.setText(oneLine(read(PcAddress.FILE)));
        c.addView(saved(pc, new Runnable() {
            @Override
            public void run() {
                savePc(pc.getText().toString());
            }
        }));
        CheckBox auto = new CheckBox(activity);
        auto.setText("Connect automatically");
        auto.setChecked(PcAddress.autoOn(read(PcAddress.AUTO_FILE)));
        auto.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton b, boolean on) {
                savePcAuto(on);
            }
        });
        c.addView(auto);

        c.addView(w.heading("WiVRn pairing"));
        c.addView(w.note("Once per PC: run `wivrnctl pair` there and type its PIN in the lobby."));
        FlowRow pairing = w.flow();
        pairing.addView(w.plain("Forget pairing", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                forgetPairing();
            }
        }));
        c.addView(pairing);

        c.addView(w.heading("Picture and sound"));
        c.addView(w.choice(SettingsStore.DETAIL, "Rendered size", SettingsStore.DETAIL_VALUES,
                new String[] {"100 %", "120 %", "140 %"},
                LaunchOptions.detail(Settings.prefs(app).getString(SettingsStore.DETAIL, null))));
        c.addView(w.note("Above 100 %: less flicker, more work for the PC and the headset."));
        c.addView(w.option(SettingsStore.LOW_DELAY, "Low-delay sound (not for Bluetooth)"));
        c.addView(w.option(SettingsStore.DECODE_GUARD, "Lower the bitrate when decoding falls behind"));
        c.addView(w.choice(SettingsStore.WIFI_PS, "Wi-Fi power saving", SettingsStore.WIFI_PS_VALUES,
                new String[] {"Off while streaming", "Always off", "Always on (adds delay)"},
                LaunchOptions.wifiPowerSave(Settings.prefs(app).getString(SettingsStore.WIFI_PS, null))));
        return c;
    }

    // The PC's address as set now, or "".
    String pcAddress() {
        return oneLine(read(PcAddress.FILE));
    }

    boolean wifiSet() {
        return WifiCredential.isSet(userDir);
    }

    // A field with its Save button beside it.
    private LinearLayout saved(EditText field, final Runnable store) {
        LinearLayout r = w.row();
        r.addView(field, Widgets.share());
        Button b = w.plain("Save", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                store.run();
            }
        });
        r.addView(b);
        return r;
    }

    // --- Wi-Fi --------------------------------------------------------------------------------------------------------

    private void saveTypedWifi() {
        final byte[] name = ssid.getText().toString().getBytes(Charset.forName("UTF-8"));
        final String pass = passphrase.getText().toString();
        String why = WifiCredential.check(ssid.getText().toString(), pass);
        if (why != null) {
            say("Wi-Fi for Linux: not saved: " + why);
            return;
        }
        passphrase.setText("");
        background("Wi-Fi", new Runnable() {
            @Override
            public void run() {
                storeWifi(name, pass, "saved");
            }
        });
    }

    // An option like the switches: MainActivity's listener writes the settings after the change.
    private void saveCountry(String text) {
        try {
            country.setText(keepCountry(text));
        } catch (IllegalArgumentException e) {
            say("Wi-Fi country: not saved: " + e.getMessage());
        }
    }

    // TEXT as the option; returns the code ("": Android's own). IllegalArgumentException: not a country, nothing kept.
    private String keepCountry(String text) {
        String c = WifiCountry.typed(text);
        if (c.isEmpty()) {
            Settings.prefs(app).edit().remove(WifiCountry.KEY).apply();
        } else {
            Settings.prefs(app).edit().putString(WifiCountry.KEY, c).apply();
        }
        say("Wi-Fi country: " + (c.isEmpty() ? "the one Android uses" : c) + " (from the next launch on)");
        return c;
    }

    // Before a launch with a Wi-Fi network and no country known, neither typed nor from Android: asks for it, once. NEXT
    // runs on the UI thread, whatever the answer.
    void countryFirst(final Runnable next) {
        final SharedPreferences prefs = Settings.prefs(app);
        if (!WifiCredential.isSet(userDir) || WifiCountry.valid(prefs.getString(WifiCountry.KEY, null))
                || prefs.getBoolean(WifiCountry.PREF_ASKED, false)) {
            next.run();
            return;
        }
        background("Wi-Fi country", new Runnable() {
            @Override
            public void run() {
                boolean none = false;
                try {
                    none = WifiCountry.android(Su.capture(Launcher.script(app, "wifinets.sh"), "country", SMALL)) == null;
                } catch (Exception e) {
                    // No root or no answer is not a reason to ask: the launch's own checks say what is wrong.
                    say("Wi-Fi country: Android's not read (" + rootFailure(e) + ")");
                }
                final boolean ask = none;
                activity.runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (activity.isFinishing()) {
                            return;
                        }
                        if (ask) {
                            askCountry(next, "");
                        } else {
                            next.run();
                        }
                    }
                });
            }
        });
    }

    private void askCountry(final Runnable next, String problem) {
        final EditText field = w.field("e.g. DE");
        activity.show(new AlertDialog.Builder(activity).setTitle("Which country is this headset used in?")
                .setMessage(problem + "Android does not know it. Two letters. " + WifiCountry.WHERE + " Without it the "
                        + "Wi-Fi chip's own default applies. You can change it on the Network page.")
                .setView(field).setCancelable(false)
                .setPositiveButton("Save", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        String c;
                        try {
                            c = keepCountry(field.getText().toString());
                        } catch (IllegalArgumentException e) {
                            askCountry(next, "Not saved: " + e.getMessage() + ". ");
                            return;
                        }
                        if (country != null) {
                            country.setText(c);
                        }
                        asked(next);
                    }
                })
                .setNegativeButton("Skip", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        asked(next);
                    }
                }).create());
    }

    private void asked(Runnable next) {
        Settings.prefs(app).edit().putBoolean(WifiCountry.PREF_ASKED, true).apply();
        next.run();
    }

    // The passphrase is turned into the key (4096 rounds: off the UI thread) and never kept. A failure names only its
    // kind: its text could hold the network's name.
    private void storeWifi(byte[] name, String pass, String done) {
        try {
            WifiCredential.store(userDir, name, pass);
            say("Wi-Fi for Linux: " + done);
            Settings.changed(app);
        } catch (Exception e) {
            say("Wi-Fi for Linux: not saved (" + (Bytes.full(e) ? "the storage is full" : e.getClass().getSimpleName())
                    + ")");
        }
    }

    // One of the networks Android has saved: the names come from wifinets.sh (root, Android's own Wi-Fi store); the
    // user picks one, then only that network's passphrase is read, turned into the key and dropped. Neither the
    // passphrase nor the network's name goes to the status, the log or a report.
    private void listSavedWifi() {
        try {
            final List<WifiSaved.Net> nets = WifiSaved.list(Su.capture(Launcher.script(app, "wifinets.sh"), "list",
                    1 << 16));
            if (nets.isEmpty()) {
                say("Wi-Fi for Linux: no saved networks of Android this app can read (type one above)");
                return;
            }
            Screen.dialog(new Screen.Work() {
                @Override
                public void run(MainActivity a) {
                    a.networks.chooseSavedWifi(nets);
                }
            });
        } catch (Exception e) {
            say("Wi-Fi for Linux: Android's saved networks not read (" + rootFailure(e) + ")");
        }
    }

    // A failed read of Android's Wi-Fi store in words that never hold what was read.
    private static String rootFailure(Exception e) {
        return e instanceof Su.NoSuException || e instanceof Su.TimeoutException ? e.getMessage()
                : e.getClass().getSimpleName();
    }

    private void chooseSavedWifi(final List<WifiSaved.Net> nets) {
        String[] labels = new String[nets.size()];
        for (int i = 0; i < labels.length; i++) {
            WifiSaved.Net n = nets.get(i);
            labels[i] = n.label + (n.usable() ? "" : n.kind.equals("psk") || n.kind.equals("unreadable")
                    ? " (passphrase not readable: type it above)" : " (" + n.kind + ": not supported)");
        }
        activity.show(new AlertDialog.Builder(activity).setTitle("Android's saved networks")
                .setItems(labels, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        final WifiSaved.Net n = nets.get(which);
                        if (!n.usable()) {
                            say("Wi-Fi for Linux: not saved (that network is " + n.kind + "; WPA2 personal networks "
                                    + "only)");
                            return;
                        }
                        background("Wi-Fi", new Runnable() {
                            @Override
                            public void run() {
                                useSavedWifi(n);
                            }
                        });
                    }
                }).setNegativeButton("Cancel", null).create());
    }

    private void useSavedWifi(WifiSaved.Net n) {
        String pass;
        try {
            pass = WifiSaved.passphrase(Su.capture(Launcher.script(app, "wifinets.sh"), "psk " + n.index, 1 << 16), n);
        } catch (Exception e) {
            say("Wi-Fi for Linux: not saved (" + rootFailure(e) + ")");
            return;
        }
        String why = pass == null ? "that network's passphrase could not be read, or Android's list changed: pick it "
                + "again, or type it above"
                : WifiCredential.check(n.ssid, pass);
        if (why != null) {
            say("Wi-Fi for Linux: not saved: " + why);
            return;
        }
        storeWifi(n.ssid, pass, "saved (one of Android's saved networks)");
    }

    // --- SSH ----------------------------------------------------------------------------------------------------------

    // The user's public key(s) from the picked file's text -> authorized_keys, and the host key made once if there is
    // none yet (off the UI thread). Only public keys are shown (fingerprints, and the host key's line for known_hosts),
    // on the screen only (show: never in the app's log, so never in a report); the host key's private half stays in the
    // settings and goes only into the launch's archive.
    static void loadKey(Context app, byte[] picked) throws Exception {
        File userDir = Settings.userDir(app);
        String keys = SshSettings.authorizedKeys(new String(picked, "UTF-8"));
        Bytes.store(userDir, SshSettings.KEYS, keys.getBytes(ASCII));
        List<String> prints = SshSettings.keyFingerprints(keys);
        Screen.say(app, "SSH for Linux: " + prints.size() + " key(s) loaded");
        for (String f : prints) {
            Screen.show("SSH for Linux: key " + f);
        }
        if (hostBlob(userDir) == null) {
            Bytes.store(userDir, SshSettings.HOST, SshSettings.newHostKeyFile(new SecureRandom()));
            Screen.say(app, "SSH for Linux: made the headset's host key");
        }
        saySsh(app);
        Settings.changed(app);
    }

    // The host key's public blob, or null if there is no valid host key.
    private static byte[] hostBlob(File userDir) {
        byte[] f = Bytes.file(new File(userDir, SshSettings.HOST), SMALL);
        return f == null ? null : SshSettings.hostPublicBlob(f);
    }

    private static void saySsh(Context app) {
        File userDir = Settings.userDir(app);
        boolean keys = new File(userDir, SshSettings.KEYS).isFile();
        byte[] host = hostBlob(userDir);
        if (!keys || host == null) {
            Screen.say(app, "SSH for Linux: off (" + (!keys ? "no public key loaded" : "no host key: load the key again")
                    + ")");
        } else {
            Screen.say(app, "SSH for Linux: on (the host key to pin is shown on the screen only)");
            Screen.show("  host key " + SshSettings.fingerprint(host));
            Screen.show("  known_hosts: <headset address> " + SshSettings.publicLine(host));
        }
        sayFrom(app, oneLine(read(userDir, SshSettings.FROM)));
    }

    private static void sayFrom(Context app, String from) {
        Screen.say(app, "SSH sources: the headset's own subnet" + (from.isEmpty() ? " only" : ", " + from));
    }

    private void saveFrom(final String text) {
        save(new Runnable() {
            @Override
            public void run() {
                try {
                    final String f = SshSettings.fromText(text);
                    storeOrDelete(SshSettings.FROM, f);
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.networks.from.setText(oneLine(f));
                        }
                    });
                    sayFrom(app, oneLine(f));
                    Settings.changed(app);
                } catch (IllegalArgumentException e) {
                    say("SSH sources: not saved: " + e.getMessage());
                } catch (IOException e) {
                    say("SSH sources: not saved (" + Bytes.why(e) + ")");
                }
            }
        });
    }

    // --- streaming ----------------------------------------------------------------------------------------------------

    // A new pairing key in place of the old one (never shown or logged): every PC server pairs this headset anew.
    private void forgetPairing() {
        save(new Runnable() {
            @Override
            public void run() {
                try {
                    Bytes.store(userDir, WivrnKey.FILE, WivrnKey.newKeyFile(new SecureRandom()));
                    say("streaming pairing key: new; pair again with a PIN (on the PC, `wivrnctl unpair` drops the old "
                            + "one)");
                    Settings.changed(app);
                } catch (IOException e) {
                    say("streaming pairing key: not changed (" + Bytes.why(e) + ")");
                }
            }
        });
    }

    private void savePc(final String text) {
        save(new Runnable() {
            @Override
            public void run() {
                try {
                    final String f = PcAddress.text(text);
                    // The mark first: with it, whatever Linux had set is out of date.
                    PcAddress.newMark(userDir, new SecureRandom());
                    storeOrDelete(PcAddress.FILE, f);
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.networks.showPc(oneLine(f));
                        }
                    });
                    sayPc(oneLine(f));
                    Settings.changed(app);
                } catch (IllegalArgumentException e) {
                    say("PC address: not saved (not HOST or HOST:PORT)");
                    Screen.show("  " + e.getMessage());
                } catch (IOException e) {
                    say("PC address: not saved (" + Bytes.why(e) + ")");
                }
            }
        });
    }

    void showPc(String address) {
        pc.setText(address);
    }

    private void savePcAuto(final boolean on) {
        save(new Runnable() {
            @Override
            public void run() {
                try {
                    Bytes.store(userDir, PcAddress.AUTO_FILE, PcAddress.autoText(on).getBytes(ASCII));
                    say("PC address: connect automatically " + (on ? "on" : "off"));
                    Settings.changed(app);
                } catch (IOException e) {
                    say("PC address: connect automatically not saved (" + Bytes.why(e) + ")");
                }
            }
        });
    }

    // The address itself on the screen only (a host name could name the user; the app's log goes into reports).
    private void sayPc(String address) {
        say("PC address: " + (address.isEmpty() ? "none (the lobby finds a PC on its own subnet)"
                : "set (listed in the lobby from the start; connect automatically "
                + (PcAddress.autoOn(read(PcAddress.AUTO_FILE)) ? "on" : "off") + ")"));
        if (!address.isEmpty()) {
            Screen.show("  PC address " + address);
        }
    }

    // --- small settings files -----------------------------------------------------------------------------------------

    private void storeOrDelete(String name, String text) throws IOException {
        if (!text.isEmpty()) {
            Bytes.store(userDir, name, text.getBytes(ASCII));
            return;
        }
        File f = new File(userDir, name);
        if (f.exists() && !f.delete()) {
            throw new IOException("the old one could not be removed");
        }
    }

    private String read(String name) {
        return read(userDir, name);
    }

    // A small settings file's text, or "" if it is missing or unreadable.
    private static String read(File userDir, String name) {
        byte[] b = Bytes.file(new File(userDir, name), SMALL);
        return b == null ? "" : new String(b, Charset.forName("UTF-8"));
    }

    private static String oneLine(String s) {
        return s.trim().replace('\n', ' ');
    }
}
