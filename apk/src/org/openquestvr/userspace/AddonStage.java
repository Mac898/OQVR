// SPDX-License-Identifier: GPL-3.0-or-later
//
// The two root steps around `oqvr-volume.bin addon-import` for an image the app made itself (SteamVrImport). The tool
// takes the image and its sha256 only from Android's /data/local/tmp, where a developer pushes them with adb; the app
// cannot write there. put copies the app's two files to those names, and refuses when anything is there already (a
// developer's). remove takes away what put or an import cut short left; the caller runs it only when it knows that put
// ran (SteamVrSection keeps a note). Both touch only the names below. Plain Java: tested on the JDK with a stand-in su.
package org.openquestvr.userspace;

import java.io.File;
import java.io.IOException;

final class AddonStage {
    // The places on the headset, written out here because root writes and removes them; a test puts its own here.
    static String pushed = "/data/local/tmp/oqvr-addon.sqfs";
    static String unfinished = "/data/misc/oqvr/addon.new";

    private AddonStage() {
    }

    // IMAGE and SHA (its sha256 file), both in the app's own storage, to the names the tool reads. The small file first:
    // a copy that goes on after the app gave up then creates nothing more once remove has run.
    static void put(File image, File sha) throws IOException, InterruptedException {
        String out = Su.capture("umask 077; for f in " + pushed + " " + pushed + ".sha256; do "
                + "if [ -e $f ] || [ -L $f ]; then echo \"there $f\"; exit 1; fi; done; "
                + "cp '" + sha.getAbsolutePath() + "' " + pushed + ".sha256 && cp '" + image.getAbsolutePath() + "' "
                + pushed + " && echo copied", null, 4096, Su.SCRIPT_MS).trim();
        if (out.startsWith("there ")) {
            throw new ImportRefused("An image pushed with adb is in the way (" + out.substring(6) + "): import it or "
                    + "remove it first");
        }
        if (!out.equals("copied")) {
            throw new IOException("the image could not be copied for the import: " + (out.isEmpty() ? "no answer" : out));
        }
    }

    // Whether nothing of put's, nor an unfinished import, is there any more.
    static boolean remove() throws IOException, InterruptedException {
        return Su.capture("rm -f " + pushed + " " + pushed + ".sha256 " + unfinished + " && echo removed", null, 4096,
                Su.SCRIPT_MS).trim().endsWith("removed");
    }
}
