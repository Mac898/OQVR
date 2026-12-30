// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Launch: the app's half (what needs no root) around the root script assets/oqvr/bin/launch.sh, run through
// su in four steps:
//   1. the user's settings (LaunchOptions, and what is kept) packed for Linux (UserBundle) and the plan written: where
//      the boot files sit in the installed APK (their lengths and sha256 are in the APK's own
//      assets/oqvr/boot/entries.txt);
//   2. `launch.sh check`: root, Android's state, the battery, the loader's memory window, the installed APK, the
//      loader map (a kexec loader for this kernel);
//   3. `launch.sh prepare`: the same checks, the loader's self-check, Android Wi-Fi off, the quiesce, the boot
//      files copied out of the APK, the secure ION ranges; then here the APK's device tree with those ranges reserved
//      (Fdt) and the userdata handoff's manifest (LaunchManifest);
//   4. `launch.sh jump`: those files staged and checked, the display off, the loader. When the jump happens the
//      process never returns; when it returns, nothing was launched and the script has undone what it could.
// Every line the script prints goes to the live status area and the app's log (AppLog, kept across the jump for the
// report); the facts it reports go to the launch's state file. Each step's time goes there too (LaunchTimes: the app's
// marks and the script's). The user's files are packed once and kept while they stay the same (UserFilesCache). The
// app keeps a note of the launch (LaunchNote), so after the return to Android (AfterReturn: at boot, or when the app
// opens) what the launch changed is undone and the report is made. A prepare or jump that ends without the script's END
// line (su refused or killed part-way, or no answer in time) gets `launch.sh cleanup` at once; the note stays until the
// script says that everything is back (LaunchScript). Every way a launch can end without a jump is a Stop, which the
// screen shows with what to do.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetFileDescriptor;
import android.os.SystemClock;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.Charset;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TimeZone;
import java.util.concurrent.atomic.AtomicBoolean;

final class Launcher {
    static final String ENTRIES = "oqvr/boot/entries.txt";
    static final String[] BOOT = {"oqvr/boot/kernel.img", "oqvr/boot/initramfs.img", "oqvr/boot/loader-params.txt",
        "oqvr/boot/loaders.txt"};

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

    // Whether the app is running a launch now (from its start to its return or stop): no settings save or storage
    // delete runs meanwhile (Settings).
    static final AtomicBoolean RUNNING = new AtomicBoolean();
    private static final Object SCRIPTS = new Object();

    private final Context ctx;
    private final File work;
    private final Say out;
    private final SharedPreferences prefs;
    private final LaunchNote note;
    // launch.sh for this launch or clean-up, and what it reported (made at its first use).
    private LaunchScript script;
    // The launch's timing marks (null outside a launch).
    private LaunchTimes times;
    // Whether the launch's note is this launch's to clean up.
    private boolean noted;

    Launcher(Context ctx, SharedPreferences prefs, Say out) {
        this.ctx = ctx;
        this.prefs = prefs;
        this.out = out;
        note = new LaunchNote(Settings.store(prefs));
        work = new File(ctx.getFilesDir(), "launch");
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

        long length(String asset) throws IOException {
            long[] l = len.get(asset);
            if (l == null) {
                throw new IOException(asset + " is not in entries.txt");
            }
            return l[0];
        }
    }

    Entries entries() throws IOException {
        return entries(ctx);
    }

    static Entries entries(Context ctx) throws IOException {
        String text = new String(Bytes.read(ctx.getAssets().open(ENTRIES), 1 << 16), "US-ASCII");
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

    // The launch, from a background thread, with the user's settings in USERDIR. Returns only when nothing was
    // launched, with the reason; whatever the launch had changed is undone by then, or the reason says that it is not:
    // the note stays then and the clean-up runs again (AfterReturn.ifPending).
    Stop launch(File userDir, LaunchOptions options) {
        // An earlier launch's clean-up and report first: this launch would write over what they need, and its Wi-Fi note.
        AfterReturn.ifPending(ctx, out);
        String running = Jobs.begin("a launch");
        if (running != null) {
            return stopped(new Stop("busy", Jobs.busy(running)));
        }
        RUNNING.set(true);
        times = new LaunchTimes(SystemClock.elapsedRealtime());
        try {
            run(userDir, options);
            return stopped(new Stop("app", "the launch ended without a reason"));
        } catch (Exception e) {
            return stopped(Stop.of(e).and(noted && note.pending() ? cleanup(true) : null));
        } finally {
            // The user files archive stays for the next launch (UserFilesCache).
            for (String n : new String[] {"user.gz", "boot.dtb", "manifest.json", "reserved.txt"}) {
                new File(work, n).delete();
            }
            times = null;
            RUNNING.set(false);
            Jobs.end();
        }
    }

    private Stop stopped(Stop s) {
        out.say("launch: stopped: " + s.getMessage());
        return s;
    }

    // The steps in order; every way out is an exception.
    private void run(File userDir, LaunchOptions options) throws Exception {
        mark("start");
        if (note.pending()) {
            throw new Stop("cleanup", "the last launch's clean-up has not finished");
        }
        // OPTIONS came from the app's copy: settings that only now replaced it are for the user to see first.
        if (Settings.late(ctx, out)) {
            MainActivity.settingsLoaded();
            throw new Stop("settings", SettingsStore.REPLACED);
        }
        if (!RootPassword.isSet(userDir)) {
            throw new Stop("password", "no root password is set");
        }
        // A volume Linux could not mount last time: refused here, with nothing changed.
        String failed = Volume.remembersFailure()
                ? Volume.failedRefusal(prefs.getString(Volume.PREF_FAILED, null)) : null;
        if (failed != null) {
            throw new Stop("volume", failed);
        }
        writeSettings(userDir, options);
        Entries ent = entries();
        clearWork();
        String launchId = newLaunchId(new SecureRandom());
        Bytes.store(userDir, "launch_id", ascii(launchId + "\n"));
        PcAddress.needMark(userDir, new SecureRandom());
        Bytes.store(userDir, UtcOffset.FILE, ascii(UtcOffset.text(TimeZone.getDefault(), System.currentTimeMillis())));
        byte[] user = UserBundle.build(userDir, ent.slot);
        Bytes.store(work, "user.gz", user);
        // The fixed reserved-memory regions of the APK's device tree, for launch.sh's comparison with Android's.
        byte[] apkDtb = asset(DTB, 4 << 20);
        if (!Bytes.sha256(apkDtb).equals(ent.sha.get(DTB))) {
            throw new IOException("the APK's boot.dtb differs from entries.txt");
        }
        Bytes.store(work, "reserved.txt", ascii(Fdt.parse(apkDtb).reservedList()));
        String plan = plan(ent, options);
        Bytes.store(work, "plan", ascii(plan));
        // launch.sh copies the tool next to it into root's staging directory and checks it there. Every launch needs it:
        // without a volume of its own too, a launch must not start while one is still being written.
        script(Volume.TOOL);
        script = launchScript();
        mark("settings");

        out.say("launch: checks (through su)");
        step("check");
        UserFiles.Result files = options.carryFiles ? userFiles() : null;
        if (!options.carryFiles) {
            out.say("launch: this headset's firmware and calibration stay on Android (option off)");
        }

        out.say("launch: preparing");
        // Without this note a launch cut short would never be cleaned up: no launch when it cannot be kept.
        if (!note.begin(launchId)) {
            throw new Stop("space", NOTE_LOST);
        }
        noted = true;
        step("prepare");
        byte[] dtb = launchDtb(apkDtb, ent);
        Bytes.store(work, "boot.dtb", dtb);
        // What this device tree keeps out of Linux's reach: jump lists the secure ranges again and compares.
        Bytes.store(work, "reserved.txt", ascii(Fdt.parse(dtb).reservedList()));
        mark("memblock");
        boolean addon = options.addon && "1".equals(script.facts.get("addon_ok"));
        Bytes.store(work, "manifest.json", manifest(ent, files, addon, user).getBytes("UTF-8"));
        Bytes.store(work, "plan", ascii(plan + madeLines(files, addon)));
        mark("manifest");

        out.say("launch: jumping. The display goes dark and Linux starts; hold the power key 3-6 s to return");
        AppLog.state(ctx.getFilesDir(), script.facts, "jump");
        if (!note.jumping()) {
            throw new Stop("space", NOTE_LOST);
        }
        step("jump");
    }

    private static final String NOTE_LOST = "the note that a launch is under way could not be written to the app's "
            + "storage";

    // One root step. Returns only when it passed; `jump` never does.
    private void step(String verb) throws Exception {
        try {
            script.step(verb, work);
        } finally {
            // Also after a step that was given up: what it had reported by then is what the report needs.
            AppLog.state(ctx.getFilesDir(), script.facts, verb.equals("jump") ? "returned" : verb);
            mark(verb);
        }
    }

    private LaunchScript launchScript() throws IOException {
        return new LaunchScript(script("launch.sh"), note, out, new LaunchScript.Marks() {
            @Override
            public void mark(String step, long atMs) {
                if (times != null) {
                    out.say(times.mark(step, atMs));
                }
            }
        });
    }

    // The options and what the app itself knows, as the settings files Linux reads.
    private void writeSettings(File userDir, LaunchOptions options) throws Exception {
        for (Map.Entry<String, String> f : options.files().entrySet()) {
            Bytes.store(userDir, f.getKey(), ascii(f.getValue()));
        }
        // The syncboss MCU's beacon command form, by this Quest OS build (the rule in versions.json).
        String[] beacon = new Headset(ctx).beacon();
        Bytes.store(userDir, "beacon", ascii(beacon[0] + "\n"));
        out.say("launch: controller link: beacon form " + beacon[1]);
        writeWifiCountry(userDir, options.wifiCountry());
        // The streaming client's pairing key, made once: every launch carries the same one.
        if (WivrnKey.privateKey(Bytes.file(new File(userDir, WivrnKey.FILE), WivrnKey.BYTES)) == null) {
            Bytes.store(userDir, WivrnKey.FILE, WivrnKey.newKeyFile(new SecureRandom()));
            out.say("launch: made the streaming pairing key (a PC pairs this headset once with a PIN)");
            // Kept with the settings now, before anything is staged.
            Settings.save(ctx, out, true);
        }
    }

    // The country for Linux's Wi-Fi: the one TYPED in the app, else Android's (asked before the launch turns its Wi-Fi
    // off), else no file: the chip's own default. Never a reason not to launch.
    private void writeWifiCountry(File userDir, String typed) throws IOException, InterruptedException {
        String country = typed;
        String from = "set in the app";
        if (country == null && WifiCredential.isSet(userDir)) {
            from = "Android's";
            try {
                country = WifiCountry.android(Su.capture(script("wifinets.sh"), "country", 4096));
            } catch (IOException e) {
                out.say("launch: Wi-Fi country: Android's not read (" + Bytes.why(e) + ")");
            }
        }
        if (country != null) {
            Bytes.store(userDir, WifiCountry.KEY, ascii(country + "\n"));
            out.say("launch: Wi-Fi country: " + country + " (" + from + ")");
            return;
        }
        File old = new File(userDir, WifiCountry.KEY);
        if (old.exists() && !old.delete()) {
            throw new IOException("the last launch's " + WifiCountry.KEY + " could not be removed");
        }
        if (WifiCredential.isSet(userDir)) {
            out.say("launch: Wi-Fi country: none known, the Wi-Fi chip's own default applies");
        }
    }

    // An earlier launch's files in the work directory go; the kept user files archive stays (UserFilesCache).
    private void clearWork() {
        File[] old = work.listFiles();
        for (int i = 0; old != null && i < old.length; i++) {
            if (!UserFilesCache.kept(old[i].getName())) {
                old[i].delete();
            }
        }
    }

    // The plan for launch.sh (its header says what each line means), up to what prepare finds out.
    private String plan(Entries ent, LaunchOptions options) throws IOException {
        StringBuilder plan = new StringBuilder();
        plan.append("apk ").append(ctx.getApplicationInfo().sourceDir).append('\n');
        plan.append("app ").append(android.os.Process.myPid()).append('\n');
        long[] eo = offset(ENTRIES, -1);
        plan.append("entries ").append(eo[0]).append(' ').append(eo[1]).append('\n');
        for (String a : bootAssets(ent)) {
            plan.append("file ").append(a).append(' ').append(offset(a, ent.length(a))[0]).append('\n');
        }
        plan.append("wifi_off ").append(options.wifiOff ? 1 : 0).append('\n');
        plan.append("volume ").append(options.volume ? 1 : 0).append('\n');
        if (options.volume && Volume.REQUIRED) {
            plan.append("volume_required ").append(Volume.LAUNCH_MIN_MIB).append('\n');
        }
        return plan.append("addon ").append(options.addon ? 1 : 0).append('\n').toString();
    }

    // The APK's device tree with the secure ranges reserved, the battery pack's age, this headset's display panel
    // (launch.sh reads its name, and before the jump checks the panel in the finished file against it) and, for a
    // storage chip that needs it, the power cycle at its start.
    private byte[] launchDtb(byte[] apkDtb, Entries ent) throws IOException, Stop {
        long initrd = ent.length(INITRAMFS) + ent.slot;
        Fdt fdt = Fdt.parse(apkDtb);
        fdt.checkLaunchNodes(initrd);
        Fdt.Joined joined;
        try {
            joined = fdt.joinBlocks(Fdt.mergeRanges(script.ionsec));
        } catch (Fdt.NoRoomException e) {
            throw new Stop("memory", "Android's secure part (protected graphics and video) holds memory in too many "
                    + "places or where Linux needs it (" + e.getMessage() + "). Linux was not started and nothing was "
                    + "changed");
        }
        out.say("launch: " + joined.line());
        fdt.addIonsec(joined.blocks);
        boolean aged = fdt.setPackAge(script.facts.get("pack_age"));
        out.say("launch: battery pack: " + script.facts.get("pack_state") + ": " + Fdt.PACK_AGE
                + (aged ? " added" : " not added") + " to the device tree");
        fdt.setPanel(fact("panel_dt"));
        out.say("launch: display panel: " + script.facts.get("panel") + ": " + fact("panel_dt") + " in the device tree");
        if ("1".equals(script.facts.get("storage_power_cycle"))) {
            out.say("launch: storage chip needs a power cycle: " + Fdt.POWER_CYCLE
                    + (fdt.setStoragePowerCycle() ? " added" : " not added") + " to the device tree");
        }
        byte[] dtb = fdt.toBytes();
        Fdt.parse(dtb).checkLaunchNodes(initrd);
        out.say("launch: " + script.ionsec.size() + " secure ranges reserved as " + joined.blocks.size() + " blocks");
        return dtb;
    }

    // The handoff's manifest: this APK, its root image and firmware list (in APK order), the user's files, the add-on
    // image as prepare checked it (the loader maps it after the user's files) and the settings archive USER.
    private String manifest(Entries ent, UserFiles.Result files, boolean addon, byte[] user) throws Exception {
        List<LaunchManifest.Entry> payloads = new ArrayList<LaunchManifest.Entry>();
        int images = 0;
        for (String a : ent.len.keySet()) {
            if (a.startsWith("qkx/") || a.equals(FW_LIST)) {
                long len = ent.length(a);
                payloads.add(new LaunchManifest.Entry("assets/" + a, offset(a, len)[0], len, ent.sha.get(a)));
                images += a.startsWith("qkx/") ? 1 : 0;
            }
        }
        if (images != 1) {
            throw new IOException("the APK carries " + images + " root images, not one");
        }
        Collections.sort(payloads, new Comparator<LaunchManifest.Entry>() {
            @Override
            public int compare(LaunchManifest.Entry x, LaunchManifest.Entry y) {
                return x.offset < y.offset ? -1 : x.offset > y.offset ? 1 : 0;
            }
        });
        List<LaunchManifest.Extra> extras = new ArrayList<LaunchManifest.Extra>();
        if (files != null) {
            extras.add(new LaunchManifest.Extra(EXTRA_NAME, files.size, files.sha256));
        }
        if (addon) {
            extras.add(new LaunchManifest.Extra(Volume.ADDON_NAME, Long.parseLong(fact("addon_size")),
                    fact("addon_sha256")));
        }
        PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), PackageManager.GET_SIGNATURES);
        return LaunchManifest.json(ctx.getPackageName(), pi.versionCode, pi.versionName,
                Bytes.sha256(pi.signatures[0].toByteArray()), Long.parseLong(fact("apk_size")), fact("apk_sha256"),
                payloads, extras, new LaunchManifest.Settings(user.length, Bytes.sha256(user)));
    }

    // The plan's lines about the files made since prepare, which jump checks its copies against.
    private String madeLines(UserFiles.Result files, boolean addon) throws IOException {
        StringBuilder made = new StringBuilder("wifi_was_on ").append(note.isWifiOff() ? 1 : 0).append('\n');
        if (files != null) {
            made.append("made ").append(UserFiles.NAME).append(' ').append(files.size).append(' ')
                    .append(files.sha256).append('\n');
        }
        if (addon) {
            made.append("made ").append(Volume.ADDON_NAME).append(' ').append(fact("addon_size")).append(' ')
                    .append(fact("addon_sha256")).append('\n');
        }
        for (String n : new String[] {"boot.dtb", "manifest.json", "user.gz", "reserved.txt"}) {
            byte[] b = Bytes.read(new FileInputStream(new File(work, n)), 4 << 20);
            made.append("made ").append(n).append(' ').append(b.length).append(' ').append(Bytes.sha256(b))
                    .append('\n');
        }
        return made.toString();
    }

    // A timing mark of the app's own (the clock of launch.sh's marks).
    private void mark(String step) {
        if (times != null) {
            out.say(times.mark(step, SystemClock.elapsedRealtime()));
        }
    }

    // This headset's firmware and calibration: userfiles.sh (root) copies them into files/collect, then they are
    // packed for the loader's extra file. The archive is kept in the work directory with the list of its inputs
    // (UserFilesCache); when the kept archive is this APK's, userfiles.sh is asked to compare first, and when nothing
    // changed the kept archive is used again (its sha256 checked) without a copy or a pack. Anything wrong here is a
    // warning: the launch goes on without them (Linux then uses what its image carries and says what is missing).
    // Returns null when nothing is carried.
    private UserFiles.Result userFiles() {
        File collect = new File(ctx.getFilesDir(), "collect");
        String apkSha = script.facts.get("apk_sha256");
        try {
            script("collect.sh");
            boolean cached = apkSha != null && UserFilesCache.usable(work, apkSha);
            String o = copyFiles(collect, cached);
            if (o == null) {
                return null;
            }
            if (o.contains("\nOQVR_USERFILES same ") || o.startsWith("OQVR_USERFILES same ")) {
                mark("collect");
                UserFiles.Result r = UserFilesCache.reuse(work, apkSha);
                if (r != null) {
                    mark("pack");
                    out.say("files: unchanged since the last launch: " + r.files + " files (" + (r.size >> 10)
                            + " KiB) used again, sha256 " + r.sha256.substring(0, 16) + " checked");
                    compareFirmware(new File(work, UserFilesCache.INPUTS));
                    return r;
                }
                out.say("WARNING files: the kept archive did not pass its check; collecting again");
                o = copyFiles(collect, false);
                if (o == null) {
                    return null;
                }
            }
            mark("collect");
            UserFilesCache.drop(work);
            UserFiles.Result r = UserFiles.build(collect, new File(work, UserFiles.NAME));
            mark("pack");
            if (r == null) {
                out.say("WARNING files: none collected; Linux starts without this headset's own files");
            } else {
                out.say("files: " + r.files + " files packed for Linux (" + (r.size >> 10) + " KiB)");
                compareFirmware(new File(collect, "inputs"));
                try {
                    UserFilesCache.store(work, apkSha == null ? "" : apkSha, new File(collect, "inputs"), r);
                    removeTree(collect);
                } catch (IOException e) {
                    out.say("WARNING files: not kept for the next launch (" + Bytes.why(e) + ")");
                    new File(work, UserFilesCache.RECORD).delete();
                }
            }
            return r;
        } catch (Exception e) {
            out.say("WARNING files: not carried (" + Bytes.why(e) + "); Linux starts without them");
            UserFilesCache.drop(work);
            return null;
        }
    }

    // The carried firmware (userfiles.sh's list of it) against the versions this build was tested with: a warning per
    // part in another version, never a stop.
    private void compareFirmware(File inputs) {
        try {
            String known = new String(asset(Collect.KNOWN, 1 << 20), "UTF-8");
            String list = new String(Bytes.read(new java.io.FileInputStream(inputs), 1 << 20), "UTF-8");
            for (String w : Collect.carried(list, Collect.known(known), Collect.btKnown(known))) {
                out.say("WARNING files: " + w);
            }
        } catch (IOException e) {
            out.say("files: firmware versions not compared (" + Bytes.why(e) + ")");
        }
    }

    // userfiles.sh copy (with `same` when a kept archive could be used): its lines said; its output, or null when it
    // did not finish (a warning said).
    private String copyFiles(File collect, boolean same) throws Exception {
        String o = Su.capture(script("userfiles.sh"), "copy " + collect.getAbsolutePath() + " "
                + android.os.Process.myUid() + (same ? " same" : ""), 1 << 16);
        int skipped = 0;
        for (String l : o.split("\n")) {
            if (l.startsWith("OQVR_USERFILES copied ") || l.startsWith("OQVR_USERFILES same ")) {
                String[] w = l.split(" ");
                out.say("files: " + (w[1].equals("same") ? "found the same " : "copied ") + w[2] + " firmware and "
                        + (Integer.parseInt(w[3]) + Integer.parseInt(w[4])) + " calibration files ("
                        + (Long.parseLong(w[5]) >> 10) + " KiB)");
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
        return o;
    }

    // The copies in files/collect once they are packed (the app's own files; the archive holds them now). A link is
    // removed, never followed.
    private static void removeTree(File f) {
        try {
            File real = new File(f.getParentFile().getCanonicalFile(), f.getName());
            File[] kids = f.getCanonicalFile().equals(real) ? f.listFiles() : null;
            if (kids != null) {
                for (File k : kids) {
                    removeTree(k);
                }
            }
        } catch (IOException e) {
            // removed below as far as it goes
        }
        f.delete();
    }

    // What a launch changed put back (launch.sh cleanup; Android's Wi-Fi only with restoreWifi), and the launch's work
    // files in the app's storage removed. Returns null when all of it is back, else why not: the note then stays. Only
    // from a job of its own (Jobs) or from the launch that made the files.
    String cleanup(boolean restoreWifi) {
        AfterReturn.removeWork(ctx);
        String why;
        try {
            if (script == null) {
                script = launchScript();
            }
            why = script.cleanup(restoreWifi);
        } catch (IOException e) {
            why = Bytes.why(e);
        }
        if (why != null) {
            out.say("cleanup: not finished: " + why);
        }
        return why;
    }

    // A new launch tag: 16 random bytes as 32 lowercase hex digits.
    static String newLaunchId(java.util.Random rnd) {
        byte[] b = new byte[16];
        rnd.nextBytes(b);
        return Bytes.hex(b);
    }

    private String fact(String k) throws IOException {
        String v = script.facts.get(k);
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
    // checked against entries.txt when the build has boot files. A copy that is right already stays as it is, and one
    // caller at a time makes one: two jobs starting together must never run each other's half-written script.
    static File script(Context ctx, String name) throws IOException {
        synchronized (SCRIPTS) {
            byte[] s = Bytes.read(ctx.getAssets().open("oqvr/bin/" + name), 1 << 20);
            if (available(ctx) && !Bytes.sha256(s).equals(entries(ctx).sha.get("oqvr/bin/" + name))) {
                throw new IOException("the APK's " + name + " differs from entries.txt");
            }
            File bin = new File(ctx.getFilesDir(), "bin");
            File f = new File(bin, name);
            byte[] have = Bytes.file(f, 1 << 20);
            if (have == null || !Arrays.equals(have, s)) {
                Bytes.store(bin, name, s);
            }
            return f;
        }
    }

    File script(String name) throws IOException {
        return script(ctx, name);
    }

    // The volume tool, ready to run.
    static File volumeTool(Context ctx) throws IOException {
        File tool = script(ctx, Volume.TOOL);
        if (!tool.setExecutable(true, true)) {
            throw new IOException("cannot mark the volume tool executable");
        }
        return tool;
    }

    // The volume tool through su (create MIB follow, check, delete): every line to the status area as it comes;
    // PROGRESS (or null) gets a followed create's progress.
    Volume.Result volume(String args, final Say progress) {
        final Volume.Result r = new Volume.Result();
        try {
            Su.run(volumeTool(ctx).getAbsolutePath() + " " + args, null, Su.TOOL_MS, new Su.Lines() {
                @Override
                public void line(String line) {
                    String s = Volume.line(r, line);
                    if (s != null) {
                        out.say(s);
                    } else if (progress != null && line.startsWith("OQVR_VOLUME_FACT written ")) {
                        String p = Volume.progress(r);
                        if (p != null) {
                            progress.say(p);
                        }
                    }
                }
            });
        } catch (Exception e) {
            r.stop = Bytes.why(e);
            out.say("STOP volume: " + r.stop);
        }
        return r;
    }

    private byte[] asset(String name, int max) throws IOException {
        return Bytes.read(ctx.getAssets().open(name), max);
    }

    private static byte[] ascii(String s) {
        return s.getBytes(Charset.forName("US-ASCII"));
    }
}
