// SPDX-License-Identifier: GPL-3.0-or-later
//
// The root password for Linux on the headset. The images have root locked; the user sets a password here (or takes
// a generated one) and only its SHA-512 crypt hash is kept: one line in FILE under the directory the launch packs
// for the headset, which installs it as root's shadow entry for the SSH server and the USB console's login.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.security.SecureRandom;

public final class RootPassword {
    static final String FILE = "root_hash";
    static final int ROUNDS = 100000;
    static final int DIGITS = 12;
    static final int MIN_LEN = 8;
    static final int MAX_LEN = 64;
    // The same form the headset accepts (oqvr-bringup): nothing else ends up in the shadow file.
    private static final String HASH_RE = "\\$6\\$(rounds=[1-9][0-9]{3,8}\\$)?[./0-9A-Za-z]{1,16}\\$[./0-9A-Za-z]{86}";

    private RootPassword() {
    }

    // DIGITS random decimal digits.
    public static String generate(SecureRandom rng) {
        StringBuilder b = new StringBuilder(DIGITS);
        for (int i = 0; i < DIGITS; i++) {
            b.append((char) ('0' + rng.nextInt(10)));
        }
        return b.toString();
    }

    // null if the user's password is acceptable, else the reason. Printable ASCII only, so it can be typed on any
    // keyboard at the USB console.
    public static String check(String pw) {
        if (pw.length() < MIN_LEN || pw.length() > MAX_LEN) {
            return "use " + MIN_LEN + " to " + MAX_LEN + " characters";
        }
        for (int i = 0; i < pw.length(); i++) {
            char c = pw.charAt(i);
            if (c < 0x20 || c > 0x7e) {
                return "use printable ASCII characters only (letters, digits, punctuation, spaces)";
            }
        }
        return null;
    }

    public static String hash(String pw, SecureRandom rng) {
        return Sha512Crypt.crypt(pw, Sha512Crypt.newSalt(rng), ROUNDS);
    }

    public static boolean isHash(String s) {
        return s.matches(HASH_RE);
    }

    // Writes the hash as dir/FILE, readable by this app only, replacing any earlier one in one rename.
    public static void store(File dir, String hash) throws IOException {
        if (!isHash(hash)) {
            throw new IOException("not a SHA-512 crypt hash");
        }
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("cannot create " + dir);
        }
        File tmp = new File(dir, FILE + ".tmp");
        tmp.delete();
        FileOutputStream out = new FileOutputStream(tmp);
        try {
            owner(tmp);
            out.write((hash + "\n").getBytes("US-ASCII"));
            out.getFD().sync();
        } finally {
            out.close();
        }
        if (!tmp.renameTo(new File(dir, FILE))) {
            tmp.delete();
            throw new IOException("cannot replace " + FILE);
        }
    }

    public static boolean isSet(File dir) {
        return new File(dir, FILE).isFile();
    }

    // mode 0600
    private static void owner(File f) {
        f.setReadable(false, false);
        f.setWritable(false, false);
        f.setExecutable(false, false);
        f.setReadable(true, true);
        f.setWritable(true, true);
    }
}
