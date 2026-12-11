// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Launch: the app's half (what needs no root) around the root script assets/oqvr/bin/launch.sh, run through
// Magisk's su in four steps:
//   1. the user's settings packed for Linux (UserBundle) and the plan written: where the boot files sit in the
//      installed APK (their lengths and sha256 are in the APK's own assets/oqvr/boot/entries.txt);
//   2. `launch.sh check`: root, Android's state, the battery, the loader's memory window, the installed APK, the
//      loader map (a kexec loader for this kernel);
//   3. `launch.sh prepare`: the same checks, the loader's self-check, Android Wi-Fi off, the quiesce, the boot
//      files copied out of the APK, the secure ION ranges; then here the APK's device tree with those ranges reserved (Fdt) and the userdata
//      handoff's manifest (LaunchManifest);
//   4. `launch.sh jump`: those files staged and checked, the display off, the loader. When the jump happens the
//      process never returns; when it returns, nothing was launched and the script has undone what it could.
// Every line the script prints goes to the live status area and the app's log (AppLog, kept across the jump for the
// report); the facts it reports go to the launch's state file. The app keeps a note that a launch was prepared, so
// after the return to Android (AfterReturn: at boot, or when the app opens) the staged files are removed, Wi-Fi is
// turned back on if the launch turned it off, and the report is made. A prepare or jump that ends without the
// script's END line (su refused or killed part-way) gets `launch.sh cleanup` at once; the note stays until a clean-up
// finished.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetFileDescriptor;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

final class Launcher {
    interface Say {
        void say(String line);
    }

    static final String ENTRIES = "oqvr/boot/entries.txt";
    static final String[] BOOT = {"oqvr/boot/kernel.img", "oqvr/boot/initramfs.img", "oqvr/boot/loader-params.txt",
        "oqvr/boot/loaders.txt"};
    // The loader map for the app's own version check (the root script reads loaders.txt, the same map in lines).
    static final String LOADER_MAP = "oqvr/boot/loaders.json";

    // Whether an entries.txt name is a kexec loader or a helper module the root script may stage: a loader per
    // Android kernel group under oqvr/boot/loaders/ (or the single oqvr/boot/quest_kexec.ko), and each group's
    // ion_secmap.ko and marker_read.ko under oqvr/boot/helpers/GROUP/ (or the single layout's top-level pair).
    static boolean loaderAsset(String a) {
        return a.equals("oqvr/boot/quest_kexec.ko") || a.equals("oqvr/boot/ion_secmap.ko")
                || a.equals("oqvr/boot/marker_read.ko")
                || a.matches("oqvr/boot/loaders/[A-Za-z0-9_.-]+\\.ko")
                || a.matches("oqvr/boot/helpers/[A-Za-z0-9_.-]+/(ion_secmap|marker_read)\\.ko");
    }

    // The boot files the plan names: the fixed ones, then every kexec loader and helper module the APK carries. The
    // root script picks a loader by the kernel's release and its self-check, and stages that group's helpers.
    static List<String> bootAssets(Entries ent) {
        List<String> l = new ArrayList<String>(Arrays.asList(BOOT));
        List<String> loaders = new ArrayList<String>();
        for (String a : ent.len.keySet()) {
            if (loaderAsset(a)) {
                loaders.add(a);
            }
        }
        Collections.sort(loaders);
        l.addAll(loaders);
        return l;
    }
    static final String DTB = "oqvr/boot/boot.dtb";
    static final String INITRAMFS = "oqvr/boot/initramfs.img";
    static final String PREF_PENDING = "launch_pending";
    static final String PREF_WIFI_WAS_ON = "launch_wifi_was_on";

    private final Context ctx;
    private final Say out;
    private final SharedPreferences prefs;
    private final Map<String, String> facts = new HashMap<String, String>();
    private final List<String> ionsec = new ArrayList<String>();
    // Whether the last root step printed its END line (false: su refused, or the script killed part-way).
    private boolean ended;

    Launcher(Context ctx, SharedPreferences prefs, Say out) {
        this.ctx = ctx;
        this.prefs = prefs;
        this.out = out;
    }

    // Whether this APK carries the boot files at all (a build without them is the app alone).
    static boolean available(Context ctx) {
        try {
            ctx.getAssets().open(ENTRIES).close();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    static final class Entries {
        int slot = -1;
        final Map<String, long[]> len = new HashMap<String, long[]>();
        final Map<String, String> sha = new HashMap<String, String>();
    }

    Entries entries() throws IOException {
        String text = new String(readAll(ctx.getAssets().open(ENTRIES), 1 << 16), "US-ASCII");
        String[] lines = text.split("\n");
        if (lines.length == 0 || !lines[0].equals("oqvr-boot-entries 1")) {
            throw new IOException("entries.txt has an unknown format");
        }
        Entries e = new Entries();
        for (String l : lines) {
            String[] w = l.trim().split(" +");
            if (w.length == 2 && w[0].equals("user_slot")) {
                e.slot = Integer.parseInt(w[1]);
            } else if (w.length == 4 && w[0].equals("file")) {
                e.len.put(w[1], new long[] {Long.parseLong(w[2])});
                e.sha.put(w[1], w[3]);
            }
        }
        if (e.slot <= 0) {
            throw new IOException("entries.txt names no user slot");
        }
        return e;
    }

    static final String FW_LIST = "oqvr/firmware.txt";
    // The loader's extra file as the handoff names it (the basename of the path launch.sh stages it at).
    static final String EXTRA_NAME = "qkx-user.cpio";

    // The sound setting Linux reads: speaker, headphone or off; anything else is the default, speaker.
    static String audioSetting(String v) {
        return "headphone".equals(v) || "off".equals(v) ? v : "speaker";
    }

    // The launch, from a background thread. Returns only when nothing was launched. usbShell: the Linux side's USB
    // debug shell (usb_shell in the settings); carryFiles: this headset's firmware and calibration go to Linux;
    // lobbyControllers: the lobby starts with the controllers (lobby_controllers on|off); lobby6dof: the lobby tracks
    // in 6DoF when Linux has this headset's checked calibration (lobby_6dof on|off); audio: the sound (speaker,
    // headphone or off); mic, haptics, proximity: the microphone, the controllers' vibration and the proximity
    // sensor's sleep (each on|off); volume: give Linux the read-write volume (`volume 1` in the plan). The streaming
    // client's
    // pairing key (WivrnKey) is made here once if there is none, so every launch carries the same key.
    void launch(File userDir, boolean lobby, boolean wifiOff, boolean usbShell, boolean carryFiles,
            boolean lobbyControllers, boolean lobby6dof, String audio, boolean mic, boolean haptics,
            boolean proximity, boolean volume) {
        File work = new File(ctx.getFilesDir(), "launch");
        boolean prepared = false;
        try {
            File script = script("launch.sh");
            if (!RootPassword.isSet(userDir)) {
                out.say("launch: stopped: no root password is set (set one above first)");
                return;
            }
            writeSmall(new File(userDir, "client"), lobby ? "lobby\n" : "none\n");
            writeSmall(new File(userDir, "usb_shell"), usbShell ? "on\n" : "off\n");
            writeSmall(new File(userDir, "lobby_controllers"), lobbyControllers ? "on\n" : "off\n");
            writeSmall(new File(userDir, "lobby_6dof"), lobby6dof ? "on\n" : "off\n");
            writeSmall(new File(userDir, "audio"), audioSetting(audio) + "\n");
            writeSmall(new File(userDir, "mic"), mic ? "on\n" : "off\n");
            writeSmall(new File(userDir, "haptics"), haptics ? "on\n" : "off\n");
            writeSmall(new File(userDir, "proximity"), proximity ? "on\n" : "off\n");
            if (WivrnKey.privateKey(Report.bytes(new File(userDir, WivrnKey.FILE), WivrnKey.BYTES)) == null) {
                SshSettings.store(userDir, WivrnKey.FILE, WivrnKey.newKeyFile(new java.security.SecureRandom()));
                out.say("launch: made the streaming pairing key (a PC pairs this headset once with a PIN)");
            }
            Entries ent = entries();
            if (!work.isDirectory() && !work.mkdirs()) {
                throw new IOException("cannot make the work directory");
            }
            for (File f : work.listFiles()) {
                f.delete();
            }
            byte[] user = UserBundle.build(userDir, ent.slot);
            writeBytes(new File(work, "user.gz"), user);
            // The fixed reserved-memory regions of the APK's device tree, for launch.sh's comparison with Android's.
            byte[] dtb0 = readAll(ctx.getAssets().open(DTB), 4 << 20);
            if (!sha256(dtb0).equals(ent.sha.get(DTB))) {
                throw new IOException("the APK's boot.dtb differs from entries.txt");
            }
            writeSmall(new File(work, "reserved.txt"), Fdt.parse(dtb0).reservedList());
            StringBuilder plan = new StringBuilder();
            plan.append("apk ").append(ctx.getApplicationInfo().sourceDir).append('\n');
            long[] eo = offset(ENTRIES, -1);
            plan.append("entries ").append(eo[0]).append(' ').append(eo[1]).append('\n');
            for (String a : bootAssets(ent)) {
                long[] len = ent.len.get(a);
                if (len == null) {
                    throw new IOException(a + " is not in entries.txt");
                }
                plan.append("file ").append(a).append(' ').append(offset(a, len[0])[0]).append('\n');
            }
            plan.append("wifi_off ").append(wifiOff ? 1 : 0).append('\n');
            plan.append("volume ").append(volume ? 1 : 0).append('\n');
            if (volume) {
                // launch.sh copies the tool next to it into root's staging directory and checks it there.
                script(Volume.TOOL);
            }
            writeSmall(new File(work, "plan"), plan.toString());

            out.say("launch: checks (root through Magisk)");
            int checked = su(script, "check " + work.getAbsolutePath());
            AppLog.state(ctx.getFilesDir(), facts, "check");
            if (checked != 0) {
                out.say("launch: stopped by a check; nothing was changed");
                return;
            }
            UserFiles.Result files = carryFiles ? userFiles(work) : null;
            if (!carryFiles) {
                out.say("launch: this headset's firmware and calibration stay on Android (option off)");
            }
            out.say("launch: preparing");
            prefs.edit().putBoolean(PREF_PENDING, true).putBoolean(PREF_WIFI_WAS_ON, false).commit();
            prepared = true;
            int rc = su(script, "prepare " + work.getAbsolutePath());
            AppLog.state(ctx.getFilesDir(), facts, "prepare");
            boolean wifiWasOn = "1".equals(facts.get("wifi_was_on"));
            prefs.edit().putBoolean(PREF_WIFI_WAS_ON, wifiWasOn).commit();
            if (!ended) {
                out.say("launch: the prepare step did not finish; cleaning up");
                cleanup(true);
                return;
            }
            if (rc != 0) {
                prefs.edit().putBoolean(PREF_PENDING, false).commit();
                out.say("launch: stopped while preparing; what could be undone was undone");
                return;
            }

            // The device tree: the APK's, checked, with the secure ranges reserved.
            Fdt fdt = Fdt.parse(dtb0);
            fdt.checkLaunchNodes(ent.len.get(INITRAMFS)[0] + ent.slot);
            Fdt.Joined joined = fdt.joinBlocks(Fdt.mergeRanges(ionsec));
            out.say("launch: " + joined.line());
            List<long[]> blocks = joined.blocks;
            fdt.addIonsec(blocks);
            byte[] dtb = fdt.toBytes();
            Fdt.parse(dtb).checkLaunchNodes(ent.len.get(INITRAMFS)[0] + ent.slot);
            writeBytes(new File(work, "boot.dtb"), dtb);
            out.say("launch: " + ionsec.size() + " secure ranges reserved as " + blocks.size() + " blocks");

            // The handoff's manifest: this APK, its root image and firmware list (in APK order), and the user's files.
            List<LaunchManifest.Entry> payloads = new ArrayList<LaunchManifest.Entry>();
            int images = 0;
            for (String a : ent.len.keySet()) {
                if (a.startsWith("qkx/") || a.equals(FW_LIST)) {
                    long len = ent.len.get(a)[0];
                    payloads.add(new LaunchManifest.Entry("assets/" + a, offset(a, len)[0], len, ent.sha.get(a)));
                    images += a.startsWith("qkx/") ? 1 : 0;
                }
            }
            if (images != 1) {
                throw new IOException("the APK carries " + images + " root images, not one");
            }
            java.util.Collections.sort(payloads, new java.util.Comparator<LaunchManifest.Entry>() {
                @Override
                public int compare(LaunchManifest.Entry x, LaunchManifest.Entry y) {
                    return x.offset < y.offset ? -1 : x.offset > y.offset ? 1 : 0;
                }
            });
            List<LaunchManifest.Extra> extras = new ArrayList<LaunchManifest.Extra>();
            if (files != null) {
                extras.add(new LaunchManifest.Extra(EXTRA_NAME, files.size, files.sha256));
            }
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(),
                    PackageManager.GET_SIGNATURES);
            String manifest = LaunchManifest.json(ctx.getPackageName(), pi.versionCode, pi.versionName,
                    sha256(pi.signatures[0].toByteArray()), Long.parseLong(fact("apk_size")), fact("apk_sha256"),
                    payloads, extras, new LaunchManifest.Settings(user.length, sha256(user)));
            writeBytes(new File(work, "manifest.json"), manifest.getBytes("UTF-8"));

            StringBuilder made = new StringBuilder();
            made.append("wifi_was_on ").append(wifiWasOn ? 1 : 0).append('\n');
            if (files != null) {
                made.append("made ").append(UserFiles.NAME).append(' ').append(files.size).append(' ')
                        .append(files.sha256).append('\n');
            }
            for (String n : new String[] {"boot.dtb", "manifest.json", "user.gz"}) {
                File f = new File(work, n);
                made.append("made ").append(n).append(' ').append(f.length()).append(' ')
                        .append(sha256(readAll(new java.io.FileInputStream(f), 4 << 20))).append('\n');
            }
            appendSmall(new File(work, "plan"), made.toString());

            AppLog.state(ctx.getFilesDir(), facts, "jump");
            out.say("launch: jumping. The display goes dark and Linux starts; hold the power key 3-6 s to return");
            rc = su(script, "jump " + work.getAbsolutePath());
            AppLog.state(ctx.getFilesDir(), facts, "returned");
            if (!ended) {
                out.say("launch: the jump step did not finish; cleaning up");
                cleanup(true);
                return;
            }
            prefs.edit().putBoolean(PREF_PENDING, false).commit();
            out.say("launch: did not happen (" + rc + "); see the lines above");
        } catch (Exception e) {
            out.say("launch: stopped: " + e.getMessage());
            if (prepared) {
                cleanup(true);
            }
        } finally {
            for (String n : new String[] {"user.gz", "boot.dtb", "manifest.json", "reserved.txt", UserFiles.NAME}) {
                new File(work, n).delete();
            }
        }
    }

    // This headset's firmware and calibration: userfiles.sh (root) copies them into files/collect, then they are
    // packed for the loader's extra file. Anything wrong here is a warning: the launch goes on without them (Linux
    // then uses what its image carries and says what is missing). Returns null when nothing is carried.
    private UserFiles.Result userFiles(File work) {
        File collect = new File(ctx.getFilesDir(), "collect");
        try {
            script("collect.sh");
            String o = AfterReturn.Root.capture(script("userfiles.sh"), "copy " + collect.getAbsolutePath() + " "
                    + android.os.Process.myUid(), 1 << 16);
            int skipped = 0;
            for (String l : o.split("\n")) {
                if (l.startsWith("OQVR_USERFILES copied ")) {
                    String[] w = l.split(" ");
                    out.say("files: copied " + w[2] + " firmware and " + (Integer.parseInt(w[3])
                            + Integer.parseInt(w[4])) + " calibration files (" + (Long.parseLong(w[5]) >> 10)
                            + " KiB)");
                } else if (l.startsWith("OQVR_USERFILES skip ") && skipped++ < 8) {
                    out.say("WARNING files: left out " + l.substring(20));
                } else if (l.startsWith("OQVR_USERFILES stop ") || l.startsWith("OQVR_USERFILES warn ")) {
                    out.say("WARNING files: " + l.substring(20));
                }
            }
            if (!o.contains("OQVR_USERFILES_END 0")) {
                out.say("WARNING files: the copy did not finish; Linux starts without this headset's own files");
                return null;
            }
            UserFiles.Result r = UserFiles.build(collect, new File(work, UserFiles.NAME));
            if (r == null) {
                out.say("WARNING files: none collected; Linux starts without this headset's own files");
            } else {
                out.say("files: " + r.files + " files packed for Linux (" + (r.size >> 10) + " KiB)");
            }
            return r;
        } catch (Exception e) {
            out.say("WARNING files: not carried (" + e.getMessage() + "); Linux starts without them");
            new File(work, UserFiles.NAME).delete();
            return null;
        }
    }

    // After a launch: the staged files removed, the wake lock dropped, the VR power manager's automation back on,
    // Android Wi-Fi back on if the launch turned it off (and restoreWifi), and the launch's work files in the app's
    // storage removed. The launch note is cleared only when the root script finished its clean-up with nothing left
    // behind (RC 0). Returns whether it did.
    boolean cleanup(boolean restoreWifi) {
        boolean wifi = restoreWifi && prefs.getBoolean(PREF_WIFI_WAS_ON, false);
        AfterReturn.removeWork(ctx);
        try {
            if (su(script("launch.sh"), "cleanup" + (wifi ? " wifi-on" : "")) != 0) {
                out.say("cleanup: the root script did not finish");
                return false;
            }
            prefs.edit().putBoolean(PREF_PENDING, false).putBoolean(PREF_WIFI_WAS_ON, false).commit();
            return true;
        } catch (Exception e) {
            out.say("cleanup: failed: " + e.getMessage());
            return false;
        }
    }

    private String fact(String k) throws IOException {
        String v = facts.get(k);
        if (v == null || v.isEmpty()) {
            throw new IOException("the script did not report " + k);
        }
        return v;
    }

    // An asset's place in the installed APK: {offset, length}. It must be stored (not compressed) and, when want is
    // given, of that length.
    private long[] offset(String asset, long want) throws IOException {
        AssetFileDescriptor fd = ctx.getAssets().openFd(asset);
        try {
            if (want >= 0 && fd.getLength() != want) {
                throw new IOException(asset + " is " + fd.getLength() + " bytes, entries.txt says " + want);
            }
            return new long[] {fd.getStartOffset(), fd.getLength()};
        } finally {
            fd.close();
        }
    }

    // One of the APK's root scripts (launch.sh, after.sh, collect.sh) copied to the app's files to run with sh;
    // checked against entries.txt when the build has boot files.
    File script(String name) throws IOException {
        File bin = new File(ctx.getFilesDir(), "bin");
        if (!bin.isDirectory() && !bin.mkdirs()) {
            throw new IOException("cannot make " + bin);
        }
        File f = new File(bin, name);
        byte[] s = readAll(ctx.getAssets().open("oqvr/bin/" + name), 1 << 20);
        if (available(ctx) && !sha256(s).equals(entries().sha.get("oqvr/bin/" + name))) {
            throw new IOException("the APK's " + name + " differs from entries.txt");
        }
        writeBytes(f, s);
        return f;
    }

    // The volume tool through su (create MIB, check, delete): every line to the status area as it comes.
    Volume.Result volume(String args) {
        Volume.Result r = new Volume.Result();
        try {
            File tool = script(Volume.TOOL);
            if (!tool.setExecutable(true, true)) {
                throw new IOException("cannot mark the volume tool executable");
            }
            ProcessBuilder pb = new ProcessBuilder("su", "-c", tool.getAbsolutePath() + " " + args);
            pb.redirectErrorStream(true);
            Process p;
            try {
                p = pb.start();
            } catch (IOException e) {
                throw new IOException("no su on this headset: root through Magisk is required");
            }
            p.getOutputStream().close();
            BufferedReader in = new BufferedReader(new InputStreamReader(p.getInputStream(), "UTF-8"));
            String line;
            while ((line = in.readLine()) != null) {
                String s = Volume.line(r, line);
                if (s != null) {
                    out.say(s);
                }
            }
            p.waitFor();
        } catch (Exception e) {
            out.say("STOP volume: " + e.getMessage());
        }
        return r;
    }

    // One root step: every line goes to the status area (protocol lines in short form). Returns the script's result;
    // `ended` says whether its END line came.
    private int su(File script, String args) throws IOException, InterruptedException {
        ended = false;
        ProcessBuilder pb = new ProcessBuilder("su", "-c", "sh " + script.getAbsolutePath() + " " + args);
        pb.redirectErrorStream(true);
        Process p;
        try {
            p = pb.start();
        } catch (IOException e) {
            throw new IOException("no su on this headset: root through Magisk is required to launch");
        }
        p.getOutputStream().close();
        BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), "UTF-8"));
        int end = -1;
        String line;
        while ((line = r.readLine()) != null) {
            if (line.startsWith("OQVR_LAUNCH_END ")) {
                end = Integer.parseInt(line.substring(16).trim());
            } else if (line.startsWith("OQVR_LAUNCH ")) {
                String[] w = line.split(" ", 4);
                String level = w.length > 1 ? w[1] : "";
                String tag = level.equals("stop") ? "STOP " : level.equals("warn") ? "WARNING " : "";
                out.say(tag + (w.length > 2 ? w[2] : "") + ": " + (w.length > 3 ? w[3] : ""));
            } else if (line.startsWith("OQVR_FACT ")) {
                String[] w = line.split(" ", 3);
                if (w.length == 3) {
                    facts.put(w[1], w[2]);
                    if (w[1].equals("battery") || w[1].equals("kernel") || w[1].equals("loader")) {
                        out.say(w[1] + ": " + w[2]);
                    }
                }
            } else if (line.startsWith("OQVR_IONSEC ")) {
                ionsec.add(line.substring(12).trim());
            } else if (!line.trim().isEmpty()) {
                out.say("  " + line);
            }
        }
        int rc = p.waitFor();
        ended = end >= 0;
        if (end < 0) {
            out.say("STOP root: su refused or failed (exit " + rc + "): root through Magisk is required to launch; "
                    + "allow this app in Magisk and try again");
        }
        return end >= 0 ? end : (rc == 0 ? 1 : rc);
    }

    static String sha256(byte[] b) {
        try {
            byte[] d = MessageDigest.getInstance("SHA-256").digest(b);
            StringBuilder s = new StringBuilder();
            for (byte x : d) {
                s.append(String.format(Locale.ROOT, "%02x", x & 0xff));
            }
            return s.toString();
        } catch (Exception e) {
            return "";
        }
    }

    private static byte[] readAll(InputStream in, int limit) throws IOException {
        try {
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) {
                o.write(buf, 0, n);
                if (o.size() > limit) {
                    throw new IOException("a file is larger than expected");
                }
            }
            return o.toByteArray();
        } finally {
            in.close();
        }
    }

    // App-private files: readable and writable by this app only.
    private static void writeBytes(File f, byte[] b) throws IOException {
        File tmp = new File(f.getPath() + ".new");
        FileOutputStream o = new FileOutputStream(tmp);
        try {
            tmp.setReadable(false, false);
            tmp.setWritable(false, false);
            tmp.setReadable(true, true);
            tmp.setWritable(true, true);
            o.write(b);
            o.getFD().sync();
        } finally {
            o.close();
        }
        if (!tmp.renameTo(f)) {
            tmp.delete();
            throw new IOException("cannot write " + f.getName());
        }
    }

    private static void writeSmall(File f, String s) throws IOException {
        File d = f.getParentFile();
        if (!d.isDirectory() && !d.mkdirs()) {
            throw new IOException("cannot make " + d.getName());
        }
        writeBytes(f, s.getBytes("UTF-8"));
    }

    private static void appendSmall(File f, String s) throws IOException {
        byte[] old = readAll(new java.io.FileInputStream(f), 1 << 16);
        byte[] add = s.getBytes("UTF-8");
        byte[] all = new byte[old.length + add.length];
        System.arraycopy(old, 0, all, 0, old.length);
        System.arraycopy(add, 0, all, old.length, add.length);
        writeBytes(f, all);
    }
}
