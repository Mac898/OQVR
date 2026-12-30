// SPDX-License-Identifier: GPL-3.0-or-later
//
// After the return to Android (at boot, BootReceiver; or when the app opens), once per launch that was armed:
//   0. `after.sh report READER_SHA256`: what the last session left (read first: the launch's staged marker_read.ko
//      reads Linux's own console and dump record from RAM, and the clean-up below removes it);
//   1. `launch.sh cleanup [wifi-on|wifi-keep]`: the staged loader files removed from /data/local/tmp, the wake lock dropped and
//      Android Wi-Fi turned back on if the launch turned it off (option "Restore Android Wi-Fi after the return");
//   2. the launch's work files in the app's storage removed (the settings archive with the Wi-Fi key, the password
//      hash and the SSH host key; the device tree; the manifest);
//   3. with "Use this storage" on: the volume checked again (oqvr-volume.bin check: pin, extents,
//      every canary), its result kept for the screen with how Linux left it (the init's `volume: ` pmsg record). When
//      launches need the volume and Linux returned because it could not mount it, that reason is kept too
//      (Volume.PREF_FAILED) and the next launch is refused with it;
//   4. why the session ended (Report.why: the return's reason the init and its programs left in pstore, or the
//      kernel's panic or stall line), always: on the status area and kept for the Launch page (PREF_LAST_RETURN). A log
//      that names another launch than the last one (LaunchNote.ID) is an earlier session's and says so;
//   5. if "Collect a report after the return" is on: the report (Report), kept in the app's private storage until the
//      user downloads or deletes it; its summary carries the same reason. Nothing is ever sent anywhere.
// The note of the launch is cleared only when the clean-up put everything back, so a refused root grant, or a boot
// without root yet, is retried once the app has root; the report is made once all the same. A launch that was cut short
// before its jump step had no session: only step 1 runs, and Wi-Fi comes back whatever the option says (AfterLaunch has
// these rules). When the app is ended after the clean-up and before the report, step 0's output is still there
// (PREF_REPORT_DUE, keptOutput) and steps 3 to 5 run once more.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.File;
import java.io.IOException;
import java.io.StringReader;
import java.nio.charset.Charset;
import java.security.SecureRandom;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;

final class AfterReturn {
    static final String OPT_WIFI_RESTORE = "wifi_restore_after_return";
    static final String OPT_REPORT = "report_after_return";
    static final String OPT_AT_BOOT = "after_return_at_boot";
    static final String REPORTS = "reports";
    static final int KEEP = 5;
    static final String PREF_SEQ = "report_seq";
    // The last session's end, in words, for the Launch page.
    static final String PREF_LAST_RETURN = "last_return";
    // The clean-up is done but the report is not: the app was ended in between (after.sh's output is kept).
    static final String PREF_REPORT_DUE = "report_due";
    private static final int AFTER_MAX = 8 << 20;
    private static final Charset UTF8 = Charset.forName("UTF-8");

    private AfterReturn() {
    }

    // Whether a launch still waits for this job.
    static boolean isDue(SharedPreferences prefs) {
        return prefs.getBoolean(LaunchNote.PENDING, false) || prefs.getBoolean(PREF_REPORT_DUE, false);
    }

    // after.sh's output between the clean-up and the finished report (it holds the log as read, not yet redacted: it
    // stays in the app's private storage and goes when the report is done).
    static File keptOutput(Context ctx) {
        return new File(AppLog.dir(ctx.getFilesDir()), "after-return.txt");
    }

    // The whole job if a launch was armed; nothing otherwise, or while a launch or another root job runs (the note
    // stays: the next start of the app or the next launch does it).
    static void ifPending(Context ctx, Say out) {
        SharedPreferences prefs = Settings.prefs(ctx);
        // While a launch runs the note is that launch's own.
        if (!isDue(prefs) || Launcher.RUNNING.get()) {
            return;
        }
        String running = Jobs.begin("the clean-up after the last session");
        if (running != null) {
            out.say("after the launch: its clean-up waits: " + Jobs.busy(running));
            return;
        }
        try {
            // Looked at again as the only job: the one that just ended may have done it.
            if (prefs.getBoolean(LaunchNote.PENDING, false)) {
                afterLaunch(ctx, prefs, out);
            }
            if (prefs.getBoolean(PREF_REPORT_DUE, false)) {
                // The app ended before the report was done. The note goes first: one more try, not one at every start.
                prefs.edit().remove(PREF_REPORT_DUE).commit();
                byte[] kept = Bytes.file(keptOutput(ctx), AFTER_MAX * 2);
                if (kept != null) {
                    report(ctx, prefs, out, new String(kept, UTF8), null);
                }
            }
        } finally {
            Jobs.end();
        }
    }

    private static void afterLaunch(final Context ctx, final SharedPreferences prefs, final Say out) {
        final Launcher l = new Launcher(ctx, prefs, out);
        boolean clean = AfterLaunch.run(new LaunchNote(Settings.store(prefs)), prefs.getBoolean(OPT_WIFI_RESTORE, true),
                new AfterLaunch.Steps() {
                    // Before the clean-up, which removes the reader of Linux's log. Its sections give the reason now
                    // and the report below.
                    @Override
                    public String read() throws Exception {
                        String o = Su.capture(l.script("after.sh"), afterArgs(prefs), AFTER_MAX);
                        if (!o.contains("OQVR_REPORT_BEGIN ")) {
                            return null;
                        }
                        Bytes.store(keptOutput(ctx).getParentFile(), keptOutput(ctx).getName(), o.getBytes(UTF8));
                        prefs.edit().putBoolean(PREF_REPORT_DUE, true).commit();
                        return o;
                    }

                    @Override
                    public String cleanup(boolean restoreWifi) {
                        return l.cleanup(restoreWifi);
                    }

                    @Override
                    public void report(String after, String why) {
                        AfterReturn.report(ctx, prefs, out, after, why);
                    }
                }, out);
        if (clean) {
            // A settings change made while the launch was armed, written now.
            Settings.saveIfUnsaved(ctx, out);
        }
    }

    // What the session left, once the clean-up is done: the volume's check, why the session ended, the report. AFTER:
    // after.sh's output, or null with the reason in AFTERERROR.
    private static void report(Context ctx, SharedPreferences prefs, Say out, String after,
            String afterError) {
        // The volume went to Linux: its pin, extents and every canary read again through Android's filesystem.
        String volume = null;
        if (Volume.forLinux(prefs.getBoolean(Volume.OPT_FOR_LINUX, false))) {
            out.say("after the launch: checking the read-write volume");
            volume = "after the return: " + new Launcher(ctx, prefs, out).volume("check", null).summary();
            prefs.edit().putString(Volume.PREF_STATE, volume).commit();
        }
        try {
            if (after == null) {
                throw new IOException(afterError);
            }
            LinkedHashMap<String, String> sec = sections(after, prefs);
            String why = Report.screen(sec);
            prefs.edit().putString(PREF_LAST_RETURN, why).commit();
            out.say("last session ended: " + why);
            // How Linux left the volume (the init's close record), next to the check's result.
            Report.Why w = Report.why(sec);
            takePc(ctx, out, w.pc);
            String closed = w.volume;
            if (Volume.remembersFailure()) {
                String failed = Volume.failedAfter(prefs.getString(Volume.PREF_FAILED, null), w.volumeStage);
                prefs.edit().putString(Volume.PREF_FAILED, failed).commit();
            }
            if (volume != null && (closed != null || w.volumeStage != null)) {
                String words = (w.volumeStage != null ? Report.volumeStageWords(w.volumeStage) : "")
                        + (w.volumeStage != null && closed != null ? "; " : "")
                        + (closed != null ? Report.volumeWords(closed) : "");
                prefs.edit().putString(Volume.PREF_STATE, volume + "; " + words).commit();
                out.say("read-write volume: " + words);
            }
        } catch (Exception x) {
            out.say("last session ended: not read (" + Bytes.why(x) + ")");
        }
        if (prefs.getBoolean(OPT_REPORT, true)) {
            make(ctx, out, after);
        }
        prefs.edit().remove(PREF_REPORT_DUE).commit();
        keptOutput(ctx).delete();
    }

    // The PC set in Linux's system menu becomes the app's, unless it was changed here since. The address on the screen
    // only, as NetworkSection.sayPc.
    private static void takePc(Context ctx, Say out, String record) throws IOException {
        final String pc = PcAddress.take(Settings.userDir(ctx), record, new SecureRandom());
        if (pc == null) {
            return;
        }
        out.say("PC address: the one set in Linux's system menu");
        Screen.show("  PC address " + pc);
        Settings.save(ctx, out, false);
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.networks.showPc(pc);
            }
        });
    }

    // after.sh's arguments: `report`, and the sha256 of the launch's staged reader (marker_read.ko) while the
    // launch's files are there (LaunchNote.READER, from the prepare step's helpers fact).
    static String afterArgs(SharedPreferences prefs) {
        String r = prefs.getString(LaunchNote.READER, "");
        return r.matches("[0-9a-f]{64}") ? "report " + r : "report";
    }

    // after.sh's sections and the last launch's tag (Report.LAUNCH), which tells whether Linux's log is this launch's.
    static LinkedHashMap<String, String> sections(String after, SharedPreferences prefs) throws IOException {
        LinkedHashMap<String, String> sec = Report.parse(new StringReader(after));
        sec.put(Report.LAUNCH, prefs.getString(LaunchNote.ID, "") + "\n");
        return sec;
    }

    // The launch's work files in the app's own storage (the plan and the kept user files archive stay).
    static void removeWork(Context ctx) {
        File work = new File(ctx.getFilesDir(), "launch");
        File[] fs = work.listFiles();
        if (fs != null) {
            for (File f : fs) {
                if (!f.getName().equals("plan") && !UserFilesCache.kept(f.getName())) {
                    f.delete();
                }
            }
        }
    }

    // One report now ("Make a report"). A job of its own: after.sh loads the log reader a launch uses too.
    static void make(Context ctx, Say out) {
        String running = Jobs.begin("a report");
        if (running != null) {
            out.say("report: not made: " + Jobs.busy(running));
            return;
        }
        try {
            make(ctx, out, null);
        } finally {
            Jobs.end();
        }
    }

    // after: after.sh's output already read for this report, or null to run it now.
    private static void make(Context ctx, Say out, String after) {
        try {
            Launcher l = new Launcher(ctx, Settings.prefs(ctx), out);
            if (after == null) {
                after = Su.capture(l.script("after.sh"), afterArgs(Settings.prefs(ctx)), AFTER_MAX);
            }
            LinkedHashMap<String, String> sec = sections(after, Settings.prefs(ctx));
            String summary = Report.summary(sec);
            Collect c = scan(ctx, l);

            File files = ctx.getFilesDir();
            File userDir = new File(files, "oqvr-user");
            LinkedHashMap<String, String> e = new LinkedHashMap<String, String>();
            e.put("README", Report.readme(summary));
            e.put("summary", summary + "\n");
            for (Map.Entry<String, String> s : sec.entrySet()) {
                e.put(s.getKey(), s.getValue());
            }
            // The sessions' own logs, as Linux copied them to the read-write volume.
            if (Volume.forLinux(Settings.prefs(ctx).getBoolean(Volume.OPT_FOR_LINUX, false))) {
                out.say(SessionLogs.add(Launcher.volumeTool(ctx), e));
            }
            e.put("app-status", text(new File(AppLog.dir(files), AppLog.STATUS), AppLog.MAX * 2));
            e.put("launch-state", text(new File(AppLog.dir(files), AppLog.STATE), 65536));
            e.put("versions", versions(new Headset(ctx)) + beaconLines(ctx, c));
            e.put("collect", c.text());
            e.put("app", app(ctx, l));

            File dir = new File(AppLog.dir(files), REPORTS);
            if (!dir.isDirectory() && !dir.mkdirs()) {
                throw new IOException("cannot make the reports directory");
            }
            // The counter orders the reports (the clock does not: it starts again at every boot); saved before the
            // file is written, so a number is never used twice.
            SharedPreferences prefs = Settings.prefs(ctx);
            long seq = Report.next(dir.list(), prefs.getLong(PREF_SEQ, 0));
            prefs.edit().putLong(PREF_SEQ, seq).commit();
            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
            String fileName = Report.fileName(seq, stamp);
            String name = fileName.substring(0, fileName.length() - 4);
            byte[] zip = Report.zip(name, e, redact(prefs, userDir),
                    System.currentTimeMillis());
            File f = new File(dir, fileName);
            Bytes.store(dir, fileName, zip);
            prune(dir);
            out.say("report: " + summary);
            for (String w : c.warnings) {
                out.say("WARNING " + w);
            }
            out.say("report: " + f.getName() + " (" + zip.length + " bytes) kept in the app; \"Download report\" "
                    + "saves a copy you can take off the headset");
        } catch (Exception x) {
            out.say("report: not made (" + Bytes.why(x) + ")");
        }
    }

    // The report's redaction: the settings' secrets and names, and the names earlier settings had.
    private static Redact redact(SharedPreferences prefs, File userDir) {
        Set<String> had = prefs.getStringSet(Settings.PREF_NAMES, new TreeSet<String>());
        List<String> secrets = Report.secrets(userDir);
        secrets.addAll(Report.remembered(had, "n"));
        List<String> names = Report.names(userDir);
        names.addAll(Report.remembered(had, "w"));
        return new Redact(secrets, names);
    }

    // The firmware and calibration scan (collect.sh through su) against this build's known list and Bluetooth digests.
    static Collect scan(Context ctx, Launcher l) throws IOException, InterruptedException {
        String known;
        try {
            known = new String(Bytes.read(ctx.getAssets().open(Collect.KNOWN), 1 << 20), "UTF-8");
        } catch (IOException e) {
            known = null;        // a build without the list: the scan then only names what it finds
        }
        return Collect.of(Su.capture(l.script("collect.sh"), "scan", 1 << 20), Collect.known(known),
                Collect.btKnown(known));
    }

    // The report made last (by the counter in its name, never by its time: Report.seq).
    static File latest(Context ctx) {
        File dir = new File(AppLog.dir(ctx.getFilesDir()), REPORTS);
        List<String> l = Report.oldestFirst(dir.list());
        return l.isEmpty() ? null : new File(dir, l.get(l.size() - 1));
    }

    // A copy of the newest report in the app's folder on the shared storage (Android/data/<package>/files/), where
    // the user can take it off the headset; no storage permission needed.
    static File download(Context ctx) throws IOException {
        File f = latest(ctx);
        if (f == null) {
            throw new IOException("no report yet (\"Make a report\" makes one)");
        }
        File ext = ctx.getExternalFilesDir(null);
        if (ext == null) {
            throw new IOException("the shared storage is not available");
        }
        return Bytes.copy(f, ext);
    }

    // Every report, in the app and in its shared-storage folder.
    static int deleteAll(Context ctx) {
        int n = 0;
        for (File d : new File[] {new File(AppLog.dir(ctx.getFilesDir()), REPORTS), ctx.getExternalFilesDir(null)}) {
            File[] fs = d == null ? null : d.listFiles();
            for (int i = 0; fs != null && i < fs.length; i++) {
                if (fs[i].getName().startsWith("oqvr-report-") && fs[i].delete()) {
                    n++;
                }
            }
        }
        return n;
    }

    // The newest KEEP reports stay (by the counter, as latest).
    private static void prune(File dir) {
        List<String> l = Report.oldestFirst(dir.list());
        for (int i = 0; i < l.size() - KEEP; i++) {
            new File(dir, l.get(i)).delete();
        }
    }

    private static String text(File f, int max) {
        byte[] b = Bytes.file(f, max);
        return b == null ? "(none)\n" : new String(b, UTF8);
    }

    private static String versions(Headset h) {
        return "fingerprint " + Build.FINGERPRINT + "\nincremental " + Build.VERSION.INCREMENTAL + "\nkernel " + h.kernel
                + "\nproc_version_sha256 " + (h.procVersionSha.isEmpty() ? "-" : h.procVersionSha) + "\n"
                + h.buildLine() + "\n" + h.loaderLine() + "\nbeacon " + h.beacon()[1] + "\n";
    }

    // The beacon command form the last launch handed to Linux, and the headset MCU's firmware as Android keeps it (the
    // scan's mcu lines).
    private static String beaconLines(Context ctx, Collect c) {
        byte[] sent = Bytes.file(new File(new File(ctx.getFilesDir(), "oqvr-user"), "beacon"), 64);
        StringBuilder b = new StringBuilder("beacon_last_launch ")
                .append(sent == null ? "none" : new String(sent, UTF8).trim()).append('\n');
        for (String m : c.mcu) {
            b.append(m).append('\n');
        }
        return b.toString();
    }

    private static String app(Context ctx, Launcher l) {
        StringBuilder b = new StringBuilder();
        try {
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(),
                    PackageManager.GET_SIGNATURES);
            b.append("app ").append(pi.versionName).append(" (").append(pi.versionCode).append(")\n");
            b.append("signer ").append(Bytes.sha256(pi.signatures[0].toByteArray())).append('\n');
        } catch (Exception e) {
            b.append("app ?\n");
        }
        b.append("Android ").append(Build.VERSION.RELEASE).append(" (SDK ").append(Build.VERSION.SDK_INT)
                .append(")\n");
        try {
            Launcher.Entries ent = l.entries();
            for (Map.Entry<String, String> e : new TreeMap<String, String>(ent.sha).entrySet()) {
                b.append("entry ").append(e.getKey()).append(' ').append(ent.len.get(e.getKey())[0]).append(" B ")
                        .append(e.getValue()).append('\n');
            }
        } catch (IOException e) {
            b.append("entries: none in this build (no boot files)\n");
        }
        return b.toString();
    }
}
