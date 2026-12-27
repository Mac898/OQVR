// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's storage directory in Android's storage, /data/misc/oqvr, as store.sh reports it (`entry KIND BYTES NAME`
// facts from info, `removed KIND BYTES NAME` from delete), in words: the delete-storage confirmation, which names
// everything that goes and its size, and the list of what a delete removed. Pure text; Settings runs store.sh.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.List;

final class Storage {
    private Storage() {
    }

    static final class Entry {
        final String kind;
        final long bytes;
        final String name;

        Entry(String kind, long bytes, String name) {
            this.kind = kind;
            this.bytes = bytes;
            this.name = name;
        }
    }

    // `entry KIND BYTES NAME` (info) or `removed KIND BYTES NAME` (delete) facts.
    static List<Entry> entries(List<String> facts) {
        List<Entry> l = new ArrayList<Entry>();
        for (String f : facts) {
            String[] w = f.split(" ", 3);
            if (w.length == 3 && w[1].matches("[0-9]{1,19}")) {
                l.add(new Entry(w[0], Long.parseLong(w[1]), w[2]));
            }
        }
        return l;
    }

    static Entry find(List<Entry> l, String kind) {
        for (Entry e : l) {
            if (e.kind.equals(kind)) {
                return e;
            }
        }
        return null;
    }

    static long number(String s) {
        return s != null && s.matches("[0-9]{1,19}") ? Long.parseLong(s) : -1;
    }

    // What one entry is, for people.
    static String what(Entry e) {
        String s = SettingsStore.size(e.bytes);
        switch (e.kind) {
            case "volume": return "the read-write volume, " + s + ": everything Linux kept on it";
            case "volume-unfinished": return "an unfinished read-write volume, " + s;
            case "addon": return "the read-only add-on image, " + s;
            case "addon-unfinished": return "an unfinished add-on image, " + s;
            case "settings": return "this app's settings, " + s + ": Wi-Fi, root password, SSH and pairing keys, "
                    + "PC address, options";
            case "settings-unfinished": return "an unfinished settings file, " + s;
            case "settings-damaged": return "a damaged settings file kept as " + e.name + ", " + s
                    + ": it may hold this app's earlier Wi-Fi, root password, SSH and pairing keys";
            case "link": return "a link named " + e.name + " (only the link)";
            case "dir": return "a folder named " + e.name + " (not made by this app; it is left in place)";
            default: return e.name + ", " + s + " (not made by this app)";
        }
    }

    // The delete-storage confirmation's text from store.sh info.
    static String deleteSummary(SettingsStore.Out info) {
        StringBuilder b = new StringBuilder();
        List<Entry> e = entries(info.all("entry"));
        if (!"there".equals(info.fact("storage")) || e.isEmpty()) {
            b.append("Nothing of this app is in ").append(SettingsStore.DIR).append(" on the headset's storage.\n");
        } else {
            b.append("This removes from the headset's storage, in ").append(SettingsStore.DIR).append(":\n");
            long total = 0;
            for (Entry x : e) {
                b.append("\u2022 ").append(what(x)).append('\n');
                total += x.bytes;
            }
            b.append("Total ").append(SettingsStore.size(total)).append(". This cannot be undone.\n");
        }
        b.append("The app's own copy of the settings is reset too, so it starts as if newly installed. Reports stay "
                + "(Delete reports on the Reports page removes them).");
        return b.toString();
    }

    // What a delete removed (store.sh delete's facts), one line each, then the total.
    static List<String> deleted(SettingsStore.Out del) {
        List<String> out = new ArrayList<String>();
        for (Entry x : entries(del.all("removed"))) {
            out.add("removed " + what(x));
        }
        long total = number(del.fact("deleted_bytes"));
        out.add("removed in all: " + SettingsStore.size(Math.max(total, 0)));
        return out;
    }
}
