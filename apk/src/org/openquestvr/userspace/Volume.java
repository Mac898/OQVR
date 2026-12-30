// SPDX-License-Identifier: GPL-3.0-or-later
//
// The read-write volume's pure parts ("storage" on the screen): every launch needs it. The sizes offered, why one cannot
// be made, a create's progress, why a launch is refused, and the reading of the volume tool's output
// (assets/oqvr/bin/oqvr-volume.bin, volume/oqvr-volume.c: `OQVR_VOLUME info|ok|stop TEXT`, `OQVR_VOLUME_FACT KEY
// VALUE`, last `OQVR_VOLUME_END RC`) into status lines and one summary. Launcher runs the tool through su;
// VolumeSection shows the screen.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class Volume {
    static final String TOOL = "oqvr-volume.bin";
    static final String WARNING = "Back up first: a fault could damage Android's data and at worst need a factory "
            + "reset. Tested on one Quest OS kernel only (4.19.325-cip124-st8).";
    static final String PREF_STATE = "volume_state";
    // The read-only add-on image (oqvr-volume addon-import | addon-check | addon-delete): the launch option, the last
    // result, the file's name in the handoff, and the two files the user pushes for an import.
    static final String OPT_ADDON = "addon_for_linux";
    static final String PREF_ADDON_STATE = "addon_state";
    static final String ADDON_NAME = "addon.sqfs";
    static final String ADDON_PUSHED = "/data/local/tmp/oqvr-addon.sqfs";
    // The sizes offered, in GiB: at most the tool's VOL_MAX_BYTES (volume/volume.h, 48 GiB). Every GiB adds to a boot,
    // while the kernel checks the volume. One of another size that is already there is used as it is.
    static final int[] CHOICE_GIB = {10};
    // The least a launch accepts (launch.sh gets it as `volume_required`): the tool's own least, VOL_MIN_BYTES, so an
    // existing volume is never refused for its size.
    static final int LEAST_MIB = 64;
    // A create writes the whole volume to userdata: only at this battery level or more.
    static final int MIN_BATTERY = 25;
    // The setting volume_mount for Linux: use the volume, and return to Android with the reason if it cannot be mounted.
    static final String MOUNT = "on return\n";
    // Why Linux last returned without mounting the volume (AfterReturn, from Linux's own record). While it is there a
    // launch is refused in Android: it would most likely return the same way. It goes when the user asks to try the
    // volume again, when Linux next mounts it, or when the volume is gone.
    static final String PREF_FAILED = "volume_failed";

    private Volume() {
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
        return why == null ? null : "Linux could not use its storage: " + why
                + ". Press \"Try again\" on the Storage page, or delete it there and create a new one";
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
        return beingMade(state) ? "The storage is still being made" : null;
    }

    // Why a volume of GIB cannot be made now, from the tool's `state` (null: it can): one is there, one is being
    // made, or it does not fit. The tool checks all of it again.
    static String choiceRefusal(Result state, int gib) {
        String u = state.facts.get("unfinished");
        long free = number(state, "free");
        long keep = number(state, "keep");
        long reclaim = number(state, "reclaim");
        if (!state.passed() || u == null || free < 0 || keep < 0 || reclaim < 0) {
            return "not checked (" + state.summary() + ")";
        }
        if (beingMade(state)) {
            return "one is still being made";
        }
        String why = createRefusal(state);
        if (why != null) {
            return why;
        }
        long need = (long) gib << 30;
        if (free + reclaim - keep < need) {
            return "needs " + gib(need + keep) + " free";
        }
        return null;
    }

    // ", 10.0 GiB": the size of the volume that is there, or nothing.
    static String sizeText(Result state) {
        long size = number(state, "volume_size");
        return size < 0 ? "" : ", " + gib(size);
    }

    // The room for a new volume, from the tool's `state`, or null when it did not say.
    static String room(Result state) {
        long free = number(state, "free");
        long keep = number(state, "keep");
        return !state.passed() || free < 0 || keep < 0 ? null
                : gib(free + Math.max(number(state, "reclaim"), 0)) + " free, " + gib(keep) + " stays for Android";
    }

    // Whether there is no volume yet (or only what a cut-short create left): the app offers to make one.
    static boolean missing(Result state) {
        return state.passed() && !beingMade(state) && "none".equals(state.facts.get("volume"));
    }

    // Why a launch is refused, from the tool's `state` (null: go on; launch.sh then checks the volume's contents).
    static String launchRefusal(Result state) {
        if (!state.passed()) {
            return "The storage could not be checked: " + state.summary() + ". Allow this app in your root tool, or "
                    + "restart the headset, then press Check again";
        }
        if (beingMade(state)) {
            return "The storage is still being made";
        }
        if (missing(state)) {
            return "Linux needs storage: create it on the Storage page";
        }
        if (!"there".equals(state.facts.get("volume")) || number(state, "volume_size") < 0) {
            return "The storage could not be checked: press Check again";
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
            return "Battery level unknown; " + MIN_BATTERY + " % is needed";
        }
        return pct < MIN_BATTERY ? "Battery at " + pct + " %; " + MIN_BATTERY + " % is needed" : null;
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
            return "not checked (" + probe.summary() + ")";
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
