// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Get SteamVR" on the Linux tab: Valve's download page in the browser, then the import of the downloaded file, picked
// in Android's document picker. SteamVrImport makes the image from it without root; the volume tool installs it as the
// add-on image. The job belongs to the process, not to the screen, and holds a wake lock.
//
// Whatever way an import ends, its files go: the app's own at its end or when the app starts again, those a root step
// copied (AddonStage) at its end or, noted in PREF_STAGED, once the app has root again.
package org.openquestvr.userspace;

import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.UriPermission;
import android.net.Uri;
import android.os.PowerManager;
import android.provider.DocumentsContract;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;

final class SteamVrSection {
    // Valve's own page for the Steam Frame's system image, with its licence and the download.
    static final String PAGE = "https://store.steampowered.com/steamos/download/?ver=steamframe";
    private static final String PREF_STAGED = "steamvr_staged";
    private static final long IMPORT_MS = 2 * 60 * 60 * 1000L;
    private static final int GRANT = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION;

    // The process's: a screen made anew shows a running import.
    private static volatile boolean running;
    private static volatile boolean cancel;
    private static volatile String now = "";

    private final Context app;
    private final MainActivity activity;
    private final Widgets w;
    private final TextView state;
    private final Button importButton;
    private final Button cancelButton;

    SteamVrSection(MainActivity activity, Widgets w) {
        app = activity.getApplicationContext();
        this.activity = activity;
        this.w = w;
        state = w.text("");
        importButton = w.plain("Import the download", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                SteamVrSection.this.activity.pick(MainActivity.PICK_STEAMVR, "SteamVR");
            }
        });
        cancelButton = w.plain("Cancel", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                cancel = true;
                cancelButton.setEnabled(false);
            }
        });
        show();
    }

    View view() {
        LinearLayout c = w.column();
        c.addView(w.heading("Get SteamVR"));
        c.addView(w.note("Steam Link and SteamVR in Linux need Valve's own files. Download the Steam Frame image from "
                + "Valve (about 4 GB; its licence is on the page), then import it here: the app takes SteamVR out of it "
                + "and keeps nothing else. Leave the app open until it is done. Needs "
                + SettingsStore.size(SteamVrImport.SPACE) + " of storage beside the download."));
        c.addView(state);
        LinearLayout r = w.row();
        r.addView(w.plain("Valve's download page", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                try {
                    activity.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(PAGE)));
                } catch (ActivityNotFoundException e) {
                    Screen.refusal("No browser", "Open " + PAGE + " in a browser on this headset");
                }
            }
        }));
        r.addView(importButton);
        r.addView(cancelButton);
        c.addView(Widgets.shared(r));
        return c;
    }

    private void show() {
        state.setText(now);
        state.setVisibility(now.isEmpty() ? View.GONE : View.VISIBLE);
        importButton.setEnabled(!running);
        cancelButton.setVisibility(running ? View.VISIBLE : View.GONE);
        cancelButton.setEnabled(running && !cancel);
    }

    private static void show(String text) {
        now = text;
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.steamVr.show();
            }
        });
    }

    // --- what an earlier import left ----------------------------------------------------------------------------------

    private static File work(Context app) {
        return new File(app.getFilesDir(), "steamvr-import");
    }

    private static void clean(Context app) {
        File[] fs = work(app).listFiles();
        if (fs != null) {
            for (File f : fs) {
                f.delete();
            }
        }
        work(app).delete();
    }

    // At the app's start, and again (ROOTED) when it has root: the files of an import that was cut short.
    static void cleanUp(Context app, boolean rooted) {
        if (!work(app).exists() && !(rooted && Settings.prefs(app).getBoolean(PREF_STAGED, false))
                || Jobs.begin("the clean-up after an import") != null) {
            return;
        }
        try {
            clean(app);
            if (rooted) {
                unstage(app);
            }
        } finally {
            Jobs.end();
        }
    }

    // What AddonStage copied, if it did; the note goes only when the files are gone.
    private static void unstage(Context app) {
        SharedPreferences prefs = Settings.prefs(app);
        if (!prefs.getBoolean(PREF_STAGED, false)) {
            return;
        }
        String why = "";
        try {
            if (AddonStage.remove()) {
                prefs.edit().remove(PREF_STAGED).commit();
                return;
            }
        } catch (IOException e) {
            why = " (" + Bytes.why(e) + ")";
        } catch (InterruptedException e) {
            why = " (interrupted)";
        }
        Screen.say(app, "SteamVR: the import's copies in /data/local/tmp are not removed yet" + why
                + "; the app tries again when it next starts");
    }

    // --- the import ---------------------------------------------------------------------------------------------------

    // The picked file (off the UI thread).
    static void start(Context app, Uri from) {
        String busy = Jobs.begin("the SteamVR import");
        if (busy != null) {
            Screen.refusal("Nothing was imported", Jobs.busy(busy));
            return;
        }
        PowerManager.WakeLock lock = ((PowerManager) app.getSystemService(Context.POWER_SERVICE))
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "open-quest-vr:steamvr");
        lock.acquire(IMPORT_MS);        // the limit is only for an import that hangs
        cancel = false;
        running = true;
        String end;
        try {
            hold(app, from);
            end = make(app, from);
            Screen.say(app, "SteamVR: " + end);
            offerDelete(app, from, end);
        } catch (SteamVrImport.Cancelled e) {
            end = "cancelled; nothing was changed";
            Screen.say(app, "SteamVR: " + end);
        } catch (Exception e) {
            end = "not imported";
            Screen.say(app, "STOP SteamVR: " + Bytes.why(e));
            Screen.refusal("SteamVR was not imported", Bytes.why(e) + ".");
        } finally {
            clean(app);
            unstage(app);
            running = false;
            if (lock.isHeld()) {
                lock.release();
            }
            Jobs.end();
        }
        show(end);
    }

    // The import; returns what was installed, in words.
    private static String make(final Context app, final Uri from) throws IOException, InterruptedException {
        clean(app);
        unstage(app);
        show("Checking the storage");
        final File work = work(app);
        if (!work.mkdirs()) {
            throw new IOException("cannot create " + work);
        }
        Launcher tool = new Launcher(app, Settings.prefs(app), Screen.sayer(app));
        // The tool's own rule for what stays free for Android; it also says whether the add-on's place is usable.
        Volume.Result place = tool.volume("state", null);
        final long keep = Storage.number(place.facts.get("keep"));
        if (!place.passed() || keep < 0) {
            throw new IOException("the add-on's place did not pass its check: " + place.summary());
        }
        SteamVrImport.Result r = new SteamVrImport(new SteamVrImport.Source() {
            @Override
            public InputStream open() throws IOException {
                InputStream in = app.getContentResolver().openInputStream(from);
                if (in == null) {
                    throw new IOException("cannot open the picked file");
                }
                return in;
            }
        }, work, new SteamVrImport.Host() {
            @Override
            public void progress(String text) {
                show(text);
            }

            @Override
            public boolean cancelled() {
                return cancel;
            }

            @Override
            public long room() {
                return work.getUsableSpace() - keep;
            }
        }, Math.max(1, Math.min(6, Runtime.getRuntime().availableProcessors() - 2))).run();
        install(app, tool, r, work, keep);
        if (!r.unknownLibs.isEmpty()) {
            Screen.say(app, "WARNING SteamVR: this version needs libraries Linux may not have: " + r.unknownLibs);
        }
        return "SteamVR " + (r.version == null ? "" : r.version + " ") + "is installed (" + r.files + " files, "
                + SettingsStore.size(r.bytes) + ")";
    }

    // R's image in place of the installed one, if any. That one goes only when the new one is copied and will fit.
    private static void install(Context app, Launcher tool, SteamVrImport.Result r, File work, long keep)
            throws IOException, InterruptedException {
        SettingsStore.Out info = Settings.info(app);
        if (!info.ok()) {
            throw new IOException("the app's storage could not be read: " + info.why());
        }
        Storage.Entry old = Storage.find(Storage.entries(info.all("entry")), "addon");
        Bytes.store(work, "sha256", (r.sha256 + "  " + SteamVrImport.IMAGE + "\n").getBytes("US-ASCII"));
        if (cancel) {
            throw new SteamVrImport.Cancelled();
        }
        show("Installing");
        Settings.prefs(app).edit().putBoolean(PREF_STAGED, true).commit();
        try {
            AddonStage.put(r.image, new File(work, "sha256"));
        } catch (ImportRefused e) {
            // Nothing was copied: what is there is not the app's.
            Settings.prefs(app).edit().remove(PREF_STAGED).commit();
            throw e;
        }
        r.image.delete();
        long room = work.getUsableSpace() - keep + (old == null ? 0 : old.bytes);
        if (room < r.bytes) {
            throw new ImportRefused("Not enough storage: the image needs " + SettingsStore.size(r.bytes) + ", and "
                    + SettingsStore.size(Math.max(room, 0)) + " can be used");
        }
        if (cancel) {
            throw new SteamVrImport.Cancelled();
        }
        if (old != null) {
            Volume.Result d = tool.volume("addon-delete", null);
            if (!d.passed()) {
                throw new IOException("the installed add-on image could not be replaced: " + d.summary());
            }
        }
        Volume.Result i = tool.volume("addon-import", null);
        VolumeSection.addonChanged(app, "import: " + i.summary(), i.passed());
        if (!i.passed()) {
            throw new IOException("the new image could not be installed: " + i.summary()
                    + (old == null ? "" : ". The earlier add-on image is gone: import again"));
        }
    }

    // --- the downloaded file ------------------------------------------------------------------------------------------

    // The grant on the picked file kept while the screen may go; earlier ones are given back.
    private static void hold(Context app, Uri from) {
        letGo(app);
        for (int flags : new int[] {GRANT, Intent.FLAG_GRANT_READ_URI_PERMISSION}) {
            try {
                app.getContentResolver().takePersistableUriPermission(from, flags);
                return;
            } catch (SecurityException e) {
                // not offered: the picker's own grant lasts while the screen does
            }
        }
    }

    private static void letGo(Context app) {
        for (UriPermission p : app.getContentResolver().getPersistedUriPermissions()) {
            app.getContentResolver().releasePersistableUriPermission(p.getUri(),
                    (p.isReadPermission() ? Intent.FLAG_GRANT_READ_URI_PERMISSION : 0)
                    | (p.isWritePermission() ? Intent.FLAG_GRANT_WRITE_URI_PERMISSION : 0));
        }
    }

    private static void offerDelete(final Context app, final Uri from, final String done) {
        Screen.dialog(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.steamVr.w.confirm("SteamVR is ready", done + ". Linux gets it at the next launch.\n\nThe downloaded "
                        + "file is no longer needed. Delete it?", "Delete the download", new Runnable() {
                            @Override
                            public void run() {
                                Screen.background(app, "delete the download", new Runnable() {
                                    @Override
                                    public void run() {
                                        delete(app, from);
                                    }
                                });
                            }
                        });
            }
        });
    }

    private static void delete(Context app, Uri from) {
        String why = "Android did not allow it";
        try {
            if (DocumentsContract.deleteDocument(app.getContentResolver(), from)) {
                Screen.say(app, "SteamVR: the download is deleted");
                letGo(app);
                return;
            }
        } catch (Exception e) {
            why = Bytes.why(e);
        }
        Screen.say(app, "SteamVR: the download was not deleted: " + why);
        Screen.refusal("The download was not deleted", why + ". Delete it in the headset's Files app.");
    }
}
