// SPDX-License-Identifier: GPL-3.0-or-later
//
// The last user-files.cpio the launch packed, kept for the next launch in the launch's work directory (files/launch,
// the app's private storage; nothing Linux writes) with two small files beside it:
//   user-files.inputs   userfiles.sh's list of what went into it (`NAME SIZE SHA256` of every collected file, sorted)
//   user-files.record   `oqvr-userfiles-cache 1`, `apk SHA256` (the installed APK it was packed by), `inputs SIZE
//                       SHA256` (of the list), `archive SIZE SHA256 FILES`; written last, removed first
// At the next launch userfiles.sh (with `same`) lists the files again where Android keeps them and compares that list
// with the kept one; only when they are equal, the record names this APK and the archive still has the recorded size
// and sha256 (hashed again here) is the archive used as it is: no copy, no pack. Anything else (a firmware or
// calibration file changed, added or gone, an APK update, a damaged or missing file) and the launch collects and packs
// again, which replaces all three. The manifest carries the archive's sha256 either way and Linux checks it against
// the file the loader maps, so nothing is used that was not checked. Size: one archive (at most 64 MiB, the loader's
// limit) and a list of a few KiB; the copies in files/collect are removed once they are packed. Plain Java: tested on
// the JDK.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;

final class UserFilesCache {
    static final String INPUTS = "user-files.inputs";
    static final String RECORD = "user-files.record";
    static final String HEADER = "oqvr-userfiles-cache 1";
    static final String INPUTS_HEADER = "oqvr-userfiles-inputs 1";
    // The work directory's files a new launch keeps (everything else in it is one launch's).
    static final String[] KEEP = {UserFiles.NAME, INPUTS, RECORD};
    static final int INPUTS_MAX = 1 << 20;

    private UserFilesCache() {
    }

    static boolean kept(String name) {
        for (String k : KEEP) {
            if (k.equals(name)) {
                return true;
            }
        }
        return false;
    }

    // The record's fields: {apk, inputsSize, inputsSha, archiveSize, archiveSha, files}, or null when it is not one.
    static String[] record(File dir) {
        byte[] b = Bytes.file(new File(dir, RECORD), 4096);
        if (b == null) {
            return null;
        }
        String[] l;
        try {
            l = new String(b, "US-ASCII").split("\n");
        } catch (java.io.UnsupportedEncodingException e) {
            return null;
        }
        if (l.length != 4 || !l[0].equals(HEADER)) {
            return null;
        }
        String[] a = l[1].split(" "), i = l[2].split(" "), c = l[3].split(" ");
        if (a.length != 2 || !a[0].equals("apk") || !hex64(a[1]) || i.length != 3 || !i[0].equals("inputs")
                || !num(i[1]) || !hex64(i[2]) || c.length != 4 || !c[0].equals("archive") || !num(c[1])
                || !hex64(c[2]) || !num(c[3])) {
            return null;
        }
        return new String[] {a[1], i[1], i[2], c[1], c[2], c[3]};
    }

    // Whether dir holds an archive kept by this APK (apkSha: the installed APK's sha256, launch.sh check's fact): the
    // record names it and both files have the recorded sizes. Cheap (no hashing): it only decides whether userfiles.sh
    // is asked to compare.
    static boolean usable(File dir, String apkSha) {
        String[] r = record(dir);
        return r != null && r[0].equals(apkSha) && new File(dir, INPUTS).length() == Long.parseLong(r[1])
                && new File(dir, UserFiles.NAME).length() == Long.parseLong(r[3]);
    }

    // The kept archive (dir/user-files.cpio) after userfiles.sh found the inputs the same: the record names this APK,
    // the list and the archive have the recorded sizes and sha256 (both hashed again now). Null when anything
    // differs; then everything kept is removed and the launch packs again.
    static UserFiles.Result reuse(File dir, String apkSha) {
        String[] r = record(dir);
        File in = new File(dir, INPUTS), cpio = new File(dir, UserFiles.NAME);
        try {
            if (r != null && r[0].equals(apkSha) && in.length() == Long.parseLong(r[1]) && sha256(in).equals(r[2])
                    && cpio.length() == Long.parseLong(r[3]) && Long.parseLong(r[3]) <= UserFiles.MAX_BYTES
                    && sha256(cpio).equals(r[4])) {
                return new UserFiles.Result(Long.parseLong(r[3]), r[4], Integer.parseInt(r[5]));
            }
        } catch (IOException | NumberFormatException e) {
            // as a mismatch
        }
        drop(dir);
        return null;
    }

    // After a pack into dir/user-files.cpio (r): userfiles.sh's list moved in beside it, then the record. The record
    // goes first and comes last, so a launch cut short in between leaves no record and the next one packs again.
    static void store(File dir, String apkSha, File inputs, UserFiles.Result r) throws IOException {
        new File(dir, RECORD).delete();
        File in = new File(dir, INPUTS);
        byte[] b = Bytes.file(inputs, INPUTS_MAX);
        if (b == null || !new String(b, "US-ASCII").startsWith(INPUTS_HEADER + "\n")) {
            throw new IOException("no list of the collected files");
        }
        if (!hex64(apkSha)) {
            throw new IOException("no sha256 of the installed APK");
        }
        if (!inputs.renameTo(in)) {
            throw new IOException("cannot keep the list of the collected files");
        }
        if (new File(dir, UserFiles.NAME).length() != r.size) {
            throw new IOException("the archive is not the one packed");
        }
        String rec = HEADER + "\napk " + apkSha + "\ninputs " + in.length() + " " + sha256(in) + "\narchive " + r.size
                + " " + r.sha256 + " " + r.files + "\n";
        File tmp = new File(dir, RECORD + ".new");
        FileOutputStream o = new FileOutputStream(tmp);
        try {
            o.write(rec.getBytes("US-ASCII"));
            o.getFD().sync();
        } finally {
            o.close();
        }
        if (!tmp.renameTo(new File(dir, RECORD))) {
            tmp.delete();
            throw new IOException("cannot write the record");
        }
    }

    // Everything kept removed (the archive too: a later launch packs again).
    static void drop(File dir) {
        new File(dir, RECORD).delete();
        new File(dir, INPUTS).delete();
        new File(dir, UserFiles.NAME).delete();
    }

    static String sha256(File f) throws IOException {
        MessageDigest md;
        try {
            md = MessageDigest.getInstance("SHA-256");
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        InputStream in = new FileInputStream(f);
        try {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                md.update(buf, 0, n);
            }
        } finally {
            in.close();
        }
        return Bytes.hex(md.digest());
    }

    private static boolean hex64(String s) {
        return s.length() == 64 && s.matches("[0-9a-f]+");
    }

    private static boolean num(String s) {
        return s.matches("[0-9]{1,18}");
    }
}
