// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wi-Fi network Linux joins: a wpa_supplicant network block made from the network name and its passphrase.
// Only the derived key is kept (WPA's PBKDF2-HMAC-SHA1 of the passphrase over the network name, 4096 rounds, 32
// bytes, as wpa_passphrase computes it), never the passphrase. The name is written in hex, so any byte in it is safe.
// The file is mode 0600 in the app's private storage; the launch carries it to RAM on the headset, and oqvr-bringup
// deletes it there once wpa_supplicant has read it. Never logged.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.Charset;
import java.security.GeneralSecurityException;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

final class WifiCredential {
    static final String FILE = "wpa_supplicant.conf";

    private WifiCredential() {
    }

    // null if the pair is usable, else why not.
    static String check(String ssid, String passphrase) {
        return check(ssid.getBytes(Charset.forName("UTF-8")), passphrase);
    }

    static String check(byte[] s, String passphrase) {
        if (s.length < 1 || s.length > 32) {
            return "the network name must be 1 to 32 bytes";
        }
        if (passphrase.matches("[0-9a-fA-F]{64}")) {
            return null;
        }
        if (passphrase.length() < 8 || passphrase.length() > 63 || !passphrase.matches("[\\x20-\\x7e]+")) {
            return "the passphrase must be 8 to 63 printable ASCII characters (or the 64-digit hex key)";
        }
        return null;
    }

    static byte[] psk(String ssid, String passphrase) throws GeneralSecurityException {
        return psk(ssid.getBytes(Charset.forName("UTF-8")), passphrase);
    }

    // The salt is the network name's bytes (a name Android saved as hex bytes is taken as those bytes).
    static byte[] psk(byte[] salt, String passphrase) throws GeneralSecurityException {
        if (passphrase.matches("[0-9a-fA-F]{64}")) {
            byte[] k = new byte[32];
            for (int i = 0; i < 32; i++) {
                k[i] = (byte) Integer.parseInt(passphrase.substring(2 * i, 2 * i + 2), 16);
            }
            return k;
        }
        Mac mac = Mac.getInstance("HmacSHA1");
        mac.init(new SecretKeySpec(passphrase.getBytes(Charset.forName("US-ASCII")), "HmacSHA1"));
        byte[] out = new byte[32];
        for (int block = 1, done = 0; done < 32; block++) {
            mac.update(salt);
            mac.update(new byte[] {(byte) (block >>> 24), (byte) (block >>> 16), (byte) (block >>> 8), (byte) block});
            byte[] u = mac.doFinal();
            byte[] t = u.clone();
            for (int i = 1; i < 4096; i++) {
                u = mac.doFinal(u);
                for (int j = 0; j < t.length; j++) {
                    t[j] ^= u[j];
                }
            }
            int n = Math.min(t.length, 32 - done);
            System.arraycopy(t, 0, out, done, n);
            done += n;
        }
        return out;
    }

    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) {
            s.append(String.format(java.util.Locale.ROOT, "%02x", x & 0xff));
        }
        return s.toString();
    }

    static String conf(String ssid, String passphrase) throws GeneralSecurityException {
        return conf(ssid.getBytes(Charset.forName("UTF-8")), passphrase);
    }

    static String conf(byte[] ssid, String passphrase) throws GeneralSecurityException {
        return "network={\n\tssid=" + hex(ssid) + "\n\tscan_ssid=1\n"
                + "\tkey_mgmt=WPA-PSK\n\tieee80211w=1\n\tpsk=" + hex(psk(ssid, passphrase)) + "\n}\n";
    }

    // Written to a temp file (0600) and renamed over the old one.
    static void store(File dir, String ssid, String passphrase) throws IOException, GeneralSecurityException {
        store(dir, ssid.getBytes(Charset.forName("UTF-8")), passphrase);
    }

    static void store(File dir, byte[] ssid, String passphrase) throws IOException, GeneralSecurityException {
        String text = conf(ssid, passphrase);
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("cannot make " + dir.getName());
        }
        File tmp = new File(dir, FILE + ".new");
        FileOutputStream out = new FileOutputStream(tmp);
        try {
            tmp.setReadable(false, false);
            tmp.setWritable(false, false);
            tmp.setReadable(true, true);
            tmp.setWritable(true, true);
            out.write(text.getBytes(Charset.forName("US-ASCII")));
            out.getFD().sync();
        } finally {
            out.close();
        }
        if (!tmp.renameTo(new File(dir, FILE))) {
            tmp.delete();
            throw new IOException("cannot store the Wi-Fi credential");
        }
    }

    static boolean isSet(File dir) {
        return new File(dir, FILE).isFile();
    }

    static void forget(File dir) {
        new File(dir, FILE).delete();
    }
}
