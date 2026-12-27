// SPDX-License-Identifier: GPL-3.0-or-later
//
// The settings file in /data/misc/oqvr (SettingsStore: its format and the pure parts) and the app's own storage
// directory there, through su (assets/oqvr/bin/store.sh): load at the start, save after a change, the storage's
// contents for the self-check and the delete-storage confirmation, and the delete.
//
// Guards: a save or a delete never runs while the app runs a launch (Launcher.RUNNING) or while a launch is armed and
// its clean-up has not finished (LaunchNote.PENDING); store.sh refuses on its own while a launch is staged under
// /data/local/tmp. A save then stays in the app's copy, marked unsaved, and is written at the next start, change or
// finished clean-up. Linux never has the volume open while this runs: Android is not running then. Saves and the
// delete take one lock, so a save never meets a delete; after a delete nothing is saved until the app starts again.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.concurrent.atomic.AtomicBoolean;

final class Settings {
    private static final Object LOCK = new Object();
    // Set by a finished delete: nothing is saved again until the app starts anew (MainActivity clears it).
    static volatile boolean deleted;
    // The text the file holds as far as this process knows (last read or written), so a change that changes nothing
    // is not written again.
    private static String lastText;
    // The network, PC and key names the settings had so far (Report.remember), for the redaction of older logs. In the
    // app's private storage only, never in the settings file; gone with the delete.
    static final String PREF_NAMES = "names_to_hide";
    // Whether the last read in this process said what the file holds (or that there is none).
    private static volatile boolean known;
    // Whether the user was told that the file is damaged (once per process as a screen).
    private static final AtomicBoolean DAMAGE_TOLD = new AtomicBoolean();
    // Whether the user was told that a change made before the first read is lost (once per process as a screen).
    private static final AtomicBoolean UNREAD_TOLD = new AtomicBoolean();

    private Settings() {
    }

    static SharedPreferences prefs(Context ctx) {
        return ctx.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE);
    }

    // The preferences as the launch's note uses them.
    static LaunchNote.Store store(final SharedPreferences prefs) {
        return new LaunchNote.Store() {
            @Override
            public boolean flag(String key) {
                return prefs.getBoolean(key, false);
            }

            @Override
            public String text(String key) {
                return prefs.getString(key, "");
            }

            @Override
            public boolean write(Map<String, Object> values) {
                SharedPreferences.Editor e = prefs.edit();
                for (Map.Entry<String, Object> v : values.entrySet()) {
                    if (v.getValue() == null) {
                        e.remove(v.getKey());
                    } else if (v.getValue() instanceof Boolean) {
                        e.putBoolean(v.getKey(), (Boolean) v.getValue());
                    } else {
                        e.putString(v.getKey(), (String) v.getValue());
                    }
                }
                return e.commit();
            }
        };
    }

    static File userDir(Context ctx) {
        return new File(ctx.getFilesDir(), "oqvr-user");
    }

    private static File script(Context ctx) throws Exception {
        return Launcher.script(ctx, SettingsStore.SCRIPT);
    }

    // At the start (root granted): the file read, then the app's copy filled from it, or the file written from the
    // app's copy (none there yet, or a change it has not got), or left as it is (damaged or unreadable). Returns
    // whether the app's copy changed (the screen then shows it anew).
    static boolean load(Context ctx, Say out) {
        synchronized (LOCK) {
            SharedPreferences prefs = prefs(ctx);
            SettingsStore.Data local = SettingsStore.fromLocal(userDir(ctx), prefs.getAll());
            SettingsStore.Loaded l = read(ctx);
            remember(ctx);
            boolean unsaved = prefs.getBoolean(SettingsStore.PREF_UNSAVED, false);
            String plan = SettingsStore.plan(l, local, unsaved);
            // A file that differs is noted as taken only once it is (use).
            if (l.state.equals(SettingsStore.Loaded.NONE) || plan.equals("nothing")) {
                prefs.edit().putBoolean(SettingsStore.PREF_LOADED, true).commit();
            }
            if (l.state.equals(SettingsStore.Loaded.DAMAGED)) {
                String text = "The settings file " + SettingsStore.PATH + " is damaged (" + l.why + "): "
                        + (local.isEmpty() ? "the defaults apply" : "this app's own copy is used")
                        + ". At the next change it is kept as " + SettingsStore.PATH + ".damaged and a new one is made";
                out.say("WARNING settings: " + text);
                damaged(text);
            } else if (l.state.equals(SettingsStore.Loaded.FAILED)) {
                out.say("WARNING settings: " + SettingsStore.PATH + " not read (" + l.why + "): "
                        + (local.isEmpty() ? "the defaults apply" : "this app's own copy is used"));
            }
            if (plan.equals("write")) {
                out.say(l.state.equals(SettingsStore.Loaded.NONE) && !unsaved
                        ? "settings: copied from this app's storage into " + SettingsStore.PATH
                        + " (kept there from now on, also when the app is removed)"
                        : "settings: writing the last change to " + SettingsStore.PATH);
                write(ctx, out, l);
                return false;
            }
            if (!plan.equals("use")) {
                if (l.state.equals(SettingsStore.Loaded.OK)) {
                    lastText = SettingsStore.format(l.data);
                    out.say("settings: " + SettingsStore.PATH + " (same as this app's copy)");
                }
                return false;
            }
            return use(ctx, out, l);
        }
    }

    // Whether the file's contents are known in this process: until then nothing is made up that it may hold.
    static boolean known() {
        return known;
    }

    // Before a launch: the settings of an earlier install that this one has not taken yet. Returns whether they
    // replaced the app's copy just now.
    static boolean late(Context ctx, Say out) {
        return !prefs(ctx).getBoolean(SettingsStore.PREF_LOADED, false) && load(ctx, out);
    }

    private static SettingsStore.Loaded read(Context ctx) {
        SettingsStore.Loaded l;
        try {
            l = SettingsStore.loaded(SettingsStore.run(script(ctx), "read", null));
        } catch (Exception e) {
            l = new SettingsStore.Loaded(SettingsStore.Loaded.FAILED, null, Bytes.why(e), null);
        }
        known = !l.state.equals(SettingsStore.Loaded.FAILED);
        return l;
    }

    // The app's copy filled from the file. Returns whether it was.
    private static boolean use(Context ctx, Say out, SettingsStore.Loaded l) {
        SharedPreferences prefs = prefs(ctx);
        try {
            SettingsStore.toLocal(l.data, userDir(ctx));
            SharedPreferences.Editor e = prefs.edit();
            for (String k : SettingsStore.SWITCHES) {
                e.remove(k);
            }
            e.remove(SettingsStore.AUDIO);
            e.remove(SettingsStore.BLUETOOTH);
            e.remove(SettingsStore.DETAIL);
            e.remove(SettingsStore.WIFI_PS);
            e.remove(WifiCountry.KEY);
            e.putString(SettingsStore.PREF_OTHER, l.data.otherText());
            for (Map.Entry<String, Object> v : SettingsStore.prefValues(l.data).entrySet()) {
                if (v.getValue() instanceof Boolean) {
                    e.putBoolean(v.getKey(), (Boolean) v.getValue());
                } else {
                    e.putString(v.getKey(), (String) v.getValue());
                }
            }
            e.putBoolean(SettingsStore.PREF_LOADED, true);
            e.commit();
            remember(ctx);
            lastText = SettingsStore.format(l.data);
            out.say("settings: loaded from " + SettingsStore.PATH);
            return true;
        } catch (Exception x) {
            out.say("WARNING settings: could not be applied (" + Bytes.why(x) + "): this app's own copy is used");
            return false;
        }
    }

    // After a change in the app's copy (also from the launch, before its checks: fromLaunch). Returns whether the
    // file now holds it.
    static boolean save(Context ctx, Say out, boolean fromLaunch) {
        synchronized (LOCK) {
            if (deleted) {
                return false;
            }
            remember(ctx);
            SharedPreferences prefs = prefs(ctx);
            if ((!fromLaunch && Launcher.RUNNING.get()) || prefs.getBoolean(LaunchNote.PENDING, false)) {
                unsaved(prefs, out, "settings: kept in the app for now; written to " + SettingsStore.PATH
                        + " after the launch's clean-up");
                return false;
            }
            return saveLocked(ctx, out);
        }
    }

    private static void remember(Context ctx) {
        SharedPreferences prefs = prefs(ctx);
        Set<String> had = prefs.getStringSet(PREF_NAMES, new TreeSet<String>());
        Set<String> all = Report.remember(had, userDir(ctx));
        if (!all.equals(had)) {
            prefs.edit().putStringSet(PREF_NAMES, all).commit();
        }
    }

    // After a change on the screen, off the UI thread.
    static void changed(final Context ctx) {
        final Context app = ctx.getApplicationContext();
        Screen.background(app, "settings", new Runnable() {
            @Override
            public void run() {
                save(app, Screen.sayer(app), false);
            }
        });
    }

    // A change the file has not got yet, written now (after a finished clean-up).
    static void saveIfUnsaved(Context ctx, Say out) {
        if (prefs(ctx).getBoolean(SettingsStore.PREF_UNSAVED, false)) {
            save(ctx, out, false);
        }
    }

    private static boolean saveLocked(Context ctx, Say out) {
        SharedPreferences prefs = prefs(ctx);
        String text = SettingsStore.format(SettingsStore.fromLocal(userDir(ctx), prefs.getAll()));
        if (text.equals(lastText) && !prefs.getBoolean(SettingsStore.PREF_UNSAVED, false)) {
            return true;
        }
        SettingsStore.Loaded l = read(ctx);
        String plan = SettingsStore.savePlan(l, prefs.getBoolean(SettingsStore.PREF_LOADED, false));
        if (plan.equals("keep")) {
            unsaved(prefs, out, "WARNING settings: not written: " + SettingsStore.PATH + " could not be read first ("
                    + l.why + "); kept in the app and written at the next start or change");
            return false;
        }
        if (plan.equals("use")) {
            if (use(ctx, out, l)) {
                out.say("WARNING settings: " + SettingsStore.REPLACED);
                Screen.refusal("The kept settings are back", SettingsStore.REPLACED
                        + ": look at them, then make the last change again");
                MainActivity.settingsLoaded();
            }
            return false;
        }
        return write(ctx, out, l);
    }

    // The app's copy into the file, in the place of what the read L found.
    private static boolean write(Context ctx, Say out, SettingsStore.Loaded l) {
        SharedPreferences prefs = prefs(ctx);
        String text = SettingsStore.format(SettingsStore.fromLocal(userDir(ctx), prefs.getAll()));
        SettingsStore.Out o;
        try {
            o = SettingsStore.run(script(ctx), SettingsStore.writeVerb(l), text.getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            o = new SettingsStore.Out();
            o.stop = Bytes.why(e);
        }
        if (o.ok()) {
            prefs.edit().putBoolean(SettingsStore.PREF_UNSAVED, false).putBoolean(SettingsStore.PREF_LOADED, true)
                    .commit();
            lastText = text;
            String kept = o.fact("settings_kept");
            if (kept != null) {
                String told = "The settings file " + SettingsStore.PATH + " was damaged (" + l.why + "). It is kept as "
                        + kept + "; a new one holds this app's settings";
                out.say("WARNING settings: " + told);
                damaged(told);
            }
        } else {
            unsaved(prefs, out, "WARNING settings: not written to " + SettingsStore.PATH + " (" + o.why() + "); kept in "
                    + "the app and written at the next start or change");
        }
        return o.ok();
    }

    // A change the file has not got: marked, with KEPT said. Before the file was first taken over in this install
    // (SettingsStore.PREF_LOADED) there is no mark: the file may hold the settings of an earlier install, which a mark
    // would make this app's defaults replace. The next start then takes the file, so the user is told at once.
    private static void unsaved(SharedPreferences prefs, Say out, String kept) {
        if (prefs.getBoolean(SettingsStore.PREF_LOADED, false)) {
            prefs.edit().putBoolean(SettingsStore.PREF_UNSAVED, true).commit();
            out.say(kept);
            return;
        }
        out.say("WARNING settings: " + SettingsStore.UNREAD);
        if (UNREAD_TOLD.compareAndSet(false, true)) {
            Screen.refusal("This change may not stay", SettingsStore.UNREAD);
        }
    }

    private static void damaged(String text) {
        if (DAMAGE_TOLD.compareAndSet(false, true)) {
            Screen.refusal("The settings file is damaged", text);
        }
    }

    // What the storage directory holds and the free space (read only).
    static SettingsStore.Out info(Context ctx) {
        try {
            return SettingsStore.run(script(ctx), "info", null);
        } catch (Exception e) {
            SettingsStore.Out o = new SettingsStore.Out();
            o.stop = Bytes.why(e);
            return o;
        }
    }

    // Why a delete cannot run now, or null.
    static String deleteRefusal(Context ctx) {
        if (Launcher.RUNNING.get()) {
            return "a launch is running; try again when it ends";
        }
        if (prefs(ctx).getBoolean(LaunchNote.PENDING, false)) {
            return "a launch was armed and its clean-up has not finished: press Remove staged files on the "
                    + "Advanced page, or restart the headset, then try again";
        }
        return null;
    }

    // Everything in /data/misc/oqvr removed (store.sh delete), then, when all of it went, the app's copy of the
    // settings and its launch files: the app then starts as if newly installed. Reports and the app's log stay.
    static SettingsStore.Out delete(Context ctx) {
        synchronized (LOCK) {
            String why = deleteRefusal(ctx);
            if (why != null) {
                SettingsStore.Out o = new SettingsStore.Out();
                o.stop = why;
                return o;
            }
            SettingsStore.Out o;
            try {
                o = SettingsStore.run(script(ctx), "delete", null);
            } catch (Exception e) {
                o = new SettingsStore.Out();
                o.stop = Bytes.why(e);
            }
            if (!o.ok()) {
                return o;
            }
            deleted = true;
            lastText = null;
            removeFiles(userDir(ctx));
            removeFiles(new File(ctx.getFilesDir(), "launch"));
            removeFiles(new File(ctx.getFilesDir(), "collect"));
            AfterReturn.keptOutput(ctx).delete();
            prefs(ctx).edit().clear().commit();
            return o;
        }
    }

    // The app's own files directly in DIR (its private storage), then DIR; a link is removed, never followed.
    private static void removeFiles(File dir) {
        File[] fs = dir.listFiles();
        if (fs != null) {
            for (File f : fs) {
                if (f.isDirectory() && !isLink(f)) {
                    removeFiles(f);
                } else {
                    f.delete();
                }
            }
        }
        dir.delete();
    }

    private static boolean isLink(File f) {
        try {
            return !f.getCanonicalFile().equals(new File(f.getParentFile().getCanonicalFile(), f.getName()));
        } catch (Exception e) {
            return true;
        }
    }
}
