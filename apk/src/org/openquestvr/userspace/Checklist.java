// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Launch page's checklist, as pure text: what is ready, what is missing and what only adds to a session. It decides
// nothing: the launch's own checks do.
package org.openquestvr.userspace;

import java.util.List;

final class Checklist {
    static final int READY = 0;
    static final int OPTIONAL = 1;       // not there, and a launch goes on without it
    static final int MISSING = 2;
    // The size of a file in the app's storage when it is not a size.
    static final long UNKNOWN = -2;
    static final long NONE = -1;
    static final long THERE = 0;         // there, its size not read

    static final class Item {
        final int state;
        final String text;

        Item(int state, String text) {
            this.state = state;
            this.text = text;
        }

        String mark() {
            return state == READY ? "\u2713" : state == OPTIONAL ? "\u2013" : "!";
        }
    }

    private Checklist() {
    }

    static Item root(boolean granted) {
        return granted ? new Item(READY, "Ready") : new Item(MISSING, "Missing: press here to ask for it");
    }

    // The self-check's lines; null before the first run.
    static Item headset(List<String> lines) {
        if (lines == null) {
            return new Item(OPTIONAL, "Not checked yet");
        }
        int fails = 0;
        int warnings = 0;
        for (String l : lines) {
            fails += l.startsWith(SelfCheck.FAIL) ? 1 : 0;
            warnings += l.startsWith(SelfCheck.WARN) ? 1 : 0;
        }
        return fails > 0 ? new Item(MISSING, count(fails, "problem") + ": press here for details")
                : new Item(READY, warnings == 0 ? "Ready" : "Ready, " + count(warnings, "warning"));
    }

    static Item storage(long bytes, boolean on, boolean required) {
        if (bytes == UNKNOWN) {
            return new Item(OPTIONAL, "Not read yet");
        }
        if (bytes == NONE) {
            return required ? new Item(MISSING, "None: Linux needs it")
                    : new Item(OPTIONAL, "None: nothing is kept after a session");
        }
        return on || required ? new Item(READY, "Ready" + size(bytes))
                : new Item(OPTIONAL, "Turned off: nothing is kept after a session");
    }

    static Item steamVr(long bytes, boolean on) {
        if (bytes == UNKNOWN) {
            return new Item(OPTIONAL, "Not read yet");
        }
        if (bytes == NONE) {
            return new Item(OPTIONAL, "Not imported (optional)");
        }
        return on ? new Item(READY, "Ready" + size(bytes)) : new Item(OPTIONAL, "Turned off");
    }

    static Item wifi(boolean set) {
        return set ? new Item(READY, "Ready") : new Item(MISSING, "No network: Linux starts without Wi-Fi");
    }

    static Item pc(String address) {
        return address.isEmpty() ? new Item(OPTIONAL, "None (needed for Steam Link)") : new Item(READY, address);
    }

    // The size of KIND in store.sh info's answer; BEFORE when it did not answer.
    static long stored(SettingsStore.Out info, String kind, long before) {
        if (!info.ok()) {
            return before;
        }
        Storage.Entry e = Storage.find(Storage.entries(info.all("entry")), kind);
        return e == null ? NONE : e.bytes;
    }

    // The volume's size after a run of the volume tool; BEFORE when it does not say.
    static long volume(Volume.Result r, long before) {
        String v = r.facts.get("volume");
        if (!r.passed() || v == null) {
            return before;
        }
        return "none".equals(v) ? NONE : "there".equals(v) ? Math.max(THERE, Storage.number(r.facts.get("volume_size")))
                : before;
    }

    private static String size(long bytes) {
        return bytes == THERE ? "" : ", " + SettingsStore.size(bytes);
    }

    private static String count(int n, String what) {
        return n + " " + what + (n == 1 ? "" : "s");
    }
}
