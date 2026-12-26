// SPDX-License-Identifier: GPL-3.0-or-later
//
// The launch's note and what follows it: a root script of the test's own prints what launch.sh would, and the note must
// stay exactly as long as something is not back; then what is done for a note left over. Prints PASS and exits 0, or
// names what failed.
package org.openquestvr.userspace;

import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public class LaunchTest {
    private static int fails;
    private static File dir;
    private static File script;

    private static void check(String what, boolean ok) {
        if (!ok) {
            fails++;
            System.out.println("FAIL " + what);
        }
    }

    // The app's preferences; FULL: nothing can be written.
    private static final class Kept implements LaunchNote.Store {
        final Map<String, Object> m = new HashMap<String, Object>();
        boolean full;

        @Override
        public boolean flag(String key) {
            return Boolean.TRUE.equals(m.get(key));
        }

        @Override
        public String text(String key) {
            return m.get(key) == null ? "" : (String) m.get(key);
        }

        @Override
        public boolean write(Map<String, Object> values) {
            if (!full) {
                m.putAll(values);
            }
            return !full;
        }
    }

    private static final class Lines implements Say {
        final StringBuilder b = new StringBuilder();

        @Override
        public void say(String line) {
            b.append(line).append('\n');
        }
    }

    private static LaunchScript script(LaunchNote note, Say out, String body) throws Exception {
        Files.write(script.toPath(), ("echo \"$*\" >> " + dir + "/args\n" + body + "\n").getBytes("UTF-8"));
        return new LaunchScript(script, note, out, new LaunchScript.Marks() {
            @Override
            public void mark(String step, long atMs) {
            }
        });
    }

    private static LaunchNote begun() {
        LaunchNote n = new LaunchNote(new Kept());
        n.begin("tag1");
        return n;
    }

    // The stop of one step, or null when it passed.
    private static Stop step(LaunchScript s, String verb) throws Exception {
        try {
            s.step(verb, dir);
            return null;
        } catch (Stop e) {
            return e;
        }
    }

    private static String args() throws Exception {
        List<String> l = Files.readAllLines(new File(dir, "args").toPath());
        return l.get(l.size() - 1);
    }

    public static void main(String[] a) throws Exception {
        dir = Files.createTempDirectory("oqvr-launch").toFile();
        script = new File(dir, "launch.sh");
        File su = new File(dir, "su");
        Files.write(su.toPath(), "#!/bin/sh\nexec sh -c \"$2\"\n".getBytes("UTF-8"));
        su.setExecutable(true);
        Su.program = su.getPath();
        note();
        steps();
        cleanups();
        after();
        System.out.println(fails == 0 ? "LaunchTest: PASS" : "LaunchTest: " + fails + " failed");
        System.exit(fails == 0 ? 0 : 1);
    }

    private static void note() {
        Kept k = new Kept();
        k.full = true;
        LaunchNote n = new LaunchNote(k);
        check("note: one that cannot be kept is no note", !n.begin("x") && !n.pending());
        k.full = false;
        n.begin("one");
        n.wifiWasOn();
        n.reported();
        check("note: before the jump step Linux never ran", n.pending() && n.neverJumped() && n.isWifiOff());
        n.jumping();
        check("note: from the jump step on it may have", !n.neverJumped());
        n.begin("two");
        check("note: a new launch starts with a new one", !n.isWifiOff() && !n.isReported() && n.neverJumped());
        n.done();
        check("note: the tag stays for the reports", !n.pending() && n.id().equals("two"));
        k.m.clear();
        k.m.put(LaunchNote.PENDING, true);
        check("note: an older version's, without a phase, may have run Linux", !n.neverJumped());
    }

    private static void steps() throws Exception {
        LaunchNote n = begun();
        Lines out = new Lines();
        LaunchScript s = script(n, out, "echo 'OQVR_FACT helpers g1 " + z(64, 'a') + " " + z(64, 'b') + "'\n"
                + "echo 'OQVR_FACT wifi_was_on 1'\necho 'OQVR_IONSEC 0x1-0x2'\necho 'OQVR_LAUNCH_END 0'");
        check("step: passed, its facts and ranges read", step(s, "prepare") == null && s.ionsec.size() == 1
                && n.readerSha().equals(z(64, 'b')));
        check("step: that Wi-Fi was on is in the note", n.isWifiOff() && n.pending());

        // Killed after the line: the restart's case. The note already has it.
        n = begun();
        Stop e = step(script(n, out, "echo 'OQVR_FACT wifi_was_on 1'\nkill -9 $$"), "prepare");
        check("step: cut short, Wi-Fi is noted all the same", e != null && e.step.equals("unfinished") && n.pending()
                && n.isWifiOff());

        n = begun();
        e = step(script(n, out, "echo 'OQVR_LAUNCH stop battery too low'\necho 'OQVR_LAUNCH_END 1'\nexit 1"), "prepare");
        check("step: a stop with everything back drops the note", e != null && e.step.equals("battery") && !n.pending());

        n = begun();
        e = step(script(n, out, "echo 'OQVR_LAUNCH stop battery too low'\necho 'OQVR_FACT undo_left Android Wi-Fi'\n"
                + "echo 'OQVR_LAUNCH_END 1'\nexit 1"), "prepare");
        check("step: a stop with something not back keeps it", e != null && e.step.equals("battery") && n.pending());

        n = begun();
        e = step(script(n, out, "echo 'OQVR_LAUNCH stop busy another step'\necho 'OQVR_LAUNCH_END 1'\nexit 1"), "prepare");
        check("step: another step at work keeps it", e != null && e.step.equals("busy") && n.pending());

        n = begun();
        n.jumping();
        e = step(script(n, out, "echo 'OQVR_LAUNCH stop display it did not sleep'\necho 'OQVR_FACT undo_left Wi-Fi'\n"
                + "echo 'OQVR_LAUNCH_END 1'\nexit 1"), "jump");
        check("step: a refused jump is no Linux session, whatever is not back", e != null && n.pending()
                && n.neverJumped());
        n = begun();
        n.jumping();
        step(script(n, out, "exit 1"), "jump");
        check("step: a jump that ended without a word may have been one", n.pending() && !n.neverJumped());

        e = step(script(new LaunchNote(new Kept()), out, "exit 1"), "check");
        check("step: su refused before anything began", e != null && e.step.equals("root"));
        check("stop: the clean-up's failure is said with it", e.and("wifi").getMessage().endsWith(": wifi")
                && e.and("wifi").step.equals("root") && e.and(null) == e);
    }

    private static void cleanups() throws Exception {
        LaunchNote n = begun();
        n.wifiWasOn();
        Lines out = new Lines();
        String why = script(n, out, "echo 'OQVR_FACT undo_left Android Wi-Fi (disabled)'\necho 'OQVR_LAUNCH_END 1'\n"
                + "exit 1").cleanup(true);
        check("cleanup: not all back: the note stays and the reason is given", why != null
                && why.contains("Android Wi-Fi") && n.pending() && n.isWifiOff());
        check("cleanup: asks for Wi-Fi by the note", args().equals("cleanup wifi-on"));
        why = script(n, out, "exit 1").cleanup(false);
        check("cleanup: the option off keeps Wi-Fi as it is", why != null && n.pending()
                && args().equals("cleanup wifi-keep"));
        why = script(n, out, "echo 'OQVR_LAUNCH_END 0'").cleanup(true);
        check("cleanup: all back: the note goes", why == null && !n.pending());
        why = script(n, out, "echo 'OQVR_LAUNCH_END 0'").cleanup(true);
        check("cleanup: without a note the script's own record decides", why == null && args().equals("cleanup"));
        script(n, out, "echo 'OQVR_FACT services_restored failed cam=stopped'\necho 'OQVR_LAUNCH_END 1'").cleanup(true);
        check("cleanup: a service that stays away is named", out.b.toString().contains("Android's cam did not start"));
    }

    // What after a launch was done, in order.
    private static final class Did implements AfterLaunch.Steps {
        final List<String> l = new ArrayList<String>();
        String failure;
        Exception read;

        @Override
        public String read() throws Exception {
            l.add("read");
            if (read != null) {
                throw read;
            }
            return "sections";
        }

        @Override
        public String cleanup(boolean restoreWifi) {
            l.add("cleanup " + restoreWifi);
            return failure;
        }

        @Override
        public void report(String after, String why) {
            l.add("report " + after);
        }
    }

    private static void did(String what, Did d, String... want) {
        check(what + ": " + d.l, d.l.equals(Arrays.asList(want)));
        d.l.clear();
    }

    private static void after() {
        Lines out = new Lines();
        LaunchNote n = begun();
        Did d = new Did();
        check("after: cut short, all back", AfterLaunch.run(n, false, d, out));
        did("after: cut short before the jump: no report, and Wi-Fi back whatever the option says", d, "cleanup true");

        n.jumping();
        check("after: a session, all back", AfterLaunch.run(n, false, d, out));
        did("after: a session: read, undone, reported", d, "read", "cleanup false", "report sections");

        d.failure = "Android Wi-Fi";
        check("after: not all back", !AfterLaunch.run(n, true, d, out));
        did("after: not all back: reported all the same", d, "read", "cleanup true", "report sections");
        AfterLaunch.run(n, true, d, out);
        did("after: the next try is the clean-up alone", d, "cleanup true");

        n.begin("tag2");
        n.jumping();
        d.read = new Su.NoSuException();
        check("after: no root yet", !AfterLaunch.run(n, true, d, out));
        did("after: no root yet: nothing else is tried", d, "read");
    }

    private static String z(int n, char c) {
        char[] s = new char[n];
        Arrays.fill(s, c);
        return new String(s);
    }
}
