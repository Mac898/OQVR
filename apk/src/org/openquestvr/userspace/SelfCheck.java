// SPDX-License-Identifier: GPL-3.0-or-later
//
// The self-check at the app's start and the plain-language refusal screens, as pure text. Each check is one line,
// PASS, WARNING or FAIL, and a failing one says what to do. The checks themselves are elsewhere and are not repeated
// here: root is the app's su call; the headset model and Quest OS build come from Android and the APK's lists
// (Versions: tested, untested with a warning, unsupported, as the loader's coverage rule has it: an untested build
// is never refused, the launch's own checks and the loader's self-check decide); the battery, Android's state, the
// memory window and the app's install are launch.sh's own checks (`launch.sh selfcheck` runs the same functions as
// `launch.sh check`); the storage is store.sh's `info` (Storage). A refusal screen is a launch.sh stop line (its step
// and text, which carries the measured value and limit) in plain words plus one action.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.List;

final class SelfCheck {
    static final String PASS = "PASS";
    static final String WARN = "WARNING";
    static final String FAIL = "FAIL";
    // The Quest 2's device name (Build.DEVICE; the build fingerprints in versions.json: oculus/hollywood/hollywood).
    static final String DEVICE = "hollywood";
    // A volume create keeps the larger of this and a tenth of Android's storage free (oqvr-volume.c, FREE_MIN), and
    // the smallest volume is Volume.MIN_GIB.
    static final long CREATE_FREE_MIN = 4L << 30;

    private SelfCheck() {
    }

    static String line(String level, String what, String text) {
        return level + "  " + what + ": " + text;
    }

    static String root(boolean ok, String detail) {
        return ok ? line(PASS, "Root", "su works (" + detail + ")")
                : line(FAIL, "Root", detail + ". What to do: " + ROOT_ACTION);
    }

    static final String ROOT_ACTION = "run your root tool for this boot, then press Check again. The app needs a "
            + "working su to launch; it never installs one";

    static String device(String device, String model) {
        if (DEVICE.equals(device)) {
            return line(PASS, "Headset", model + " (" + device + ")");
        }
        return line(FAIL, "Headset", "this app is for the Quest 2; this headset says it is " + model + " (" + device
                + "). Linux cannot be launched on it");
    }

    // The Quest OS build: Versions.classify's {kind, line}.
    static String os(String[] v) {
        String text = v[1].startsWith("WARNING ") ? v[1].substring(8) : v[1];
        if (v[0].equals("tested")) {
            return line(PASS, "Quest OS build", text);
        }
        if (v[0].equals("unsupported")) {
            return line(FAIL, "Quest OS build", text);
        }
        return line(WARN, "Quest OS build", "untested. " + text);
    }

    // The loader line (Versions.loader): a loader for this kernel, or none listed (the launch then tries every
    // loader).
    static String loader(String l) {
        if (l.startsWith("WARNING ")) {
            return line(WARN, "Loader", l.substring(8).replaceFirst("^loader: ", ""));
        }
        if (l.startsWith("FAIL ")) {
            return line(FAIL, "Loader", l.substring(5).replaceFirst("^loader: ", ""));
        }
        return line(PASS, "Loader", l.replaceFirst("^loader: ", ""));
    }

    static String label(String step) {
        switch (step) {
            case "root": return "Root";
            case "android": return "Android";
            case "battery": return "Battery";
            case "iomem": return "Memory layout";
            case "apk": return "App install";
            case "platform": return "Headset devices";
            case "model": return "Headset model";
            case "panel": return "Display panel";
            default: return step;
        }
    }

    // `launch.sh selfcheck`'s output: one line per check line (ok PASS, warn WARNING, stop FAIL with what to do).
    static List<String> launchChecks(String output) {
        List<String> out = new ArrayList<String>();
        boolean ended = false;
        for (String l : output.split("\n")) {
            if (l.startsWith("OQVR_LAUNCH_END ")) {
                ended = true;
            }
            if (!l.startsWith("OQVR_LAUNCH ")) {
                continue;
            }
            String[] w = l.split(" ", 4);
            if (w.length < 4 || w[2].equals("selfcheck")) {
                continue;
            }
            if (w[1].equals("ok")) {
                out.add(line(PASS, label(w[2]), w[3]));
            } else if (w[1].equals("warn")) {
                out.add(line(WARN, label(w[2]), w[3]));
            } else if (w[1].equals("stop")) {
                out.add(line(FAIL, label(w[2]), w[3] + ". What to do: " + refusal(w[2], w[3])[1]));
            }
        }
        if (!ended) {
            out.add(line(FAIL, "Checks", "the root checks did not finish (su refused or failed). What to do: "
                    + ROOT_ACTION));
        }
        return out;
    }

    // A launch.sh stop (STEP, TEXT) as a refusal screen: {title, what to do}. TEXT (with its measured value) is shown
    // under the title.
    static String[] refusal(String step, String text) {
        switch (step) {
            case "root":
                return new String[] {"Root is not available", ROOT_ACTION};
            case "android":
                return new String[] {"Android is not ready", "wait until Android has finished starting, or restart "
                        + "the headset once, then try again"};
            case "battery":
                return new String[] {"Battery", "charge the headset, or let it cool down, then try again"};
            case "display":
                return new String[] {"The display stays off", "put the headset on, or cover its proximity sensor, then "
                        + "try again"};
            case "password":
                return new String[] {"No root password yet", "set one on the Linux page, then launch again"};
            case "settings":
                return new String[] {"The kept settings are back", "look at them, then launch again"};
            case "space":
                return new String[] {"The storage is full", "free some space in Android, then try again"};
            case "busy":
                return new String[] {"Something else is still running", "wait until it ends, then try again. If it "
                        + "does not end, restart the headset"};
            case "cleanup":
                return new String[] {"The last launch is not cleaned up yet", "press Remove staged files on the "
                        + "Advanced page, or restart the headset, then try again"};
            case "timeout":
            case "unfinished":
                return new String[] {"The launch did not finish", "press Remove staged files on the Advanced page, then "
                        + "try again. If it happens again, restart the headset"};
            case "iomem":
                return new String[] {"This Quest OS build is not like the tested one", "do not launch on this "
                        + "build. Make a report on the Reports page and send it, so it can be looked at"};
            case "memory":
                return new String[] {"Android's secure memory is in the way", "press Launch again: Android moves this "
                        + "memory around. If it happens again, restart the headset, then launch. If it still does, make "
                        + "a report on the Reports page and send it"};
            case "model":
                return new String[] {"This headset is not a Quest 2", "this app starts Linux on a Quest 2 only. Nothing "
                        + "was changed"};
            case "panel":
                return new String[] {"This headset's display is not supported yet", "nothing in the headset can change "
                        + "this. Make a report on the Reports page and send it, so the display can be added"};
            case "apk":
                return new String[] {"The app's install cannot be used", "reinstall the app as one complete APK "
                        + "(for example adb install --no-incremental), then try again"};
            case "loader":
            case "selfcheck":
                return new String[] {"No loader for this Quest OS build", "this build is not supported yet. Make a "
                        + "report on the Reports page and send it, so a loader can be added. Nothing was launched"};
            case "restart":
                return new String[] {"The loader could not be checked", "restart the headset, then try again. Nothing "
                        + "was launched"};
            case "creating":
                return new String[] {"A volume is still being made", "wait until it is done, then launch again. "
                        + "Nothing was launched"};
            case "stage":
            case "stagedir":
                return new String[] {"Files left from an earlier launch", "press Remove staged files on the "
                        + "Advanced page, or restart the headset, then try again"};
            case "volume":
                return new String[] {"No usable read-write volume", "the Storage page makes one, or says "
                        + " what is wrong with the one there. Nothing was launched"};
            case "plan":
            case "entries":
            case "args":
            case "copy":
            case "params":
            case "app":
                return new String[] {"The app's files do not match", "reinstall the app. If it happens again, make "
                        + "a report on the Reports page and send it"};
            default:
                return new String[] {"The launch stopped", "restart the headset and try again. If it happens again, "
                        + "make a report on the Reports page and send it"};
        }
    }

    // --- storage ----------------------------------------------------------------------------------------------------

    // store.sh info's facts as self-check lines.
    static List<String> storage(SettingsStore.Out info, boolean volumeWanted, boolean addonWanted) {
        return storage(info, volumeWanted, addonWanted, 0);
    }

    // NEEDMIB: the smallest volume a launch accepts, 0 when it needs none.
    static List<String> storage(SettingsStore.Out info, boolean volumeWanted, boolean addonWanted, int needMib) {
        List<String> out = new ArrayList<String>();
        if (!info.ok()) {
            out.add(line(FAIL, "Storage", "not read: " + info.why() + ". What to do: " + ROOT_ACTION));
            return out;
        }
        List<Storage.Entry> e = Storage.entries(info.all("entry"));
        Storage.Entry vol = Storage.find(e, "volume");
        long free = Storage.number(info.fact("free"));
        long total = Storage.number(info.fact("userdata"));
        if (free < 0) {
            out.add(line(WARN, "Free space", "unreadable"));
        } else {
            long least = (long) Volume.MIN_GIB << 30;
            long need = Math.max(CREATE_FREE_MIN, total / 10) + least;
            if (vol == null && free < need) {
                out.add(line(WARN, "Free space", SettingsStore.size(free) + " free: not enough for a "
                        + Volume.MIN_GIB + " GiB volume (a create keeps " + SettingsStore.size(need - least)
                        + " free). What to do: "
                        + "free some space in Android"));
            } else {
                out.add(line(PASS, "Free space", SettingsStore.size(free) + " free"
                        + (total > 0 ? " of " + SettingsStore.size(total) : "")));
            }
        }
        long needBytes = (long) needMib << 20;
        if (needMib > 0 && (vol == null || vol.bytes < needBytes)) {
            out.add(line(FAIL, "Read-write volume", (vol == null ? "none" : SettingsStore.size(vol.bytes)) + "; Linux "
                    + "needs one of " + SettingsStore.size(needBytes) + " or more. What to do: "
                    + (vol == null ? "" : "delete it, then ") + "create one on the Storage page"));
        } else if (vol != null) {
            out.add(line(PASS, "Read-write volume", SettingsStore.size(vol.bytes)));
        } else if (volumeWanted) {
            out.add(line(WARN, "Read-write volume", "none, but \"Use this storage\" is on. What to do: create one "
                    + "on the Storage page; until then Linux keeps everything in RAM"));
        } else {
            out.add(line(PASS, "Read-write volume", "none (Linux keeps everything in RAM; create one on the "
                    + "Storage page to keep files between sessions)"));
        }
        Storage.Entry addon = Storage.find(e, "addon");
        if (addon != null) {
            out.add(line(PASS, "Add-on image", SettingsStore.size(addon.bytes)));
        } else if (addonWanted) {
            out.add(line(WARN, "Add-on image", "none, but \"Use SteamVR\" is on. What to do: import it on the "
                    + "Storage page"));
        }
        Storage.Entry set = Storage.find(e, "settings");
        out.add(set != null ? line(PASS, "Settings", "kept in " + SettingsStore.PATH + " ("
                + SettingsStore.size(set.bytes) + ")") : line(WARN, "Settings", "not in " + SettingsStore.PATH
                + " yet (the app writes them there after the next change)"));
        if (Storage.find(e, "volume-unfinished") != null || Storage.find(e, "addon-unfinished") != null) {
            out.add(line(WARN, "Storage", "an unfinished volume create or add-on import is there. What to do: "
                    + "press Delete for it on the Storage page"));
        }
        return out;
    }
}
