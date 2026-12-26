// SPDX-License-Identifier: GPL-3.0-or-later
//
// Android's saved Wi-Fi networks for the "pick a saved network" button: wifinets.sh's output (read as root from
// Android's own Wi-Fi store) parsed here. `list` gives names and kinds only; after the user picks one, `psk N` gives
// that network's saved passphrase, which goes straight into WifiCredential (only the derived key is kept) and is
// never shown, logged or put in a report. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

final class WifiSaved {
    static final class Net {
        final int index;
        final String kind;
        final byte[] ssid;      // null: a name this app cannot read
        final String label;

        Net(int index, String kind, byte[] ssid, String label) {
            this.index = index;
            this.kind = kind;
            this.ssid = ssid;
            this.label = label;
        }

        boolean usable() {
            return kind.equals("psk") && ssid != null;
        }
    }

    private WifiSaved() {
    }

    // The networks of `wifinets.sh list` (empty if none or the script did not finish).
    static List<Net> list(String out) {
        List<Net> nets = new ArrayList<Net>();
        boolean done = false;
        for (String l : out.split("\n")) {
            if (l.trim().equals("OQVR_WIFI_END 0")) {
                done = true;
            }
            if (!l.startsWith("OQVR_WIFI net ")) {
                continue;
            }
            String[] w = l.split(" ", 5);
            if (w.length < 4 || !w[2].matches("[0-9]{1,4}")) {
                continue;
            }
            String raw = w.length == 5 ? w[4] : "";
            byte[] ssid = ssid(raw);
            String label = ssid == null ? "(unreadable name)" : printable(ssid);
            nets.add(new Net(Integer.parseInt(w[2]), w[3], ssid, label));
        }
        return done ? nets : new ArrayList<Net>();
    }

    // The passphrase of the network NET, as `list` gave it, in `wifinets.sh psk N`'s output, or null: also when
    // Android's list has another network in that place by now. A 64-digit hex value (a raw key) is
    // returned as is; a quoted one without its quotes.
    static String passphrase(String out, Net net) {
        List<Net> now = list(out);
        if (now.size() != 1 || now.get(0).index != net.index || !Arrays.equals(now.get(0).ssid, net.ssid)) {
            return null;
        }
        String pre = "OQVR_WIFI_PSK " + net.index + " ";
        String v = null;
        for (String l : out.split("\n")) {
            if (l.startsWith(pre)) {
                if (v != null) {
                    return null;
                }
                v = l.substring(pre.length());
            }
        }
        if (v == null) {
            return null;
        }
        if (v.matches("[0-9a-fA-F]{64}")) {
            return v;
        }
        String u = unescape(v);
        if (u == null || u.length() < 2 || !u.startsWith("\"") || !u.endsWith("\"")) {
            return null;
        }
        return u.substring(1, u.length() - 1);
    }

    // An SSID as Android's store has it: "quoted UTF-8 text" or bare hex bytes. null if neither.
    static byte[] ssid(String raw) {
        String u = unescape(raw);
        if (u == null) {
            return null;
        }
        byte[] b;
        if (u.length() >= 2 && u.startsWith("\"") && u.endsWith("\"")) {
            b = u.substring(1, u.length() - 1).getBytes(Charset.forName("UTF-8"));
        } else if (u.matches("([0-9a-fA-F]{2})+")) {
            b = new byte[u.length() / 2];
            for (int i = 0; i < b.length; i++) {
                b[i] = (byte) Integer.parseInt(u.substring(2 * i, 2 * i + 2), 16);
            }
        } else {
            return null;
        }
        return b.length >= 1 && b.length <= 32 ? b : null;
    }

    // XML text as Android writes it: &quot; &amp; &lt; &gt; &apos; and numeric references. null if malformed.
    static String unescape(String s) {
        StringBuilder o = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c != '&') {
                o.append(c);
                continue;
            }
            int e = s.indexOf(';', i);
            if (e < 0 || e - i > 10) {
                return null;
            }
            String ent = s.substring(i + 1, e);
            if (ent.equals("quot")) {
                o.append('"');
            } else if (ent.equals("amp")) {
                o.append('&');
            } else if (ent.equals("lt")) {
                o.append('<');
            } else if (ent.equals("gt")) {
                o.append('>');
            } else if (ent.equals("apos")) {
                o.append('\'');
            } else if (ent.matches("#[0-9]{1,7}|#x[0-9a-fA-F]{1,6}")) {
                int point = ent.charAt(1) == 'x' ? Integer.parseInt(ent.substring(2), 16)
                        : Integer.parseInt(ent.substring(1));
                if (!Character.isValidCodePoint(point)) {
                    return null;
                }
                o.appendCodePoint(point);
            } else {
                return null;
            }
            i = e;
        }
        return o.toString();
    }

    // The name for the list: printable as UTF-8 where possible, else hex.
    static String printable(byte[] ssid) {
        String s = new String(ssid, Charset.forName("UTF-8"));
        if (java.util.Arrays.equals(s.getBytes(Charset.forName("UTF-8")), ssid) && !s.matches(".*\\p{Cntrl}.*")) {
            return s;
        }
        return "0x" + Bytes.hex(ssid);
    }
}
