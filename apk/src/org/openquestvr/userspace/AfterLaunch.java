// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is left to do for a launch whose note is still there when no launch runs, in its order (AfterReturn does each
// part). Linux may have run: its log is read, then everything the launch changed is undone, then the report is made,
// once. A launch that was cut short before its jump step is only undone: there was no Linux session to report. Plain
// Java: tested on the JDK.
package org.openquestvr.userspace;

final class AfterLaunch {
    interface Steps {
        // after.sh's output, kept until the report is made; null when it said nothing.
        String read() throws Exception;

        // null when all of it is back, else why not.
        String cleanup(boolean restoreWifi);

        // AFTER: what read() gave, or null with the reason in WHY.
        void report(String after, String why);
    }

    private AfterLaunch() {
    }

    // RESTOREWIFI: the user's option for after the return. Returns whether nothing is left to undo.
    static boolean run(LaunchNote note, boolean restoreWifi, Steps steps, Say out) {
        if (note.neverJumped()) {
            out.say("the last launch was cut short before Linux started: undoing what it changed");
            return clean(steps, true, out);
        }
        if (note.isReported()) {
            out.say("after the launch: its report is made; trying its clean-up again");
            return clean(steps, restoreWifi, out);
        }
        String after = null;
        String why = "after.sh did not run (su refused?)";
        try {
            after = steps.read();
        } catch (Su.NoSuException e) {
            // The usual state right after a restart: root is asked for once per boot.
            out.say("after the launch: no root yet: its clean-up and report run once this app has root");
            return false;
        } catch (Exception e) {
            why = Bytes.why(e);
        }
        out.say("after the launch: removing its files" + (restoreWifi ? ", Android Wi-Fi back on if it was on" : ""));
        boolean clean = clean(steps, restoreWifi, out);
        if (clean || after != null) {
            if (!clean) {
                // Only the clean-up runs again: its first run may have removed what a second report would need.
                note.reported();
            }
            steps.report(after, why);
        }
        return clean;
    }

    private static boolean clean(Steps steps, boolean restoreWifi, Say out) {
        String why = steps.cleanup(restoreWifi);
        if (why != null) {
            out.say("WARNING after the launch: the clean-up did not finish (" + why + "); it runs again when the app "
                    + "opens, or press Remove staged files");
        }
        return why == null;
    }
}
