// SPDX-License-Identifier: GPL-3.0-or-later
//
// The country whose Wi-Fi rules Linux asks the headset's Wi-Fi chip for: the one the user typed (the option
// wifi_country), else the one Android's Wi-Fi uses or used last (wifinets.sh country), else none: the chip's own
// default. With none known the app asks for it once, before a launch (NetworkSection.countryFirst). The launch hands it to Linux as wifi_country, two capital letters. Linux passes it to the chip before the
// first scan; the chip's firmware answers with its own rules for that country, and the driver keeps them within the
// chip's default when that names a country. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.Arrays;
import java.util.Locale;

final class WifiCountry {
    static final String KEY = "wifi_country";
    // The app's own preference: the user was asked for the country once, whatever the answer.
    static final String PREF_ASKED = "wifi_country_asked";
    static final String WHERE = "It must be the country the headset is used in: it decides which channels and how much "
            + "power Linux's Wi-Fi may use.";

    private WifiCountry() {
    }

    // Whether CODE is an ISO 3166 two-letter country code in capitals.
    static boolean valid(String code) {
        return code != null && Arrays.asList(Locale.getISOCountries()).contains(code);
    }

    // What the user typed as the option's value: a code, or "" for Android's own. IllegalArgumentException says why not.
    static String typed(String text) {
        String c = text.trim().toUpperCase(Locale.ROOT);
        if (!c.isEmpty() && !valid(c)) {
            throw new IllegalArgumentException("not a two-letter country code such as DE (the United Kingdom is GB)");
        }
        return c;
    }

    // The country in `wifinets.sh country`'s output, or null if Android has none.
    static String android(String out) {
        for (String l : out.split("\n")) {
            if (l.startsWith("OQVR_WIFI country ")) {
                String c = l.substring(18).trim();
                return valid(c) ? c : null;
            }
        }
        return null;
    }
}
