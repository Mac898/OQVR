// SPDX-License-Identifier: GPL-3.0-or-later
//
// The read-write volume's pure parts: the size the user types (whole GiB), the battery rule for a create, and the
// reading of the volume tool's output (assets/oqvr/bin/oqvr-volume.bin, volume/oqvr-volume.c: `OQVR_VOLUME
// info|ok|stop TEXT`, `OQVR_VOLUME_FACT KEY VALUE`, last `OQVR_VOLUME_END RC`) into status lines and one summary.
// With REQUIRED also the first run's: the sizes offered, why one cannot be made, a create's progress and why a launch
// is refused. Launcher runs the tool through su; MainActivity shows the screen.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class Volume {
    static final String TOOL = "oqvr-volume.bin";
    static final String OPT_FOR_LINUX = "volume_for_linux";
    static final String WARNING = "Linux then writes to this file on Android's storage itself. A fault could damage "
            + "Android's data and at worst need a factory reset: back up first. Only the Quest OS kernel "
            + "4.19.325-cip124-st8 has been tested.";
    static final String PREF_STATE = "volume_state";
    // The read-only add-on image (oqvr-volume addon-import | addon-check | addon-delete): the launch option, the last
    // result, the file's name in the handoff, and the two files the user pushes for an import.
    static final String OPT_ADDON = "addon_for_linux";
    static final String PREF_ADDON_STATE = "addon_state";
    static final String ADDON_NAME = "addon.sqfs";
    static final String ADDON_PUSHED = "/data/local/tmp/oqvr-addon.sqfs";
    // Whether the user may choose the size (MIN_GIB to MAX_GIB). Off: the app makes DEFAULT_GIB volumes only. A volume
    // of another size that is already there is checked, launched and deleted as before.
    static final boolean SIZE_CHOICE = false;
    static final int DEFAULT_GIB = 10;
    static final int MIN_GIB = SIZE_CHOICE ? 1 : DEFAULT_GIB;
    // At most the tool's VOL_MAX_BYTES (volume/volume.h, 48 GiB). Every GiB adds 0.1 to 0.4 s to a boot, while the
    // kernel checks the volume (scaled from a 64 MiB one): 5 to 16 s at 40 GiB.
    static final int MAX_GIB = SIZE_CHOICE ? 40 : DEFAULT_GIB;
    // A create writes the whole volume to userdata: only at this battery level or more.
    static final int MIN_BATTERY = 25;

    // Whether a launch needs the volume. Off: the volume is an option (OPT_FOR_LINUX) and a launch without a usable
    // one goes on in RAM. On: the Launch tab offers to make one, and without a usable one the app and launch.sh
    // refuse the launch.
    static final boolean REQUIRED = false;
    // The smallest volume a launch that needs one accepts (launch.sh gets it as `volume_required`): the smallest
    // size the first run offers, which holds SteamVR, Steam and their state (about 8.3 GiB). A smaller one fills up,
    // and what Linux's programs then write is lost.
    static final int LAUNCH_MIN_MIB = 10240;
    // What Linux does when a launch that needs the volume cannot mount it (damaged): true returns to Android with the
    // reason, false goes on in RAM for that session. Only with REQUIRED.
    static final boolean RETURN_IF_NOT_MOUNTED = true;
    // Why Linux last returned without mounting the volume (AfterReturn, from Linux's own record). While it is there a
    // launch is refused in Android: it would most likely return the same way. It goes when the user asks to try the
    // volume again, when Linux next mounts it, or when the volume is gone.
    static final String PREF_FAILED = "volume_failed";
    // The sizes the first run offers, in GiB, and what each holds (CHOICE_NAME, in the same order).
    static final int[] CHOICE_GIB = SIZE_CHOICE ? new int[] {10, MAX_GIB} : new int[] {DEFAULT_GIB};
    static final String[] CHOICE_NAME = {"SteamVR and Steam", "Steam and large apps"};

    private Volume() {
    }

    // The tool's size argument (MiB) for a typed number of GiB; null if it is not a whole number in range.
    static String sizeMib(String gib) {
        String t = gib == null ? "" : gib.trim();
        if (!t.matches("[0-9]{1,3}")) {
            return null;
        }
        int g = Integer.parseInt(t);
        return g < MIN_GIB || g > MAX_GIB ? null : Integer.toString(g * 1024);
    }

    // Whether the launch gives Linux the volume: always when it needs it, else the user's option.
    static boolean forLinux(boolean option) {
        return REQUIRED || option;
    }

    // Whether a volume Linux could not mount stops the next launch.
    static boolean remembersFailure() {
        return REQUIRED && RETURN_IF_NOT_MOUNTED;
    }

    // PREF_FAILED after a session: BEFORE, and stage 2's volume line STAGE (Report.Why.volumeStage, null: the log has
    // none). Null: no failure to remember. A log without the line proves nothing and changes nothing.
    static String failedAfter(String before, String stage) {
        if (stage == null || !(stage.equals("ok") || stage.startsWith("ok ") || stage.startsWith("FAIL"))) {
            return before;
        }
        if (!stage.startsWith("FAIL")) {
            return null;
        }
        String why = stage.substring(4).trim();
        why = why.startsWith("RAM only: ") ? why.substring(10) : why;
        return why.isEmpty() ? "no reason in the log" : why;
    }

    // Why a launch is refused while PREF_FAILED says WHY (null: it is not).
    static String failedRefusal(String why) {
        return why == null ? null : "In the last launch Linux could not use the volume and returned: " + why + ". "
                + "Another launch would most likely end the same way. Press \"Try the volume again\" on the Launch tab "
                + "to allow one more, or delete the volume on the Linux tab (what Linux kept on it is lost) and create "
                + "a new one";
    }

    // The setting volume_mount for Linux: `on` or `off`, and after `on` the word `return` when Linux is to return to
    // Android if it cannot mount the volume.
    static String mountSetting(boolean volume, boolean required, boolean returnIfNot) {
        return (volume ? "on" + (required && returnIfNot ? " return" : "") : "off") + "\n";
    }

    // The size argument for a typed number of GiB when a launch needs MINMIB: null if not a whole number in range.
    static String sizeMib(String gib, int minMib) {
        String m = sizeMib(gib);
        return m == null || Integer.parseInt(m) < minMib ? null : m;
    }

    static String gib(long bytes) {
        return SettingsStore.size(bytes);
    }

    private static long number(Result r, String key) {
        return Storage.number(r.facts.get(key));
    }

    // Whether a create still writes, by the tool's `state` (also one whose app is gone).
    static boolean beingMade(Result state) {
        return "running".equals(state.facts.get("unfinished"));
    }

    // Why the app's storage cannot be deleted now, from the tool's `state`, or null: a create would go on writing to a
    // file without a name.
    static String storageRefusal(Result state) {
        return beingMade(state) ? "A volume is being made: try again when it is done" : null;
    }

    // Why a volume of GIB cannot be made now, from the tool's `state` (null: it can): one is there, one is being
    // made, or it does not fit. The tool checks all of it again.
    static String choiceRefusal(Result state, int gib) {
        String u = state.facts.get("unfinished");
        long free = number(state, "free");
        long keep = number(state, "keep");
        long reclaim = number(state, "reclaim");
        if (!state.passed() || u == null || free < 0 || keep < 0 || reclaim < 0) {
            return "the volume's place did not pass its check (" + state.summary() + ")";
        }
        if (beingMade(state)) {
            return "a volume is being made already: wait until it is done";
        }
        String why = createRefusal(state);
        if (why != null) {
            return why;
        }
        long need = (long) gib << 30;
        if (free + reclaim - keep < need) {
            return "needs " + gib(need) + " and " + gib(keep) + " must stay free for Android; " + gib(free + reclaim)
                    + " free";
        }
        return null;
    }

    // Why a launch that needs a volume of MINMIB or more is refused, from the tool's `state` (null: go on; launch.sh
    // then checks the volume's contents): what was found, what is needed, what to do.
    static String launchRefusal(Result state, int minMib) {
        String needs = "Linux needs a read-write volume of " + gib((long) minMib << 20) + " or more";
        if (!state.passed()) {
            return "The volume's place did not pass its check: " + state.summary() + ". " + needs
                    + ". Allow this app in your root tool, or restart the headset, then press Check again";
        }
        String u = state.facts.get("unfinished");
        if (beingMade(state)) {
            return "The volume is still being made. " + needs + ". Launch when it is done";
        }
        String v = state.facts.get("volume");
        if ("none".equals(v)) {
            return ("leftover".equals(u) ? "Only an unfinished volume is there (its create was cut short; "
                    + gib(Math.max(number(state, "reclaim"), 0)) + " of storage). " + needs + ". Choose a size on the "
                    + "Launch tab: the create removes the unfinished one and starts again"
                    : "No volume is there. " + needs + ". Choose a size on the Launch tab to create it");
        }
        long size = number(state, "volume_size");
        if (!"there".equals(v) || size < 0) {
            return "The check did not say whether a volume is there. " + needs + ". Press Check again";
        }
        if (size < (long) minMib << 20) {
            return "The volume is " + gib(size) + ". " + needs + ". Delete it on the Linux tab (what Linux kept on it "
                    + "is lost), then create a new one";
        }
        return null;
    }

    // A followed create's progress from its facts so far (`groups`, `written`), or null before the first.
    static String progress(Result r) {
        long all = number(r, "groups");
        long done = number(r, "written");
        if (all <= 0 || done < 0 || done > all) {
            return null;
        }
        return done == all ? "written; saving it to the storage and checking it"
                : done * 100 / all + " % written (" + gib(done << 21) + " of " + gib(all << 21) + ")";
    }

    // Why a create may not start at this battery level (percent, -1 unknown), or null when it may.
    static String batteryRefusal(int pct) {
        if (pct < 0) {
            return "battery level unknown: a create needs " + MIN_BATTERY + " % or more";
        }
        return pct < MIN_BATTERY ? "battery at " + pct + " %: a create needs " + MIN_BATTERY + " % or more" : null;
    }

    // What a probe (read only) says about the volume's file: "a 12 GiB volume is there", "no volume", or null when
    // the probe did not pass or gave no `volume` fact.
    static String presence(Result probe) {
        if (!probe.passed()) {
            return null;
        }
        String v = probe.facts.get("volume");
        if ("none".equals(v)) {
            return "no volume";
        }
        if (!"there".equals(v)) {
            return null;
        }
        String b = probe.facts.get("volume_size");
        long bytes = -1;
        try {
            bytes = b == null ? -1 : Long.parseLong(b);
        } catch (NumberFormatException e) {
            bytes = -1;
        }
        if (bytes < 0) {
            return "a volume is there";
        }
        long mib = bytes >> 20;
        return "a " + (mib % 1024 == 0 ? (mib / 1024) + " GiB" : mib + " MiB") + " volume is there";
    }

    // Why the app does not offer a create after this probe, or null when it may (the tool refuses a second volume
    // too; the app asks first so that the user is never asked to confirm a create that cannot happen).
    static String createRefusal(Result probe) {
        if (!probe.passed()) {
            return "the volume's place did not pass its check (" + probe.summary() + ")";
        }
        String p = presence(probe);
        if (p == null) {
            return "the check did not say whether a volume is there";
        }
        return p.equals("no volume") ? null : p + ": delete it first to make a new one";
    }

    static final class Result {
        int end = -1;
        String stop;
        String ok;
        final List<String> lines = new ArrayList<String>();
        final Map<String, String> facts = new LinkedHashMap<String, String>();

        boolean passed() {
            return end == 0;
        }

        // One line for the screen: what the tool last said, or why it gave no result.
        String summary() {
            if (end < 0) {
                return "no result (" + (stop != null ? stop : "root refused, or the tool stopped part-way") + ")";
            }
            if (end != 0) {
                return "stopped: " + (stop != null ? stop : "exit " + end);
            }
            return ok != null ? ok : "done";
        }
    }

    // One output line into r; returns the status line to show, or null for none.
    static String line(Result r, String l) {
        if (l.startsWith("OQVR_VOLUME_END ")) {
            try {
                r.end = Integer.parseInt(l.substring(16).trim());
            } catch (NumberFormatException e) {
                r.end = 1;
            }
            return null;
        }
        if (l.startsWith("OQVR_VOLUME_FACT ")) {
            String[] w = l.split(" ", 3);
            if (w.length == 3) {
                r.facts.put(w[1], w[2]);
            }
            return null;
        }
        if (l.startsWith("OQVR_VOLUME ")) {
            String[] w = l.split(" ", 3);
            String kind = w.length > 1 ? w[1] : "";
            String text = w.length > 2 ? w[2] : "";
            if (kind.equals("stop")) {
                r.stop = text;
                return "STOP volume: " + text;
            }
            if (kind.equals("ok")) {
                r.ok = text;
            }
            return "volume: " + text;
        }
        return l.trim().isEmpty() ? null : "volume:   " + l;
    }

    static Result parse(String out) {
        Result r = new Result();
        for (String l : out.split("\n")) {
            String s = line(r, l);
            if (s != null) {
                r.lines.add(s);
            }
        }
        return r;
    }
}
