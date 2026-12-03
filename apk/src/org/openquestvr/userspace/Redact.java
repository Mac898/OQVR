// SPDX-License-Identifier: GPL-3.0-or-later
//
// The report's redaction: the same rules as the headset's own report tool (initramfs/oqvr-report, its awk `redact`),
// line for line, so a report made here and one made on Linux hide the same things: MAC addresses; IPv4 addresses
// except 0.0.0.0, 127.0.0.1, the USB link 10.42.0.1 / 10.42.0.2 and 255.255.255.x netmasks; IPv6 addresses; SSIDs;
// `.local` host names; host= / server= / hostname= values; PIN numbers. On top of the patterns, the exact strings of
// the user's own secrets (the Wi-Fi key and network name, the root password's hash, the SSH host key, the public keys)
// are replaced wherever they appear, and control characters are dropped. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class Redact {
    static final String SECRET = "<secret>";

    private static final Pattern MAC = Pattern.compile(
            "[0-9A-Fa-f][0-9A-Fa-f]([:-][0-9A-Fa-f][0-9A-Fa-f])([:-][0-9A-Fa-f][0-9A-Fa-f])"
            + "([:-][0-9A-Fa-f][0-9A-Fa-f])([:-][0-9A-Fa-f][0-9A-Fa-f])([:-][0-9A-Fa-f][0-9A-Fa-f])");
    private static final Pattern V4 = Pattern.compile("[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+");
    private static final Pattern V6 = Pattern.compile("[0-9A-Fa-f]*:[0-9A-Fa-f:]*");
    private static final Pattern LOCAL = Pattern.compile("[A-Za-z0-9][A-Za-z0-9-]*\\.local");
    private static final Pattern HOST = Pattern.compile(
            "([Hh][Oo][Ss][Tt]|[Ss][Ee][Rr][Vv][Ee][Rr]|[Hh][Oo][Ss][Tt][Nn][Aa][Mm][Ee])[=:] ?[^ ,;\"']+");
    private static final Pattern PIN = Pattern.compile("[Pp][Ii][Nn]([=:] ?| )[0-9][0-9][0-9][0-9]+");
    private static final Pattern SSID_DQ = Pattern.compile("[Ss][Ss][Ii][Dd]=\"[^\"]*\"");
    private static final Pattern SSID_SQ = Pattern.compile("[Ss][Ss][Ii][Dd] '[^']*'");
    private static final Pattern SSID_REST = Pattern.compile("[Ss][Ss][Ii][Dd](=|: ).*$");

    private final List<String> secrets = new ArrayList<String>();

    // secrets: exact strings never to appear (shorter than 4 characters: ignored).
    Redact(List<String> secrets) {
        for (String s : secrets) {
            if (s != null && s.length() >= 4 && !this.secrets.contains(s)) {
                this.secrets.add(s);
            }
        }
        // Longest first, so a secret that contains another is replaced whole.
        java.util.Collections.sort(this.secrets, new java.util.Comparator<String>() {
            @Override
            public int compare(String a, String b) {
                return b.length() - a.length();
            }
        });
    }

    // A whole text: each line through line(), control characters (except tab) dropped, the secrets replaced first.
    String text(String in) {
        StringBuilder out = new StringBuilder(in.length());
        int start = 0;
        while (start <= in.length()) {
            int nl = in.indexOf('\n', start);
            String l = nl < 0 ? in.substring(start) : in.substring(start, nl);
            if (nl < 0 && l.isEmpty()) {
                break;
            }
            out.append(line(scrub(clean(l)))).append('\n');
            if (nl < 0) {
                break;
            }
            start = nl + 1;
        }
        return out.toString();
    }

    String scrub(String s) {
        for (String x : secrets) {
            s = s.replace(x, SECRET);
        }
        return s;
    }

    static String clean(String s) {
        StringBuilder b = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c >= 0x20 && c != 0x7f || c == '\t') {
                b.append(c);
            }
        }
        return b.toString();
    }

    // One line through oqvr-report's rules, in its order.
    static String line(String s) {
        s = SSID_DQ.matcher(s).replaceAll("ssid=\"<ssid>\"");
        s = SSID_SQ.matcher(s).replaceAll("SSID '<ssid>'");
        s = SSID_REST.matcher(s).replaceAll("ssid=<ssid>");
        s = sweep(s, MAC, "xx:xx:xx:xx:xx:xx");
        s = sweep(s, V4, "v4");
        s = sweep(s, V6, "v6");
        s = sweep(s, LOCAL, "<host>.local");
        s = sweep(s, HOST, "host=<host>");
        s = sweep(s, PIN, "PIN <pin>");
        return s;
    }

    // awk's sweep(): each match from the left judged by its neighbours (kind v4, v6) or replaced (any other kind).
    private static String sweep(String s, Pattern re, String kind) {
        StringBuilder out = new StringBuilder();
        while (true) {
            Matcher m = re.matcher(s);
            if (!m.find()) {
                break;
            }
            int a = m.start();
            int e = m.end();
            String hit = s.substring(a, e);
            String pre = a > 0 ? s.substring(a - 1, a) : "";
            String post = e < s.length() ? s.substring(e, e + 1) : "";
            boolean ok = false;
            if (kind.equals("v4")) {
                String post2 = e + 1 < s.length() ? s.substring(e + 1, e + 2) : "";
                if (pre.matches("[0-9.]") || post.matches("[0-9]") || (post.equals(".") && post2.matches("[0-9]"))) {
                    ok = true;
                } else if (hit.equals("0.0.0.0") || hit.equals("127.0.0.1") || hit.equals("10.42.0.1")
                        || hit.equals("10.42.0.2") || hit.matches("255\\.255\\.255\\.[0-9]+")) {
                    ok = true;
                }
                out.append(s, 0, a).append(ok ? hit : "<ipv4>");
            } else if (kind.equals("v6")) {
                int colons = 0;
                for (int i = 0; i < hit.length(); i++) {
                    if (hit.charAt(i) == ':') {
                        colons++;
                    }
                }
                if (pre.matches("[0-9A-Za-z_]") || post.matches("[G-Zg-z_]")) {
                    ok = true;
                } else if (!hit.contains("::") && colons < 5) {
                    ok = true;
                } else if (!Pattern.compile("[0-9A-Fa-f][0-9A-Fa-f]").matcher(hit).find()) {
                    ok = true;
                }
                out.append(s, 0, a).append(ok ? hit : "<ipv6>");
            } else {
                out.append(s, 0, a).append(kind);
            }
            s = s.substring(e);
        }
        return out.append(s).toString();
    }
}
