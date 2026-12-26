// SPDX-License-Identifier: GPL-3.0-or-later
//
// launch.sh as the app runs it: one step at a time through su, its lines read (what goes to the status area, the facts,
// the secure ranges, the first stop), and the launch's note kept or dropped by what it said. The note goes only when the
// script ended by itself and named nothing that is not back (its fact undo_left): after a step cut short, or a step
// that found another one running, it stays and a clean-up follows. Plain Java: tested on the JDK with a stand-in su.
package org.openquestvr.userspace;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

final class LaunchScript {
    // The script's timing marks (LaunchTimes).
    interface Marks {
        void mark(String step, long atMs);
    }

    // What the undo could not put back, in words (launch.sh).
    private static final String NOT_BACK = "undo_left";

    final Map<String, String> facts = new HashMap<String, String>();
    final List<String> ionsec = new ArrayList<String>();
    private final File script;
    private final LaunchNote note;
    private final Say out;
    private final Marks marks;
    // The last run's first stop line, or null.
    private Stop stop;
    // Whether the jump step runs.
    private boolean jump;
    // Whether the last run printed its END line (false: su refused, or the script killed part-way).
    private boolean ended;

    LaunchScript(File script, LaunchNote note, Say out, Marks marks) {
        this.script = script;
        this.note = note;
        this.out = out;
        this.marks = marks;
    }

    // One step of a launch, with its work directory WORK. Returns only when it passed; `jump` never does.
    void step(String verb, File work) throws Stop, IOException, InterruptedException {
        jump = verb.equals("jump");
        int rc;
        try {
            rc = run(verb + " " + work.getAbsolutePath());
        } finally {
            jump = false;
        }
        if (!ended) {
            throw note.pending() ? new Stop("unfinished", "the " + verb + " step ended part-way (exit " + rc + ")")
                    : new Stop("root", "su refused or failed (exit " + rc + ")");
        }
        if (rc == 0 && !verb.equals("jump")) {
            return;
        }
        boolean untouched = stop != null && stop.step.equals("busy");
        if (rc != 0 && !untouched && !facts.containsKey(NOT_BACK) && note.pending()) {
            note.done();
        }
        throw stop != null ? stop : new Stop("app", "the " + verb + " step failed (exit " + rc + ") without a reason");
    }

    // What a launch changed put back; Android's Wi-Fi only with RESTOREWIFI. The note goes when all of it is back.
    // Returns null then, else why not. Only from a job of its own (Jobs) or from the launch itself.
    String cleanup(boolean restoreWifi) {
        String wifi = !restoreWifi ? " wifi-keep" : note.isWifiOff() ? " wifi-on" : "";
        try {
            int rc = run("cleanup" + wifi);
            if (rc == 0) {
                note.done();
                return null;
            }
            String left = facts.get(NOT_BACK);
            return left != null ? "not back yet: " + left : stop != null ? stop.getMessage()
                    : "the root script did not finish (exit " + rc + ")";
        } catch (Exception e) {
            return Bytes.why(e);
        }
    }

    // One run: every line to the status area (protocol lines in short form). Returns the script's result.
    private int run(String args) throws IOException, InterruptedException {
        ended = false;
        stop = null;
        facts.remove(NOT_BACK);
        final int[] end = {-1};
        int rc;
        try {
            rc = Su.run("sh " + script.getAbsolutePath() + " " + args, null, Su.SCRIPT_MS, new Su.Lines() {
                @Override
                public void line(String line) {
                    if (line.startsWith("OQVR_LAUNCH_END ")) {
                        end[0] = line.substring(16).trim().equals("0") ? 0 : 1;
                    } else {
                        read(line);
                    }
                }
            });
        } finally {
            // When a service the quiesce stopped did not come back: once more in plain words after the step's own lines.
            String services = servicesLine(facts.remove("services_restored"));
            if (services != null) {
                out.say(services);
            }
        }
        ended = end[0] >= 0;
        if (!ended) {
            out.say("STOP root: su refused, failed or was ended (exit " + rc + "): allow this app in your root tool and "
                    + "try again");
        }
        return ended ? end[0] : rc == 0 ? 1 : rc;
    }

    private void read(String line) {
        if (line.startsWith("OQVR_LAUNCH ")) {
            String[] w = line.split(" ", 4);
            String level = w.length > 1 ? w[1] : "";
            String text = w.length > 3 ? w[3] : "";
            if (level.equals("stop") && stop == null && w.length > 3) {
                stop = new Stop(w[2], text);
                if (jump) {
                    // Noted as the line comes: the undo after it may not get through.
                    note.refused();
                }
            }
            String tag = level.equals("stop") ? "STOP " : level.equals("warn") ? "WARNING " : "";
            out.say(tag + (w.length > 2 ? w[2] : "") + ": " + text);
        } else if (line.startsWith("OQVR_FACT ")) {
            String[] w = line.split(" ", 3);
            if (w.length == 3) {
                fact(w[1], w[2]);
            }
        } else if (line.startsWith("OQVR_IONSEC ")) {
            ionsec.add(line.substring(12).trim());
        } else if (line.startsWith("OQVR_MARK ")) {
            Object[] m = LaunchTimes.scriptMark(line);
            if (m != null) {
                marks.mark((String) m[0], (Long) m[1]);
            }
        } else if (!line.trim().isEmpty()) {
            out.say("  " + line);
        }
    }

    private void fact(String key, String value) {
        facts.put(key, value);
        if (key.equals("wifi_was_on") && value.equals("1")) {
            // Noted as the line comes, not when the step ends: Wi-Fi goes off next, and the headset may restart.
            note.wifiWasOn();
        } else if (key.equals("helpers")) {
            note.reader(readerSha(value));
        } else if (key.equals("battery") || key.equals("kernel") || key.equals("loader")) {
            out.say(key + ": " + value);
        }
    }

    // The fact services_restored ("ok NAMES" or "failed NAME=STATE...") in words when a service did not come back, or
    // null.
    static String servicesLine(String restored) {
        if (restored == null || !restored.startsWith("failed")) {
            return null;
        }
        StringBuilder names = new StringBuilder();
        for (String w : restored.substring(6).trim().split(" +")) {
            int eq = w.indexOf('=');
            names.append(names.length() > 0 ? ", " : "").append(eq > 0 ? w.substring(0, eq) : w);
        }
        return "WARNING launch: Android's " + names + " did not start again: tracking and the cameras may not work "
                + "until Android restarts";
    }

    // The reader's sha256 from the helpers fact ("GROUP ION_SECMAP_SHA MARKER_READ_SHA"), or "" if it has none.
    static String readerSha(String helpers) {
        String[] w = helpers == null ? new String[0] : helpers.trim().split(" +");
        return w.length == 3 && w[2].matches("[0-9a-f]{64}") ? w[2] : "";
    }
}
