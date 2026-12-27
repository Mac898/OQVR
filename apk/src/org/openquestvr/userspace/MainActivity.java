// SPDX-License-Identifier: GPL-3.0-or-later
//
// The open-quest-vr panel: the pages' names on the left, the chosen page beside them, the last message below. This class
// has the frame, root and the start, the Launch, Linux, Reports and Advanced pages and the delete of the app's storage;
// VolumeSection has the volume and the add-on and SteamVrSection the SteamVR import (Storage), NetworkSection the Network
// and Streaming pages, Widgets the views they are made of, Screen the way from background jobs to the screen.
//
// Nothing slow runs on the UI thread, and a job never holds this activity (Screen), so Android may make it anew at any
// time. What changes something as root runs one at a time (Jobs).
//
// Settings: kept in /data/misc/oqvr/settings through su (Settings, SettingsStore), so they stay when the app is
// removed; read at the start once root is granted, written after every change.
//
// Root: without a grant, a prompt panel stands in front of every page but Reports until root is granted or put off.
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
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PersistableBundle;
import android.text.TextUtils;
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
    private static final String[] PAGES = {"Launch", "Storage", "Network", "Streaming", "Linux", "Reports", "Advanced"};
    private static final int LAUNCH = 0;
    private static final int STORAGE = 1;
    private static final int NETWORK = 2;
    private static final int STREAMING = 3;
    private static final int LINUX = 4;
    private static final int REPORTS = 5;
    private static final int ADVANCED = 6;
    // Below this width of the window the names on the left take less room.
    private static final int WIDE_DP = 640;

    // The checklist's lines.
    private static final String[] ITEMS = {"Root", "Headset", "Storage", "SteamVR", "Wi-Fi", "PC address"};

    // The process's, not the activity's: a screen made anew goes on where the last one was. Written on the UI thread
    // only, as are the ones below; these two are read by background jobs too.
    private static volatile boolean rooted;
    private static volatile boolean rootAsked;
    private static boolean rootLater;
    private static boolean introduced;
    // This activity is made anew because the settings were just read: they are not read again, whatever they hold.
    private static boolean settingsJustLoaded;
    // The last self-check's lines, null before the first.
    private static volatile List<String> checked;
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
    private TextView lastLine;
    private Button logButton;
    private View nav;
    private View rootItem;
    private Button rootBig;
    private View rootPanel;
    private Button launchButton;
    private TextView lastReturn;
    private TextView selfCheckView;
    private EditText pwField;
    private Button pwButton;
    private final Button[] pageButtons = new Button[PAGES.length];
    private final View[] pages = new View[PAGES.length];
    private final TextView[] itemMarks = new TextView[ITEMS.length];
    private final TextView[] itemTexts = new TextView[ITEMS.length];
    private int shown;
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
        setContentView(frame());
        showPage(LAUNCH);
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
        // it); otherwise the prompt panel stands in front of every page but Reports until root is granted.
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

    // The pages' names on the left, the chosen page (or the root prompt) beside them, the log's last line below.
    private View frame() {
        LinearLayout names = new LinearLayout(this);
        names.setOrientation(LinearLayout.VERTICAL);
        names.setPadding(w.dp(8), w.dp(8), 0, w.dp(8));
        for (int i = 0; i < PAGES.length; i++) {
            final int which = i;
            pageButtons[i] = w.plain(PAGES[i], new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    showPage(which);
                }
            });
            pageButtons[i].setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
            names.addView(pageButtons[i], Widgets.wide());
        }
        nav = w.scroll(names);

        FrameLayout content = new FrameLayout(this);
        pages[LAUNCH] = w.scroll(launchPage());
        pages[STORAGE] = w.scroll(storagePage());
        pages[NETWORK] = w.scroll(networks.network());
        pages[STREAMING] = w.scroll(networks.streaming());
        pages[LINUX] = w.scroll(linuxPage());
        pages[REPORTS] = w.scroll(reportsPage());
        pages[ADVANCED] = w.scroll(advancedPage());
        for (View v : pages) {
            content.addView(v);
        }
        rootPanel = w.scroll(rootPrompt());
        content.addView(rootPanel);

        LinearLayout middle = w.row();
        middle.addView(nav, new LinearLayout.LayoutParams(navWidth(getResources().getConfiguration()),
                LinearLayout.LayoutParams.MATCH_PARENT));
        middle.addView(content, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f));

        int pad = w.dp(16);
        status = w.text("");
        status.setTypeface(Typeface.MONOSPACE);
        status.setTextIsSelectable(true);
        status.setPadding(pad, w.dp(8), pad, w.dp(8));
        statusScroll = w.scroll(status);
        statusScroll.setVisibility(View.GONE);

        LinearLayout foot = w.row();
        foot.setGravity(Gravity.CENTER_VERTICAL);
        foot.setPadding(pad, 0, pad, w.dp(4));
        lastLine = w.text("");
        lastLine.setSingleLine(true);
        lastLine.setEllipsize(TextUtils.TruncateAt.END);
        foot.addView(lastLine, Widgets.share());
        logButton = w.plain("Show log", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                showLog(statusScroll.getVisibility() != View.VISIBLE);
            }
        });
        foot.addView(logButton);

        LinearLayout frame = new LinearLayout(this);
        frame.setOrientation(LinearLayout.VERTICAL);
        frame.addView(middle, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        frame.addView(statusScroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));
        frame.addView(foot, Widgets.wide());
        return frame;
    }

    private int navWidth(Configuration c) {
        return w.dp(c.screenWidthDp >= WIDE_DP ? 160 : 112);
    }

    // The window made wider or narrower: this activity stays, only the names' width changes.
    @Override
    public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        nav.getLayoutParams().width = navWidth(c);
        nav.requestLayout();
    }

    private void showLog(boolean on) {
        statusScroll.setVisibility(on ? View.VISIBLE : View.GONE);
        logButton.setText(on ? "Hide log" : "Show log");
        if (on) {
            logDown();
        }
    }

    private void logDown() {
        statusScroll.post(new Runnable() {
            @Override
            public void run() {
                statusScroll.fullScroll(View.FOCUS_DOWN);
            }
        });
    }

    // The chosen page, or the root prompt while root is missing (never in front of Reports).
    private void showPage(int which) {
        shown = which;
        boolean prompt = !rooted && !rootLater && which != REPORTS;
        for (int i = 0; i < PAGES.length; i++) {
            pages[i].setVisibility(i == which && !prompt ? View.VISIBLE : View.GONE);
            pageButtons[i].setAlpha(i == which ? 1f : 0.55f);
            pageButtons[i].setTypeface(null, i == which ? Typeface.BOLD : Typeface.NORMAL);
        }
        rootPanel.setVisibility(prompt ? View.VISIBLE : View.GONE);
        if (which == LAUNCH) {
            showChecklist();
        }
    }

    // Screen's: TEXT added to the log, or in place of all of it.
    void showStatus(String text, boolean anew) {
        if (anew) {
            status.setText(text);
        } else {
            status.append(text);
        }
        String t = text.trim();
        if (!t.isEmpty()) {
            lastLine.setText(t.substring(t.lastIndexOf('\n') + 1));
        }
        logDown();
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
        TextView m = w.text("Allow this app in your root tool's prompt. No root on this boot yet? Run your root tool first.");
        m.setTextSize(18);
        m.setGravity(Gravity.CENTER);
        m.setPadding(0, w.dp(12), 0, w.dp(24));
        c.addView(m);
        rootBig = askButton();
        rootBig.setTextSize(24);
        rootBig.setMinHeight(w.dp(96));
        c.addView(rootBig, Widgets.wide());
        c.addView(w.plain("Not now", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                rootLater = true;
                showPage(shown);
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
        rootItem.setEnabled(false);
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
                        a.rootItem.setEnabled(true);
                        a.rootBig.setEnabled(true);
                        a.showPage(a.shown);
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

    // One line each, PASS, WARNING or FAIL, on the Launch page and in the log (off the UI thread); with a FAIL a
    // screen says what to do. Root's own checks come from launch.sh (selfcheck: the same functions as its launch
    // check), the storage from store.sh info.
    private static void selfCheck(Context app, boolean granted, boolean asked) {
        final List<String> lines = new ArrayList<String>();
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
            SettingsStore.Out info = Settings.info(app);
            VolumeSection.volumeBytes = Checklist.stored(info, "volume", VolumeSection.volumeBytes);
            VolumeSection.addonBytes = Checklist.stored(info, "addon", VolumeSection.addonBytes);
            lines.addAll(SelfCheck.storage(info, o.volume, o.addon,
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
        checked = lines;
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.selfCheckView.setText(text);
                a.showChecklist();
            }
        });
        if (granted && fails.length() > 0) {
            Screen.refusal("Not ready to launch", fails.toString().trim());
        }
    }

    // --- the Launch page ----------------------------------------------------------------------------------------------

    private View launchPage() {
        LinearLayout c = w.column();
        // Why the last Linux session ended (AfterReturn, after each return).
        lastReturn = w.text("");
        lastReturn.setTextIsSelectable(true);
        showLastReturn();
        c.addView(lastReturn);

        for (int i = 0; i < ITEMS.length; i++) {
            c.addView(item(i), Widgets.wide());
        }
        selfCheckView = w.text("not run yet");
        selfCheckView.setTextIsSelectable(true);
        selfCheckView.setPadding(w.dp(32), 0, 0, w.dp(8));
        selfCheckView.setVisibility(View.GONE);
        // Under the headset's line, which shows and hides it.
        c.addView(selfCheckView, c.indexOfChild((View) itemTexts[1].getParent()) + 1);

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
        LinearLayout.LayoutParams wide = Widgets.wide();
        wide.topMargin = w.dp(12);
        c.addView(launchButton, wide);
        c.addView(w.note("Experimental. To return to Android from Linux, hold the power key for 3 to 6 seconds."));
        FlowRow r = w.flow();
        r.addView(w.button("Check again", new Runnable() {
            @Override
            public void run() {
                selfCheck(app, rooted, rootAsked);
            }
        }));
        c.addView(r);
        return c;
    }

    // One line of the checklist: its mark, name and state; a press leads to where it is set.
    private View item(final int i) {
        LinearLayout r = w.row();
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setMinimumHeight(w.dp(48));
        itemMarks[i] = w.text("");
        itemMarks[i].setTextSize(18);
        r.addView(itemMarks[i], new LinearLayout.LayoutParams(w.dp(32), LinearLayout.LayoutParams.WRAP_CONTENT));
        TextView name = w.text(ITEMS[i]);
        name.setTextSize(16);
        r.addView(name, new LinearLayout.LayoutParams(w.dp(112), LinearLayout.LayoutParams.WRAP_CONTENT));
        itemTexts[i] = w.text("");
        r.addView(itemTexts[i], Widgets.share());
        r.addView(w.text("\u203a"));
        r.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                switch (i) {
                    case 0: askRoot(); break;
                    case 1:
                        selfCheckView.setVisibility(selfCheckView.getVisibility() == View.VISIBLE ? View.GONE
                                : View.VISIBLE);
                        break;
                    case 2:
                    case 3: showPage(STORAGE); break;
                    case 4: showPage(NETWORK); break;
                    default: showPage(STREAMING); break;
                }
            }
        });
        if (i == 0) {
            rootItem = r;
        }
        return r;
    }

    // UI thread.
    void showChecklist() {
        Checklist.Item[] now = {Checklist.root(rooted), Checklist.headset(checked),
            Checklist.storage(VolumeSection.volumeBytes, on(Volume.OPT_FOR_LINUX), Volume.REQUIRED),
            Checklist.steamVr(VolumeSection.addonBytes, on(Volume.OPT_ADDON)),
            Checklist.wifi(networks.wifiSet()), Checklist.pc(networks.pcAddress())};
        for (int i = 0; i < now.length; i++) {
            itemMarks[i].setText(now[i].mark());
            itemMarks[i].setTextColor(now[i].state == Checklist.READY ? 0xff66cc66
                    : now[i].state == Checklist.OPTIONAL ? 0xffaaaaaa : 0xffff6666);
            itemTexts[i].setText(now[i].text);
        }
    }

    private boolean on(String key) {
        return prefs.getBoolean(key, SettingsStore.defaultOn(key));
    }

    // The last session's end on the Launch page.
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

    // --- the Storage page ---------------------------------------------------------------------------------------------

    private View storagePage() {
        LinearLayout c = w.column();
        volumes.addVolume(c);
        steamVr.addTo(c);
        volumes.addSteamVr(c);

        c.addView(w.heading("Delete everything"));
        c.addView(w.note("Linux's storage, SteamVR and this app's settings. Removing the app alone keeps them."));
        Button del = w.plain("Delete storage...", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                confirmDeleteStorage();
            }
        });
        del.setTextColor(0xffff6666);
        FlowRow r = w.flow();
        r.addView(del);
        c.addView(r);
        return c;
    }

    // --- the Linux page -----------------------------------------------------------------------------------------------

    private View linuxPage() {
        LinearLayout c = w.column();
        c.addView(w.heading("Lobby"));
        c.addView(w.option(SettingsStore.LOBBY, "Start the lobby after boot"));
        c.addView(w.option("lobby_controllers", "Controllers in the lobby"));
        c.addView(w.option("lobby_6dof", "Position tracking (6DoF)"));

        c.addView(w.heading("Sound and controllers"));
        // Bluetooth: headphones while connected, else the speaker.
        c.addView(w.choice(SettingsStore.AUDIO, "Sound", SettingsStore.AUDIO_VALUES,
                new String[] {"Speaker", "Headphones", "Bluetooth", "Off"},
                LaunchOptions.audio(prefs.getString(SettingsStore.AUDIO, null))));
        c.addView(w.option("mic", "Microphone"));
        c.addView(w.option("haptics", "Controller vibration"));
        c.addView(w.choice(SettingsStore.BLUETOOTH, "Bluetooth (experimental)", SettingsStore.BLUETOOTH_VALUES,
                new String[] {"As last time", "On", "Off"},
                LaunchOptions.bluetooth(prefs.getString(SettingsStore.BLUETOOTH, null))));

        c.addView(w.heading("When you take the headset off"));
        c.addView(w.option("proximity", "Screen off"));
        c.addView(w.option(SettingsStore.AUTO_SLEEP, "Sleep after 30 s (needs Screen off)"));

        c.addView(w.heading("Root password"));
        c.addView(w.note("For SSH. Leave it empty for a random one, shown once."));
        LinearLayout pwRow = w.row();
        pwField = w.password("password");
        pwRow.addView(pwField, Widgets.share());
        pwButton = w.plain("Set", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setPassword(pwField.getText().toString());
            }
        });
        pwRow.addView(pwButton);
        c.addView(pwRow);
        return c;
    }

    // --- the Advanced page --------------------------------------------------------------------------------------------

    private View advancedPage() {
        LinearLayout c = w.column();
        c.addView(w.heading("Clean-up"));
        c.addView(w.note("What a launch left in Android. The app removes it by itself after a return."));
        FlowRow staged = w.flow();
        staged.addView(w.button("Remove staged files", new Runnable() {
            @Override
            public void run() {
                removeStaged(app);
            }
        }));
        c.addView(staged);

        c.addView(w.heading("Firmware and calibration"));
        c.addView(w.option(SettingsStore.CARRY_FILES, "Give Linux this headset's own files"));
        c.addView(w.note("Graphics, Wi-Fi, sound and tracking need them."));
        FlowRow files = w.flow();
        files.addView(w.button("Check the files", new Runnable() {
            @Override
            public void run() {
                scan(app);
            }
        }));
        c.addView(files);

        c.addView(w.heading("Lens settings"));
        c.addView(w.note("Made from this headset's calibration unless you load your own file."));
        FlowRow optics = w.flow();
        optics.addView(w.plain("Load optics file", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                pick(PICK_OPTICS, "optics");
            }
        }));
        optics.addView(w.plain("Use the headset's own", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new File(Settings.userDir(app), Optics.FILE).delete();
                say("optics: made at launch from this headset's calibration");
                Settings.changed(app);
            }
        }));
        c.addView(optics);

        networks.addSubnets(c);
        volumes.addPushed(c);

        c.addView(w.heading("USB debug shell"));
        c.addView(w.option(SettingsStore.USB_SHELL, "Root shell over the cable"));
        c.addView(w.note("No password: whoever holds the cable is root."));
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
        VolumeSection.volumeBytes = Checklist.UNKNOWN;
        VolumeSection.addonBytes = Checklist.UNKNOWN;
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

    // --- the Reports page ---------------------------------------------------------------------------------------------

    // Never behind the root prompt: downloading and deleting reports need no root.
    private View reportsPage() {
        LinearLayout c = w.column();
        c.addView(w.heading("Reports"));
        c.addView(w.note("Logs of the last session, kept in the app. Nothing is uploaded."));
        FlowRow reports = w.flow();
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
        c.addView(reports);
        c.addView(w.option(AfterReturn.OPT_REPORT, "Make a report after the return"));
        c.addView(w.option(AfterReturn.OPT_AT_BOOT, "Clean up and report when Android starts"));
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
