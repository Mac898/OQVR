// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the app's jobs rest on: the root runner (with a stand-in su), the add-on image's copies, one job at a time, the status text, the file
// writer, the launch options and the words for each stop. Prints PASS and exits 0, or names what failed.
package org.openquestvr.userspace;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public class JobTest {
    private static int fails;

    private static void check(String what, boolean ok) {
        if (!ok) {
            fails++;
            System.out.println("FAIL " + what);
        }
    }

    public static void main(String[] a) throws Exception {
        File dir = Files.createTempDirectory("oqvr-job").toFile();
        su(dir);
        stage(dir);
        jobs();
        status();
        bytes(dir);
        options();
        refusals();
        System.out.println(fails == 0 ? "JobTest: PASS" : "JobTest: " + fails + " failed");
        System.exit(fails == 0 ? 0 : 1);
    }

    private static void su(File dir) throws Exception {
        File su = new File(dir, "su");
        Files.write(su.toPath(), "#!/bin/sh\n[ \"$1\" = -c ] || exit 99\nexec sh -c \"$2\"\n".getBytes("UTF-8"));
        su.setExecutable(true);
        Su.program = su.getPath();
        final List<String> got = new ArrayList<String>();
        Su.Lines keep = new Su.Lines() {
            @Override
            public void line(String line) {
                got.add(line);
            }
        };
        int rc = Su.run("echo one; echo two >&2; printf 'cr\\rx\\nlast'; exit 3", null, 10000, keep);
        check("su: the exit status", rc == 3);
        check("su: both streams, split at newlines only, the last line without one", got.size() == 4
                && got.contains("one") && got.contains("two") && got.contains("cr\rx") && got.get(3).equals("last"));
        check("su: input", Su.capture("cat", "a\nb\n".getBytes("UTF-8"), 100, 10000).equals("a\nb\n"));
        check("su: input nobody reads", Su.run("exit 0", new byte[1 << 20], 10000, keep) == 0);
        check("su: output beyond the most is dropped", Su.capture("i=0; while [ $i -lt 2000 ]; do echo 0123456789; "
                + "i=$((i + 1)); done", null, 100, 10000).length() < 120);

        long t = System.nanoTime();
        boolean timeout = false;
        got.clear();
        try {
            Su.run("echo before; sleep 20", null, 500, keep);
        } catch (Su.TimeoutException e) {
            timeout = true;
        }
        check("su: a silent command is given up", timeout && System.nanoTime() - t < 10000000000L);
        check("su: its lines so far are there", got.size() == 1 && got.get(0).equals("before"));
        check("su: a command that keeps talking is not given up",
                Su.run("for i in 1 2 3 4 5 6; do echo $i; sleep 0.2; done", null, 800, keep) == 0);

        // Given up, the command finds nobody reading: what launch.sh stops on.
        File mark = new File(dir, "stopped");
        try {
            Su.run("trap '' PIPE TERM; echo x; sleep 1.5; for i in 1 2 3 4 5 6 7 8; do echo y 2>/dev/null || { : > "
                    + mark.getPath() + "; exit 1; }; sleep 0.3; done", null, 300, keep);
        } catch (Su.TimeoutException e) {
            // meant
        }
        for (int i = 0; i < 80 && !mark.exists(); i++) {
            Thread.sleep(100);
        }
        check("su: a command given up sees its output closed", mark.exists());

        Su.program = new File(dir, "none").getPath();
        boolean none = false;
        try {
            Su.run("id", null, 1000, keep);
        } catch (Su.NoSuException e) {
            none = true;
        }
        check("su: none on the headset", none);
    }

    // The copies for the volume tool's import: whole, private, never over someone else's, and all removed again.
    private static void stage(File dir) throws Exception {
        Su.program = new File(dir, "su").getPath();         // su()'s
        File image = new File(dir, "image");
        File sha = new File(dir, "sha");
        Files.write(image.toPath(), new byte[100000]);
        Files.write(sha.toPath(), "0123  x\n".getBytes("UTF-8"));
        AddonStage.pushed = new File(dir, "pushed.sqfs").getPath();
        AddonStage.unfinished = new File(dir, "addon.new").getPath();
        File to = new File(AddonStage.pushed);
        File toSha = new File(AddonStage.pushed + ".sha256");
        AddonStage.put(image, sha);
        check("stage: both files are there", to.length() == 100000 && toSha.length() == sha.length());
        check("stage: root's only", Files.getPosixFilePermissions(to.toPath()).size() == 2);
        String why = "";
        try {
            AddonStage.put(image, sha);
        } catch (ImportRefused e) {
            why = e.getMessage();
        }
        check("stage: a pushed image is not replaced", why.contains(AddonStage.pushed) && to.length() == 100000);
        Files.write(new File(AddonStage.unfinished).toPath(), new byte[10]);
        check("stage: all removed", AddonStage.remove() && !to.exists() && !toSha.exists()
                && !new File(AddonStage.unfinished).exists() && image.exists());
        check("stage: nothing to remove", AddonStage.remove());
        Files.createSymbolicLink(toSha.toPath(), image.toPath());
        why = "";
        try {
            AddonStage.put(image, sha);
        } catch (ImportRefused e) {
            why = e.getMessage();
        }
        check("stage: a link in the way", why.contains(".sha256") && image.length() == 100000);
        AddonStage.remove();
        why = "";
        try {
            AddonStage.put(new File(dir, "gone"), sha);
        } catch (ImportRefused e) {
            why = "refused";
        } catch (IOException e) {
            why = e.getMessage();
        }
        check("stage: a failed copy says so", why.contains("could not be copied"));
        AddonStage.remove();
    }

    private static void jobs() {
        check("jobs: the first may run", Jobs.begin("a launch") == null && "a launch".equals(Jobs.running()));
        String other = Jobs.begin("a report");
        check("jobs: a second is told what runs", "a launch".equals(other) && Jobs.busy(other).contains("a launch"));
        Jobs.end();
        check("jobs: free again", Jobs.running() == null && Jobs.begin("a report") == null);
        Jobs.end();
    }

    private static void status() {
        StatusLines s = new StatusLines(8);
        boolean trimmed = false;
        for (int i = 0; i < 9; i++) {
            trimmed = s.add("line" + i);
        }
        check("status: the oldest lines go, the newest stay", trimmed && !s.text().contains("line0")
                && s.text().endsWith("line7\nline8\n"));
    }

    private static void bytes(File dir) throws Exception {
        File d = new File(dir, "new/dir");
        Bytes.store(d, "f", new byte[] {1, 2});
        Bytes.store(d, "f", new byte[] {3});
        byte[] b = Bytes.read(new FileInputStream(new File(d, "f")), 10);
        check("store: replaced, nothing else left", b.length == 1 && b[0] == 3 && d.list().length == 1);
        check("store: the owner's only", Files.getPosixFilePermissions(new File(d, "f").toPath()).size() == 2);
        boolean refused = false;
        try {
            Bytes.read(new ByteArrayInputStream(new byte[11]), 10);
        } catch (IOException e) {
            refused = true;
        }
        check("read: larger than the most", refused);
        check("why: an exception without words still says something", !Bytes.why(new IOException()).contains("null"));
        check("full: known through its cause", Bytes.full(new IOException("x", new IOException(
                "write failed: ENOSPC (No space left on device)"))) && !Bytes.full(new IOException("x")));
    }

    private static void options() {
        Map<String, Object> p = new HashMap<String, Object>();
        LaunchOptions o = new LaunchOptions(p);
        Map<String, String> f = o.files();
        check("options: the defaults", o.wifiOff && o.carryFiles && !o.addon && f.get("client").equals("lobby\n")
                && f.get("usb_shell").equals("off\n") && f.get("mic").equals("on\n") && f.get("audio").equals("speaker\n")
                && f.get("bluetooth").equals("last\n"));
        check("options: the stream's settings start off", f.get("stream_low_delay").equals("off\n")
                && f.get("stream_decode_guard").equals("off\n") && f.get("stream_detail").equals("100\n")
                && f.get("wifi_power_save").equals("auto\n"));
        check("options: Linux always uses the storage, or returns", f.get("volume_mount").equals("on return\n"));
        check("options: no country typed", o.wifiCountry() == null);
        p.put("wifi_country", "JP");
        p.put("stream_decode_guard", true);
        p.put("stream_detail", "140");
        p.put("wifi_power_save", "on");
        p.put("lobby_autostart", false);
        p.put("usb_debug_shell", true);
        p.put("audio", "headphone");
        p.put("bluetooth", "nonsense");
        p.put("addon_for_linux", true);
        o = new LaunchOptions(p);
        f = o.files();
        check("options: what the user set", o.addon && f.get("client").equals("none\n") && f.get("usb_shell").equals("on\n")
                && f.get("audio").equals("headphone\n") && f.get("bluetooth").equals("last\n")
                && f.get("stream_decode_guard").equals("on\n") && f.get("stream_detail").equals("140\n")
                && f.get("wifi_power_save").equals("on\n")
                && "JP".equals(o.wifiCountry()));
        check("country: typed", WifiCountry.typed(" gb ").equals("GB") && WifiCountry.typed("").isEmpty());
        boolean refused = false;
        try {
            WifiCountry.typed("UK");
        } catch (IllegalArgumentException e) {
            refused = true;
        }
        check("country: not a country's code", refused);
        check("country: Android's", "FR".equals(WifiCountry.android("OQVR_WIFI country FR\nOQVR_WIFI_END 0\n"))
                && WifiCountry.android("OQVR_WIFI_END 0\n") == null
                && WifiCountry.android("OQVR_WIFI country XX\n") == null);
    }

    // Every step a launch can stop at has words of its own.
    private static void refusals() {
        String other = SelfCheck.refusal("no such step", "x")[0];
        for (String s : new String[] {"root", "battery", "display", "password", "space", "busy", "cleanup", "timeout",
            "unfinished", "app", "volume", "stage", "restart", "creating", "memory"}) {
            check("refusal: " + s, !SelfCheck.refusal(s, "x")[0].equals(other));
        }
    }
}
