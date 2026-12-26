// SPDX-License-Identifier: GPL-3.0-or-later
//
// The open-quest-vr panel, in tabs (Launch, Linux, Network, Streaming, Reports) over a shared live status. This class
// has the frame, root and the start, the Launch and Reports tabs and the Linux tab's options, root password, optics and
// delete of the app's storage; VolumeSection has the volume and the add-on, SteamVrSection the
// SteamVR import, NetworkSection the Network and Streaming tabs, Widgets the views they are made of, Screen the way from
// background jobs to the screen.
//
// Nothing slow runs on the UI thread, and a job never holds this activity (Screen), so Android may make it anew at any
// time. What changes something as root runs one at a time (Jobs).
//
// Settings: kept in /data/misc/oqvr/settings through su (Settings, SettingsStore), so they stay when the app is
// removed; read at the start once root is granted, written after every change.
//
// Root: without a grant, a prompt panel stands in front of every tab but Reports until root is granted or put off.
// The app only asks su for a grant (the root tool shows its own prompt). It never installs or changes a root tool
// and never touches the boot image; how root got onto the headset is the owner's business.
// The app has no network permission, so nothing is ever uploaded.
package org.openquestvr.userspace;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.AssetFileDescriptor;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PersistableBundle;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.List;

public class MainActivity extends Activity {
    static final String PREFS = "options";
    static final int PICK_KEY = 2;
    static final int PICK_STEAMVR = 3;
    private static final int PICK_OPTICS = 1;
    private static final String PREF_ROOT_OK = "root_granted";
    // The generated root password has not been confirmed as seen (only its hash is kept): when the app ends first, the
    // next start makes a new one.
    private static final String PREF_PW_UNSEEN = "root_password_unseen";
    private static final String[] TABS = {"Launch", "Linux", "Network", "Streaming", "Reports"};
    private static final int TAB_REPORTS = 4;

    // The process's, not the activity's: a screen made anew goes on where the last one was. Written on the UI thread
    // only, as are the ones below; these two are read by background jobs too.
    private static volatile boolean rooted;
    private static volatile boolean rootAsked;
    private static boolean rootLater;
    private static boolean introduced;
    // This activity is made anew because the settings were just read: they are not read again, whatever they hold.
    private static boolean settingsJustLoaded;
    // A generated root password the user has not confirmed seeing.
    private static volatile String unseenPassword;

    VolumeSection volumes;
    NetworkSection networks;
    SteamVrSection steamVr;
    private Context app;
    private SharedPreferences prefs;
    private Widgets w;
    private TextView status;
    private ScrollView statusScroll;
    private Button rootButton;
    private Button rootBig;
    private View rootPanel;
    private Button launchButton;
    private TextView lastReturn;
    private TextView selfCheckView;
    private EditText pwField;
    private Button pwButton;
    private final Button[] tabButtons = new Button[TABS.length];
    private final View[] tabPages = new View[TABS.length];
    private int tab;
    // The dialogs on this screen: they go when it goes.
    private final List<AlertDialog> dialogs = new ArrayList<AlertDialog>();
    // A change of an option is written to the settings file; the reference keeps the listener alive.
    private final SharedPreferences.OnSharedPreferenceChangeListener prefWatch =
            new SharedPreferences.OnSharedPreferenceChangeListener() {
                @Override
                public void onSharedPreferenceChanged(SharedPreferences p, String key) {
                    if (SettingsStore.known(SettingsStore.SWITCHES, key) || SettingsStore.AUDIO.equals(key)
                            || SettingsStore.BLUETOOTH.equals(key) || SettingsStore.DETAIL.equals(key)
                            || SettingsStore.WIFI_PS.equals(key) || WifiCountry.KEY.equals(key)) {
                        Settings.changed(app);
                    }
                }
            };

    // --- the start ----------------------------------------------------------------------------------------------------

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        app = getApplicationContext();
        prefs = Settings.prefs(this);
        if (saved == null) {
            Settings.deleted = false;
        }
        prefs.registerOnSharedPreferenceChangeListener(prefWatch);
        w = new Widgets(this);
        volumes = new VolumeSection(this, w);
        networks = new NetworkSection(this, w);
        steamVr = new SteamVrSection(this, w);
        setContentView(page());
        showTab(0);
        Screen.attach(this);

        if (!introduced) {
            introduced = true;
            background("versions", new Runnable() {
                @Override
                public void run() {
                    SteamVrSection.cleanUp(app, false);
                    sayHeadset(app);
                }
            });
        }
        say(RootPassword.isSet(Settings.userDir(app)) ? "root password: set (only its hash is stored)"
                : "root password: none yet (made once root is granted and the settings are read)");
        say("optics: " + (new File(Settings.userDir(app), Optics.FILE).isFile() ? "your file"
                : "made at launch from this headset's calibration"));
        final NetworkSection networks = this.networks;
        background("network settings", new Runnable() {
            @Override
            public void run() {
                networks.sayAll();
            }
        });
        File last = AfterReturn.latest(app);
        say("last report: " + (last == null ? "none" : last.getName() + " (\"Download report\" saves a copy)"));
        showUnseenPassword();
        // Root first: a grant remembered from before is checked again at once (the root tool asks only if it forgot
        // it); otherwise the prompt panel stands in front of every tab but Reports until root is granted.
        if (rooted || prefs.getBoolean(PREF_ROOT_OK, false)) {
            askRoot();
        } else {
            say("root: not asked yet (press \"Ask for root\")");
            afterRoot();
        }
    }

    @Override
    protected void onDestroy() {
        prefs.unregisterOnSharedPreferenceChangeListener(prefWatch);
        Screen.detach(this);
        for (AlertDialog d : dialogs) {
            d.dismiss();
        }
        super.onDestroy();
    }

    // Every dialog is shown through here (UI thread).
    void show(AlertDialog d) {
        for (int i = dialogs.size() - 1; i >= 0; i--) {
            if (!dialogs.get(i).isShowing()) {
                dialogs.remove(i);
            }
        }
        dialogs.add(d);
        d.show();
    }

    // The tabs on top, the selected tab's page (or the root prompt) in the middle, the live status below.
    private View page() {
        int pad = w.dp(16);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        LinearLayout bar = w.row();
        bar.setPadding(pad, w.dp(8), pad, 0);
        for (int i = 0; i < TABS.length; i++) {
            final int which = i;
            tabButtons[i] = w.plain(TABS[i], new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    showTab(which);
                }
            });
            bar.addView(tabButtons[i], Widgets.share());
        }
        page.addView(bar);

        FrameLayout content = new FrameLayout(this);
        tabPages[0] = w.scroll(launchTab());
        tabPages[1] = w.scroll(linuxTab());
        tabPages[2] = w.scroll(networks.network());
        tabPages[3] = w.scroll(networks.streaming());
        tabPages[TAB_REPORTS] = w.scroll(reportsTab());
        for (View v : tabPages) {
            content.addView(v);
        }
        rootPanel = w.scroll(rootPrompt());
        content.addView(rootPanel);
        page.addView(content, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView title = w.text("Status");
        title.setTextSize(16);
        title.setPadding(pad, w.dp(4), pad, 0);
        page.addView(title);
        status = w.text("");
        status.setTypeface(Typeface.MONOSPACE);
        status.setTextIsSelectable(true);
        status.setPadding(pad, 0, pad, pad);
        statusScroll = w.scroll(status);
        page.addView(statusScroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 0.7f));
        return page;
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

    // Screen's: TEXT added to the status area, or in place of all of it.
    void showStatus(String text, boolean anew) {
        if (anew) {
            status.setText(text);
        } else {
            status.append(text);
        }
        statusScroll.post(new Runnable() {
            @Override
            public void run() {
                statusScroll.fullScroll(View.FOCUS_DOWN);
            }
        });
    }

    // Screen's: a dialog that only tells something.
    void tell(String title, String text) {
        show(new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).create());
    }

    private void say(String line) {
        Screen.say(app, line);
    }

    private void background(String what, Runnable job) {
        Screen.background(app, what, job);
    }

    private static Launcher launcher(Context app) {
        return new Launcher(app, Settings.prefs(app), Screen.sayer(app));
    }

    // The Quest OS build against the APK's lists (Versions): tested, unverified or not supported yet, and whether the
    // APK carries a loader for this kernel. Never blocks: the launch's own checks and the loader's self-check decide.
    private static void sayHeadset(Context app) {
        String version;
        try {
            version = app.getPackageManager().getPackageInfo(app.getPackageName(), 0).versionName;
        } catch (Exception e) {
            version = "?";
        }
        Headset h = new Headset(app);
        Screen.say(app, "app " + version + ", Android " + Build.VERSION.RELEASE + " (SDK " + Build.VERSION.SDK_INT + ")");
        Screen.say(app, "build " + Build.FINGERPRINT);
        Screen.say(app, "kernel " + h.kernel + (h.procVersionSha.isEmpty() ? " (/proc/version not readable)" : ""));
        Screen.say(app, h.buildLine());
        Screen.say(app, h.loaderLine());
        try {
            AssetFileDescriptor fd = app.getAssets().openFd("qkx/rootfs.sqfs");
            Screen.say(app, "release image: " + fd.getLength() + " bytes in this APK");
            fd.close();
        } catch (IOException e) {
            Screen.say(app, "release image: not in this APK");
        }
    }

    // --- root ---------------------------------------------------------------------------------------------------------

    private View rootPrompt() {
        LinearLayout c = w.column();
        c.setGravity(Gravity.CENTER_HORIZONTAL);
        c.setPadding(w.dp(32), w.dp(32), w.dp(32), w.dp(32));
        TextView t = w.text("Root needed");
        t.setTextSize(30);
        t.setGravity(Gravity.CENTER);
        c.addView(t);
        TextView m = w.text("Most of this app needs root: a working su on this headset, for this boot. Press the "
                + "button, then allow this app in your root tool's prompt.");
        m.setTextSize(18);
        m.setGravity(Gravity.CENTER);
        m.setPadding(0, w.dp(12), 0, w.dp(24));
        c.addView(m);
        rootBig = askButton();
        rootBig.setTextSize(24);
        rootBig.setMinHeight(w.dp(96));
        c.addView(rootBig, Widgets.wide());
        TextView n = w.note("No root yet? Run your root tool for this boot first. Getting root is up to you; this app "
                + "never installs a root tool or changes the boot image.");
        n.setGravity(Gravity.CENTER);
        n.setPadding(0, w.dp(16), 0, w.dp(8));
        c.addView(n);
        c.addView(w.plain("Not now", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                rootLater = true;
                showTab(tab);
            }
        }));
        return c;
    }

    private Button askButton() {
        return w.plain("Ask for root", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                askRoot();
            }
        });
    }

    // Root through su: `su -c id`; the root tool shows its grant prompt the first time and remembers the answer.
    private void askRoot() {
        rootButton.setEnabled(false);
        rootBig.setEnabled(false);
        rootAsked = true;
        say("root: asking su (your root tool shows its prompt the first time)");
        final Context app = this.app;
        background("root", new Runnable() {
            @Override
            public void run() {
                final boolean granted = rootGranted(app);
                Settings.prefs(app).edit().putBoolean(PREF_ROOT_OK, granted).apply();
                Screen.post(new Screen.Work() {
                    @Override
                    public void run(MainActivity a) {
                        rooted = granted;
                        a.rootButton.setEnabled(true);
                        a.rootBig.setEnabled(true);
                        a.showTab(a.tab);
                        a.afterRoot();
                    }
                });
            }
        });
    }

    private static boolean rootGranted(Context app) {
        final StringBuilder id = new StringBuilder();
        try {
            int rc = Su.run("id", null, Su.PROMPT_MS, new Su.Lines() {
                @Override
                public void line(String line) {
                    if (id.length() == 0) {
                        id.append(line);
                    }
                }
            });
            if (rc == 0 && id.toString().startsWith("uid=0")) {
                Screen.say(app, "root: granted (" + id.toString().split(" ")[0] + ")");
                return true;
            }
            Screen.say(app, "root: refused or failed (su exit " + rc + "): a working su is required to launch; allow "
                    + "this app in your root tool and try again");
        } catch (Su.NoSuException e) {
            Screen.say(app, "root: no su on this headset: a working su is required to launch. Run your root tool for "
                    + "this boot first (this app never installs a root tool or changes the boot image)");
        } catch (Exception e) {
            Screen.say(app, "root: not granted (" + Bytes.why(e) + "); allow this app in your root tool and try again");
        }
        return false;
    }

    // After the root step (granted or not): with root, the last launch's clean-up and report if they are due, the
    // settings read from /data/misc/oqvr once (a change there shows the screen anew) and a root password made if there
    // is none; then the self-check.
    private void afterRoot() {
        final Context app = this.app;
        final boolean granted = rooted;
        final boolean asked = rootAsked;
        final boolean load = !settingsJustLoaded;
        settingsJustLoaded = false;
        background("start", new Runnable() {
            @Override
            public void run() {
                boolean due = AfterReturn.isDue(Settings.prefs(app)) && !Launcher.RUNNING.get();
                if (due) {
                    Screen.say(app, "a launch was armed before: its clean-up and report run "
                            + (granted ? "now" : "once root is granted"));
                }
                if (granted) {
                    SteamVrSection.cleanUp(app, true);
                    if (due) {
                        AfterReturn.ifPending(app, Screen.sayer(app));
                        Screen.post(new Screen.Work() {
                            @Override
                            public void run(MainActivity a) {
                                a.showLastReturn();
                            }
                        });
                    }
                    // Not under a launch: it has read the settings already.
                    if (load && !Launcher.RUNNING.get() && Settings.load(app, Screen.sayer(app))) {
                        settingsLoaded();
                        return;
                    }
                    boolean lost = unseenPassword == null && Settings.prefs(app).getBoolean(PREF_PW_UNSEEN, false);
                    if (!Settings.known()) {
                        // The file may hold one: none is made in its place.
                        Screen.say(app, "root password: none made while " + SettingsStore.PATH + " cannot be read");
                    } else if (lost || !RootPassword.isSet(Settings.userDir(app))) {
                        Screen.say(app, "root password: " + (lost ? "the last generated one was never confirmed as seen"
                                : "none yet") + ", generating one");
                        storePassword(app, "");
                    }
                }
                selfCheck(app, granted, asked);
            }
        });
    }

    // The app's settings were replaced by the kept file's: the screen is made anew to show them.
    static void settingsLoaded() {
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                if (!a.isFinishing()) {
                    settingsJustLoaded = true;
                    a.recreate();
                }
            }
        });
    }

    // --- the self-check -----------------------------------------------------------------------------------------------

    // One line each, PASS, WARNING or FAIL, on the Launch tab and in the status (off the UI thread); with a FAIL a
    // screen says what to do. Root's own checks come from launch.sh (selfcheck: the same functions as its launch
    // check), the storage from store.sh info.
    private static void selfCheck(Context app, boolean granted, boolean asked) {
        List<String> lines = new ArrayList<String>();
        lines.add(SelfCheck.root(granted, granted ? "uid 0" : asked ? "su refused or missing" : "not asked yet"));
        lines.add(SelfCheck.device(Build.DEVICE, Build.MODEL));
        Headset h = new Headset(app);
        lines.add(SelfCheck.os(h.build()));
        lines.add(SelfCheck.loader(h.loaderLine()));
        if (granted) {
            try {
                lines.addAll(SelfCheck.launchChecks(Su.capture(Launcher.script(app, "launch.sh"), "selfcheck",
                        1 << 16)));
            } catch (Exception e) {
                lines.add(SelfCheck.line(SelfCheck.FAIL, "Checks", "not run (" + Bytes.why(e) + ")"));
            }
            LaunchOptions o = new LaunchOptions(Settings.prefs(app).getAll());
            lines.addAll(SelfCheck.storage(Settings.info(app), o.volume, o.addon,
                    Volume.REQUIRED ? Volume.LAUNCH_MIN_MIB : 0));
            if (Volume.REQUIRED && Jobs.running() == null) {
                Screen.post(new Screen.Work() {
                    @Override
                    public void run(final MainActivity a) {
                        a.background("volume", new Runnable() {
                            @Override
                            public void run() {
                                a.volumes.need();
                            }
                        });
                    }
                });
            }
        }
        StringBuilder all = new StringBuilder();
        StringBuilder fails = new StringBuilder();
        for (String l : lines) {
            Screen.say(app, "self-check: " + l);
            all.append(l).append('\n');
            if (l.startsWith(SelfCheck.FAIL)) {
                fails.append(l.substring(SelfCheck.FAIL.length()).trim()).append("\n\n");
            }
        }
        final String text = all.toString().trim();
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.selfCheckView.setText(text);
            }
        });
        if (granted && fails.length() > 0) {
            Screen.refusal("Not ready to launch", fails.toString().trim());
        }
    }

    // --- the Launch tab -----------------------------------------------------------------------------------------------

    private View launchTab() {
        LinearLayout c = w.column();
        TextView title = w.text("open-quest-vr");
        title.setTextSize(24);
        c.addView(title);
        c.addView(w.note("Experimental developer build. Linux runs from RAM; hold the power key 3-6 s to return."));
        // Why the last Linux session ended (AfterReturn, after each return).
        lastReturn = w.text("");
        lastReturn.setTextSize(16);
        lastReturn.setPadding(0, w.dp(8), 0, 0);
        lastReturn.setTextIsSelectable(true);
        showLastReturn();
        c.addView(lastReturn);

        c.addView(w.heading("Self-check"));
        selfCheckView = w.text("not run yet");
        selfCheckView.setTextIsSelectable(true);
        c.addView(selfCheckView);
        c.addView(w.button("Check again", new Runnable() {
            @Override
            public void run() {
                selfCheck(app, rooted, rootAsked);
            }
        }));

        if (Volume.REQUIRED) {
            c.addView(volumes.needed());
        }
        launchButton = w.plain("", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmLaunch();
            }
        });
        launchButton.setTextSize(20);
        // A touch through an overlay drawn over the app (another app's window) never launches.
        launchButton.setFilterTouchesWhenObscured(true);
        showLaunchButton();
        c.addView(launchButton, Widgets.wide());
        LinearLayout buttons = w.row();
        buttons.setPadding(0, w.dp(12), 0, w.dp(12));
        rootButton = askButton();
        buttons.addView(rootButton);
        buttons.addView(w.button("Remove staged files", new Runnable() {
            @Override
            public void run() {
                removeStaged(app);
            }
        }));
        c.addView(Widgets.shared(buttons));

        c.addView(w.heading("Android Wi-Fi"));
        c.addView(w.option(SettingsStore.WIFI_OFF, "Off before the launch"));
        c.addView(w.option(AfterReturn.OPT_WIFI_RESTORE, "Back on after the return"));
        return c;
    }

    // The last session's end on the Launch tab.
    private void showLastReturn() {
        String why = prefs.getString(AfterReturn.PREF_LAST_RETURN, null);
        lastReturn.setText("Last Linux session: " + (why == null ? "none read yet" : "ended: " + why));
    }

    private void showLaunchButton() {
        boolean can = Launcher.available(app);
        boolean running = Launcher.RUNNING.get();
        launchButton.setText(!can ? "Launch (no boot files in this build)" : running ? "Launching..." : "Launch");
        launchButton.setEnabled(can && !running);
    }

    // The clean-up by hand; as a job of its own, so it never takes the files from under a launch.
    private static void removeStaged(Context app) {
        String running = Jobs.begin("the removal of staged files");
        if (running != null) {
            Screen.say(app, "STOP staged files: not removed: " + Jobs.busy(running));
            return;
        }
        SharedPreferences prefs = Settings.prefs(app);
        // After a launch that never reached Linux Wi-Fi comes back whatever the option for after the return says.
        boolean wifi = prefs.getBoolean(AfterReturn.OPT_WIFI_RESTORE, true)
                || new LaunchNote(Settings.store(prefs)).neverJumped();
        String why;
        try {
            why = launcher(app).cleanup(wifi);
        } finally {
            Jobs.end();
        }
        if (why != null) {
            Screen.refusal("Not everything is back yet", why + ".\n\nWhat to do: try again; if it stays, restart the "
                    + "headset.");
        } else {
            Screen.say(app, "staged files: removed");
            Settings.saveIfUnsaved(app, Screen.sayer(app));
        }
    }

    // When the launch needs the volume, the app looks first and refuses without a usable one; then the confirmation.
    // The button is off while it looks, so a second tap asks nothing twice.
    private void confirmLaunch() {
        String running = Jobs.running();
        if (running != null) {
            tell("Not launched", Jobs.busy(running));
            return;
        }
        if (!Volume.REQUIRED) {
            askLaunch();
            return;
        }
        launchButton.setEnabled(false);
        final Context app = this.app;
        final VolumeSection volumes = this.volumes;
        background("launch", new Runnable() {
            @Override
            public void run() {
                try {
                    // The last session's end first, if it has not been read yet: it may say the volume did not mount.
                    AfterReturn.ifPending(app, Screen.sayer(app));
                    String why = volumes.launchRefusal();
                    if (why != null) {
                        Screen.say(app, "STOP launch: " + why);
                        Screen.refusal("Not launched: no usable volume", why);
                        return;
                    }
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.askLaunch();
                        }
                    });
                } finally {
                    launchButtonAgain();
                }
            }
        });
    }

    private static void launchButtonAgain() {
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.showLaunchButton();
            }
        });
    }

    private void askLaunch() {
        networks.countryFirst(new Runnable() {
            @Override
            public void run() {
                confirmStart();
            }
        });
    }

    private void confirmStart() {
        w.confirm("Launch Linux now?", "The display goes dark and Linux starts from RAM. Hold the power key 3-6 s to "
                + "return.", "Launch", new Runnable() {
                    @Override
                    public void run() {
                        launch();
                    }
                });
    }

    // Returns to the screen only when nothing was launched: then with the reason and what to do.
    private void launch() {
        launchButton.setEnabled(false);
        launchButton.setText("Launching...");
        final Context app = this.app;
        background("launch", new Runnable() {
            @Override
            public void run() {
                try {
                    Stop stop = launcher(app).launch(Settings.userDir(app),
                            new LaunchOptions(Settings.prefs(app).getAll()));
                    String[] r = SelfCheck.refusal(stop.step, stop.getMessage());
                    Screen.refusal(r[0], stop.getMessage() + ".\n\nWhat to do: " + r[1] + ".");
                } finally {
                    launchButtonAgain();
                }
            }
        });
    }

    // --- the Linux tab ------------------------------------------------------------------------------------------------

    private View linuxTab() {
        LinearLayout c = w.column();
        c.addView(w.heading("Lobby"));
        c.addView(w.option(SettingsStore.LOBBY, "Start the lobby after boot"));
        c.addView(w.option("lobby_controllers", "Controllers in the lobby"));
        c.addView(w.option("lobby_6dof", "6DoF tracking (needs the firmware and calibration)"));

        c.addView(w.heading("Sound and sensors"));
        // Bluetooth: headphones while connected, else the speaker.
        c.addView(w.choice(SettingsStore.AUDIO, "Sound", SettingsStore.AUDIO_VALUES,
                new String[] {"Speaker", "Headphones", "Bluetooth", "Off"},
                LaunchOptions.audio(prefs.getString(SettingsStore.AUDIO, null))));
        c.addView(w.option("mic", "Microphone"));
        c.addView(w.option("haptics", "Controller vibration"));
        c.addView(w.option("proximity", "Proximity sleep (screen off when taken off)"));
        c.addView(w.option(SettingsStore.AUTO_SLEEP, "Sleep when taken off for 30 s (needs Proximity sleep)"));
        c.addView(w.choice(SettingsStore.BLUETOOTH, "Bluetooth in Linux (headphones, experimental)", SettingsStore.BLUETOOTH_VALUES,
                new String[] {"As last time", "On", "Off"},
                LaunchOptions.bluetooth(prefs.getString(SettingsStore.BLUETOOTH, null))));

        c.addView(w.heading("Headset"));
        c.addView(w.option(SettingsStore.CARRY_FILES, "Give Linux this headset's firmware and calibration"));
        c.addView(w.option(SettingsStore.USB_SHELL, "USB debug shell (root shell over the cable)"));

        c.addView(volumes.volume());
        c.addView(steamVr.view());
        c.addView(volumes.addon());

        c.addView(w.heading("Root password (user root)"));
        LinearLayout pwRow = w.row();
        pwField = w.password("empty: a random 12-digit one");
        pwRow.addView(pwField, Widgets.share());
        pwButton = w.plain("Set root password", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setPassword(pwField.getText().toString());
            }
        });
        pwRow.addView(pwButton);
        c.addView(pwRow);

        c.addView(w.heading("Optics"));
        LinearLayout opticsRow = w.row();
        opticsRow.addView(w.plain("Load optics file", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_OPTICS, "optics");
            }
        }));
        opticsRow.addView(w.plain("Use the headset's own", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(Settings.userDir(app), Optics.FILE).delete();
                say("optics: made at launch from this headset's calibration");
                Settings.changed(app);
            }
        }));
        c.addView(Widgets.shared(opticsRow));

        c.addView(w.heading("Delete storage"));
        c.addView(w.note("Removes everything this app keeps in Android's storage (" + SettingsStore.DIR + "): the "
                + "read-write volume, the add-on image and the settings. Removing the app alone keeps them; do this "
                + "first to leave nothing behind."));
        Button del = w.plain("Delete storage...", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmDeleteStorage();
            }
        });
        del.setTextColor(0xffff6666);
        c.addView(del);
        return c;
    }

    // The delete of the app's storage: refused with the reason while a launch is armed or another job runs; otherwise
    // a confirmation that names what goes and its size (store.sh info), then the delete.
    private void confirmDeleteStorage() {
        String running = Jobs.running();
        String why = running != null ? Jobs.busy(running) : Settings.deleteRefusal(app);
        if (why != null) {
            say("STOP delete storage: not now: " + why);
            tell("Nothing was deleted", why);
            return;
        }
        final Context app = this.app;
        background("delete storage", new Runnable() {
            @Override
            public void run() {
                final SettingsStore.Out info = Settings.info(app);
                if (!info.ok()) {
                    Screen.say(app, "STOP delete storage: what is there could not be read: " + info.why());
                    Screen.refusal("Nothing was deleted", "What is there could not be read: " + info.why());
                    return;
                }
                Screen.dialog(new Screen.Work() {
                    @Override
                    public void run(final MainActivity a) {
                        a.w.confirm("Delete this app's storage?", Storage.deleteSummary(info), "Delete", new Runnable() {
                            @Override
                            public void run() {
                                a.background("delete storage", new Runnable() {
                                    @Override
                                    public void run() {
                                        deleteStorage(app);
                                    }
                                });
                            }
                        });
                    }
                });
            }
        });
    }

    private static void deleteStorage(Context app) {
        String running = Jobs.begin("the delete of the storage");
        if (running != null) {
            Screen.say(app, "STOP delete storage: not run: " + Jobs.busy(running));
            Screen.refusal("Nothing was deleted", Jobs.busy(running));
            return;
        }
        SettingsStore.Out o;
        try {
            // A create whose app was closed may still be writing there.
            String why = Volume.storageRefusal(launcher(app).volume("state", null));
            if (why != null) {
                Screen.say(app, "STOP delete storage: not run: " + why);
                Screen.refusal("Nothing was deleted", why);
                return;
            }
            o = Settings.delete(app);
        } finally {
            Jobs.end();
        }
        for (String l : o.lines) {
            Screen.say(app, l);
        }
        StringBuilder b = new StringBuilder();
        if (o.ok() || o.end >= 0) {
            for (String l : Storage.deleted(o)) {
                Screen.say(app, "delete storage: " + l);
                b.append(l).append('\n');
            }
        }
        if (!o.ok()) {
            Screen.say(app, "STOP delete storage: " + o.why());
            Screen.refusal("Not everything was deleted", o.why());
            return;
        }
        b.append("\nClose the app now: it starts fresh the next time it opens. Changes made before then are not kept.");
        final String text = b.toString();
        Screen.dialog(new Screen.Work() {
            @Override
            public void run(final MainActivity a) {
                a.show(new AlertDialog.Builder(a).setTitle("Storage deleted").setMessage(text).setCancelable(false)
                        .setPositiveButton("Close the app", new DialogInterface.OnClickListener() {
                            @Override
                            public void onClick(DialogInterface dialog, int which) {
                                a.finishAndRemoveTask();
                            }
                        }).create());
            }
        });
    }

    // --- picked files -------------------------------------------------------------------------------------------------

    // Android's document picker; no storage permission needed.
    void pick(int request, String what) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, request);
        } catch (ActivityNotFoundException e) {
            say(what + ": this headset has no document picker");
        }
    }

    @Override
    protected void onActivityResult(final int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null
                || (request != PICK_KEY && request != PICK_OPTICS && request != PICK_STEAMVR)) {
            return;
        }
        final Uri from = data.getData();
        final Context app = this.app;
        // The document's provider is another app and may be slow.
        background("picked file", new Runnable() {
            @Override
            public void run() {
                if (request == PICK_STEAMVR) {
                    SteamVrSection.start(app, from);
                    return;
                }
                boolean key = request == PICK_KEY;
                try {
                    InputStream in = app.getContentResolver().openInputStream(from);
                    if (in == null) {
                        throw new IOException("cannot open it");
                    }
                    byte[] b = Bytes.read(in, key ? 2 * SshSettings.KEYS_BYTES : Optics.MAX);
                    if (key) {
                        NetworkSection.loadKey(app, b);
                    } else {
                        loadOptics(app, b);
                    }
                } catch (Exception e) {
                    Screen.say(app, (key ? "SSH for Linux: key" : "optics:") + " not loaded: " + Bytes.why(e));
                }
            }
        });
    }

    private static void loadOptics(Context app, byte[] b) throws IOException {
        Optics.check(b);
        Bytes.store(Settings.userDir(app), Optics.FILE, b);
        Screen.say(app, "optics: your file (" + b.length + " bytes)");
        Settings.changed(app);
    }

    // --- the root password --------------------------------------------------------------------------------------------

    // An empty entry makes a random 12-digit password, shown once. Only the hash is kept; the plain password is never
    // written, logged or put in the status area.
    private void setPassword(final String entered) {
        String why = entered.isEmpty() ? null : RootPassword.check(entered);
        if (why != null) {
            say("root password: not set: " + why);
            return;
        }
        pwField.setText("");
        pwButton.setEnabled(false);
        final Context app = this.app;
        background("root password", new Runnable() {
            @Override
            public void run() {
                try {
                    storePassword(app, entered);
                } finally {
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.pwButton.setEnabled(true);
                        }
                    });
                }
            }
        });
    }

    // Off the UI thread: hashing takes a moment (100000 rounds).
    private static void storePassword(Context app, String entered) {
        boolean generated = entered.isEmpty();
        SecureRandom rng = new SecureRandom();
        final String pw = generated ? RootPassword.generate(rng) : entered;
        final SharedPreferences prefs = Settings.prefs(app);
        boolean before = prefs.getBoolean(PREF_PW_UNSEEN, false);
        try {
            String hash = RootPassword.hash(pw, rng);
            prefs.edit().putBoolean(PREF_PW_UNSEEN, generated).commit();
            RootPassword.store(Settings.userDir(app), hash);
        } catch (Exception e) {
            prefs.edit().putBoolean(PREF_PW_UNSEEN, before).commit();
            Screen.say(app, "root password: not stored (" + Bytes.why(e) + "); the previous one, if any, stays");
            return;
        }
        Screen.say(app, "root password: set" + (generated ? " (generated; shown once)" : "")
                + "; only its hash is stored");
        if (generated) {
            new Handler(Looper.getMainLooper()).post(new Runnable() {
                @Override
                public void run() {
                    unseenPassword = pw;
                }
            });
            Screen.post(new Screen.Work() {
                @Override
                public void run(MainActivity a) {
                    a.showUnseenPassword();
                }
            });
        }
        Settings.save(app, Screen.sayer(app), false);
    }

    // The generated password in a dialog kept out of screenshots and casting, shown again on a screen made anew until
    // Done is pressed. Its Copy button marks the copy sensitive (clipboard previews hide it); the copy is cleared after
    // CLIP_CLEAR_MS unless something else was copied since.
    private void showUnseenPassword() {
        final String pw = unseenPassword;
        if (pw == null || isFinishing()) {
            return;
        }
        final AlertDialog d = new AlertDialog.Builder(this)
                .setTitle("Root password for Linux")
                .setMessage(pw + "\n\nShown only now: write it down or copy it.")
                .setPositiveButton("Done", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        if (pw.equals(unseenPassword)) {
                            unseenPassword = null;
                            prefs.edit().remove(PREF_PW_UNSEEN).apply();
                        }
                    }
                })
                .setNeutralButton("Copy", null)
                .setCancelable(false)
                .create();
        d.getWindow().setFlags(WindowManager.LayoutParams.FLAG_SECURE, WindowManager.LayoutParams.FLAG_SECURE);
        show(d);
        // Set after show(), so that a press does not close the dialog.
        d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                copyPassword(app, pw);
            }
        });
    }

    private static final long CLIP_CLEAR_MS = 60000;
    // ClipDescription.EXTRA_IS_SENSITIVE (API 33; older Android ignores it). setExtras is API 24, after the
    // android.jar this builds against, so it is called by name.
    private static final String EXTRA_IS_SENSITIVE = "android.content.extra.IS_SENSITIVE";

    private static void copyPassword(Context app, final String pw) {
        final ClipboardManager cb = (ClipboardManager) app.getSystemService(Context.CLIPBOARD_SERVICE);
        ClipData clip = ClipData.newPlainText("root password", pw);
        markSensitive(clip.getDescription());
        cb.setPrimaryClip(clip);
        Screen.say(app, "root password: copied to the clipboard (cleared in " + CLIP_CLEAR_MS / 1000 + " s)");
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            @Override
            public void run() {
                clearClip(cb, pw);
            }
        }, CLIP_CLEAR_MS);
    }

    private static void markSensitive(ClipDescription d) {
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
            // best effort: Android refuses the clipboard to an app in the background
        }
    }

    // --- the Reports tab ----------------------------------------------------------------------------------------------

    // Never behind the root prompt: downloading and deleting reports need no root.
    private View reportsTab() {
        LinearLayout c = w.column();
        c.addView(w.heading("Reports (kept in the app; nothing is uploaded)"));
        LinearLayout reports = w.row();
        reports.addView(w.button("Make a report", new Runnable() {
            @Override
            public void run() {
                AfterReturn.make(app, Screen.sayer(app));
            }
        }));
        reports.addView(w.button("Download report", new Runnable() {
            @Override
            public void run() {
                try {
                    File f = AfterReturn.download(app);
                    say("report: saved as " + f.getAbsolutePath() + " (copy it off with adb pull or a file manager)");
                } catch (IOException e) {
                    say("report: not saved: " + Bytes.why(e));
                }
            }
        }));
        reports.addView(w.button("Delete reports", new Runnable() {
            @Override
            public void run() {
                say("reports: " + AfterReturn.deleteAll(app) + " deleted");
            }
        }));
        c.addView(Widgets.shared(reports));
        c.addView(w.option(AfterReturn.OPT_REPORT, "Make a report after the return"));
        c.addView(w.option(AfterReturn.OPT_AT_BOOT, "Clean up and report when Android starts"));

        c.addView(w.heading("Firmware and calibration"));
        c.addView(w.button("Check firmware and calibration", new Runnable() {
            @Override
            public void run() {
                scan(app);
            }
        }));
        return c;
    }

    private static void scan(Context app) {
        String running = Jobs.begin("the firmware and calibration check");
        if (running != null) {
            Screen.say(app, "scan: not run: " + Jobs.busy(running));
            return;
        }
        try {
            Collect found = AfterReturn.scan(app, launcher(app));
            Screen.say(app, found.lines.get(0));
            for (String line : found.warnings) {
                Screen.say(app, "WARNING " + line);
            }
        } catch (Exception e) {
            Screen.say(app, "scan: failed: " + Bytes.why(e));
        } finally {
            Jobs.end();
        }
    }
}
