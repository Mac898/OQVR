// SPDX-License-Identifier: GPL-3.0-or-later
//
// After the return to Android (at boot, BootReceiver; or when the app opens), once per launch that was armed:
//   1. `launch.sh cleanup [wifi-on]`: the staged loader files removed from /data/local/tmp, the wake lock dropped and
//      Android Wi-Fi turned back on if the launch turned it off (option "Restore Android Wi-Fi after the return");
//   2. the launch's work files in the app's storage removed (the settings archive with the Wi-Fi key, the password
//      hash and the SSH host key; the device tree; the manifest);
//   3. with "Give Linux the read-write volume" on: the volume checked again (oqvr-volume.bin check: pin, extents,
//      every canary), its result kept for the screen with how Linux left it (the init's `volume: ` pmsg record);
//   4. why the session ended (Report.why: the return's reason the init and its programs left in pstore, or the
//      kernel's panic or stall line), always: on the status area and kept for the Launch tab (PREF_LAST_RETURN);
//   5. if "Collect a report after the return" is on: the report (Report), kept in the app's private storage until the
//      user downloads or deletes it; its summary carries the same reason. Nothing is ever sent anywhere.
// The note that a launch was armed is cleared only when the clean-up succeeded, so a refused root grant at boot is
// retried when the app next opens.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.StringReader;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

final class AfterReturn {
    static final String OPT_WIFI_RESTORE = "wifi_restore_after_return";
    static final String OPT_REPORT = "report_after_return";
    static final String OPT_AT_BOOT = "after_return_at_boot";
    static final String REPORTS = "reports";
    static final int KEEP = 5;
    static final String PREF_SEQ = "report_seq";
    // The last session's end, in words, for the Launch tab.
    static final String PREF_LAST_RETURN = "last_return";
    private static final Object LOCK = new Object();

    private AfterReturn() {
    }

    // The whole job if a launch was armed; nothing otherwise.
    static void ifPending(Context ctx, Launcher.Say out) {
        synchronized (LOCK) {
            SharedPreferences prefs = ctx.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE);
            if (!prefs.getBoolean(Launcher.PREF_PENDING, false)) {
                return;
            }
            boolean wifi = prefs.getBoolean(OPT_WIFI_RESTORE, true);
            out.say("after the launch: removing its files" + (wifi ? ", Android Wi-Fi back on if it was on" : ""));
            Launcher l = new Launcher(ctx, prefs, out);
            boolean clean = l.cleanup(wifi);
            // The volume went to Linux: its pin, extents and every canary read again through Android's filesystem.
            String volume = null;
            if (prefs.getBoolean(Volume.OPT_FOR_LINUX, false)) {
                out.say("after the launch: checking the read-write volume");
                volume = "after the return: " + l.volume("check").summary();
                prefs.edit().putString(Volume.PREF_STATE, volume).commit();
            }
            // after.sh once: its sections give the reason now and the report below.
            String after = null;
            try {
                after = Root.capture(l.script("after.sh"), "report", 8 << 20);
                LinkedHashMap<String, String> sec = Report.parse(new StringReader(after));
                String why = Report.screen(sec);
                prefs.edit().putString(PREF_LAST_RETURN, why).commit();
                out.say("last session ended: " + why);
                // How Linux left the volume (the init's close record), next to the check's result.
                String closed = Report.why(sec).volume;
                if (volume != null && closed != null) {
                    String words = Report.volumeWords(closed);
                    prefs.edit().putString(Volume.PREF_STATE, volume + "; " + words).commit();
                    out.say("read-write volume: " + words);
                }
            } catch (Exception x) {
                out.say("last session ended: not read (" + x.getMessage() + ")");
            }
            if (prefs.getBoolean(OPT_REPORT, true)) {
                make(ctx, out, after);
            }
            if (!clean) {
                out.say("after the launch: clean-up not finished; it runs again when the app opens");
            }
        }
    }

    // The launch's work files in the app's own storage.
    static void removeWork(Context ctx) {
        File work = new File(ctx.getFilesDir(), "launch");
        File[] fs = work.listFiles();
        if (fs != null) {
            for (File f : fs) {
                if (!f.getName().equals("plan")) {
                    f.delete();
                }
            }
        }
    }

    // One report now (also from the "Make a report" button). Returns the file, or null.
    static File make(Context ctx, Launcher.Say out) {
        return make(ctx, out, null);
    }

    // after: after.sh's output already read for this report, or null to run it now.
    static File make(Context ctx, Launcher.Say out, String after) {
        try {
            Launcher l = new Launcher(ctx, ctx.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE), out);
            if (after == null) {
                after = Root.capture(l.script("after.sh"), "report", 8 << 20);
            }
            LinkedHashMap<String, String> sec = Report.parse(new StringReader(after));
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
            e.put("app-status", text(new File(AppLog.dir(files), AppLog.STATUS), AppLog.MAX * 2));
            e.put("launch-state", text(new File(AppLog.dir(files), AppLog.STATE), 65536));
            e.put("versions", versions(ctx));
            e.put("collect", c.text());
            e.put("app", app(ctx, l));

            File dir = new File(AppLog.dir(files), REPORTS);
            if (!dir.isDirectory() && !dir.mkdirs()) {
                throw new IOException("cannot make the reports directory");
            }
            // The counter orders the reports (the clock does not: it starts again at every boot); saved before the
            // file is written, so a number is never used twice.
            SharedPreferences prefs = ctx.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE);
            long seq = Report.next(dir.list(), prefs.getLong(PREF_SEQ, 0));
            prefs.edit().putLong(PREF_SEQ, seq).commit();
            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
            String fileName = Report.fileName(seq, stamp);
            String name = fileName.substring(0, fileName.length() - 4);
            byte[] zip = Report.zip(name, e, new Redact(Report.secrets(userDir)), System.currentTimeMillis());
            File f = new File(dir, fileName);
            FileOutputStream o = new FileOutputStream(f);
            try {
                o.write(zip);
            } finally {
                o.close();
            }
            prune(dir);
            out.say("report: " + summary);
            for (String w : c.warnings) {
                out.say("WARNING " + w);
            }
            out.say("report: " + f.getName() + " (" + zip.length + " bytes) kept in the app; \"Download report\" "
                    + "saves a copy you can take off the headset");
            return f;
        } catch (Exception x) {
            out.say("report: not made (" + x.getMessage() + ")");
            return null;
        }
    }

    // The firmware and calibration scan (collect.sh through su) against this build's known list and Bluetooth digests.
    static Collect scan(Context ctx, Launcher l) throws IOException, InterruptedException {
        String known = null;
        try {
            known = new String(Root.read(ctx.getAssets().open(Collect.KNOWN), 1 << 20), "UTF-8");
        } catch (IOException e) {
            known = null;
        }
        return Collect.of(Root.capture(l.script("collect.sh"), "scan", 1 << 20), Collect.known(known),
                Collect.btKnown(known));
    }

    // The report made last (by the counter in its name, never by its time: Report.seq).
    static File latest(Context ctx) {
        File dir = new File(AppLog.dir(ctx.getFilesDir()), REPORTS);
        java.util.List<String> l = Report.oldestFirst(dir.list());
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
        File to = new File(ext, f.getName());
        InputStream in = new FileInputStream(f);
        try {
            FileOutputStream o = new FileOutputStream(to);
            try {
                byte[] b = new byte[65536];
                int n;
                while ((n = in.read(b)) > 0) {
                    o.write(b, 0, n);
                }
            } finally {
                o.close();
            }
        } finally {
            in.close();
        }
        return to;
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
        java.util.List<String> l = Report.oldestFirst(dir.list());
        for (int i = 0; i < l.size() - KEEP; i++) {
            new File(dir, l.get(i)).delete();
        }
    }

    private static String text(File f, int max) {
        byte[] b = Report.bytes(f, max);
        return b == null ? "(none)\n" : new String(b, java.nio.charset.Charset.forName("UTF-8"));
    }

    static String versions(Context ctx) {
        String kernel = System.getProperty("os.version", "");
        String proc = "";
        try {
            proc = new String(Root.read(new FileInputStream("/proc/version"), 4096), "UTF-8");
        } catch (IOException e) {
            proc = "";
        }
        String json = "";
        try {
            json = new String(Root.read(ctx.getAssets().open("oqvr/versions.json"), 1 << 20), "UTF-8");
        } catch (IOException e) {
            json = "";
        }
        String map = "";
        try {
            map = new String(Root.read(ctx.getAssets().open(Launcher.LOADER_MAP), 1 << 20), "UTF-8");
        } catch (IOException e) {
            map = "";
        }
        String psha = proc.isEmpty() ? "" : Launcher.sha256(proc.getBytes());
        return "fingerprint " + Build.FINGERPRINT + "\nincremental " + Build.VERSION.INCREMENTAL + "\nkernel " + kernel
                + "\nproc_version_sha256 " + (proc.isEmpty() ? "-" : psha) + "\n"
                + Versions.check(json, Build.FINGERPRINT, Build.VERSION.INCREMENTAL, kernel, psha) + "\n"
                + Versions.loader(map, kernel, psha) + "\n";
    }

    private static String app(Context ctx, Launcher l) {
        StringBuilder b = new StringBuilder();
        try {
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(),
                    PackageManager.GET_SIGNATURES);
            b.append("app ").append(pi.versionName).append(" (").append(pi.versionCode).append(")\n");
            b.append("signer ").append(Launcher.sha256(pi.signatures[0].toByteArray())).append('\n');
        } catch (Exception e) {
            b.append("app ?\n");
        }
        b.append("Android ").append(Build.VERSION.RELEASE).append(" (SDK ").append(Build.VERSION.SDK_INT)
                .append(")\n");
        try {
            Launcher.Entries ent = l.entries();
            for (Map.Entry<String, String> e : new java.util.TreeMap<String, String>(ent.sha).entrySet()) {
                b.append("entry ").append(e.getKey()).append(' ').append(ent.len.get(e.getKey())[0]).append(" B ")
                        .append(e.getValue()).append('\n');
            }
        } catch (IOException e) {
            b.append("entries: none in this build (no boot files)\n");
        }
        return b.toString();
    }

    // Running a root script and reading its whole output.
    static final class Root {
        private Root() {
        }

        static String capture(File script, String args, int max) throws IOException, InterruptedException {
            ProcessBuilder pb = new ProcessBuilder("su", "-c", "sh " + script.getAbsolutePath() + " " + args);
            pb.redirectErrorStream(true);
            Process p = pb.start();
            p.getOutputStream().close();
            byte[] out = read(p.getInputStream(), max);
            p.waitFor();
            return new String(out, "UTF-8");
        }

        // At most max bytes (the rest is read and dropped, so the process can finish).
        static byte[] read(InputStream in, int max) throws IOException {
            try {
                ByteArrayOutputStream o = new ByteArrayOutputStream();
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) {
                    if (o.size() < max) {
                        o.write(buf, 0, Math.min(n, max - o.size()));
                    }
                }
                return o.toByteArray();
            } finally {
                in.close();
            }
        }
    }
}
