// SPDX-License-Identifier: GPL-3.0-or-later
//
// The PC address for the streaming lobby, kept beside the other user settings (files/oqvr-user) and carried by
// UserBundle as pc_address: one line, HOST or HOST:PORT. Linux's lobby passes it to the WiVRn client's start script,
// which lists it as a server added by hand from the lobby's first start on (for a PC on another subnet, where its mDNS
// announcement does not reach the headset). HOST is an IPv4 address (first octet 1..223, not 127, no leading zeros) or
// a DNS host name (labels of letters, digits and inner hyphens, 1..63 characters each, at most 253 in all, not all
// digits and dots); PORT is 1..65535 without leading zeros, 9757 (WiVRn's) when left out. The headset checks the same
// rule again and leaves out anything else. Plain Java only (no Android classes), so the build's tests run it on the JDK.
package org.openquestvr.userspace;

final class PcAddress {
    static final String FILE = "pc_address";
    static final int BYTES = 256;
    static final int PORT = 9757;

    private static final String OCTET = "(25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])";
    private static final String IP4 = "(22[0-3]|2[01][0-9]|1[0-9][0-9]|[1-9][0-9]?)(\\." + OCTET + "){3}";
    private static final String LABEL = "[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?";
    private static final String NAME = LABEL + "(\\." + LABEL + ")*";
    private static final String PORT_RE = "[1-9][0-9]{0,4}";

    private PcAddress() {
    }

    // Why value (HOST or HOST:PORT) cannot be the PC address, or null.
    static String refusal(String value) {
        String host = value;
        int colon = value.lastIndexOf(':');
        if (colon >= 0) {
            String port = value.substring(colon + 1);
            host = value.substring(0, colon);
            if (!port.matches(PORT_RE) || Integer.parseInt(port) > 65535) {
                return "the port must be 1..65535 (got '" + (port.length() > 16 ? port.substring(0, 16) + "..." : port) + "')";
            }
        }
        if (host.isEmpty()) {
            return "no host";
        }
        if (host.length() > 253) {
            return "the host is longer than 253 characters";
        }
        if (host.matches("[0-9.]+")) {
            if (!host.matches(IP4) || host.startsWith("127.")) {
                return host + " is not an IPv4 host address (A.B.C.D, first part 1..223 but not 127)";
            }
        } else if (!host.matches(NAME)) {
            return host + " is not an IPv4 address or a host name (letters, digits, dots and inner hyphens)";
        }
        return null;
    }

    // The setting as typed (blanks around it ignored; empty: none) -> the file's text ("HOST:PORT\n", the port filled
    // in; "" for none). Throws with the reason when it is refused.
    static String text(String typed) throws IllegalArgumentException {
        String v = typed.trim();
        if (v.isEmpty()) {
            return "";
        }
        String why = refusal(v);
        if (why != null) {
            throw new IllegalArgumentException(why);
        }
        return (v.lastIndexOf(':') >= 0 ? v : v + ":" + PORT) + "\n";
    }

    // pc_autoconnect: whether the lobby connects to that PC by itself, "on" or "off" (no file: on). The headset reads
    // its first word; anything but "off" counts as on.
    static final String AUTO_FILE = "pc_autoconnect";
    static final int AUTO_BYTES = 16;

    static String autoText(boolean on) {
        return on ? "on\n" : "off\n";
    }

    // The setting as stored (null or "" for no file) -> on/off, with the headset's rule.
    static boolean autoOn(String stored) {
        String w = stored == null ? "" : stored.trim();
        return !w.split("\\s+")[0].equals("off");
    }
}
