// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the user chose for a launch, read once from the options when the launch starts, and the small files Linux gets
// it as (one word each, among the user's settings). Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.LinkedHashMap;
import java.util.Map;

final class LaunchOptions {
    final boolean wifiOff;      // Android's Wi-Fi off before the launch
    final boolean carryFiles;   // this headset's firmware and calibration go to Linux
    final boolean volume;       // the read-write volume goes to Linux
    final boolean addon;        // the read-only add-on image goes to Linux
    private final Map<String, ?> prefs;

    // PREFS: the options as the preferences hold them; one never set has its default.
    LaunchOptions(Map<String, ?> prefs) {
        this.prefs = prefs;
        wifiOff = on(SettingsStore.WIFI_OFF);
        carryFiles = on(SettingsStore.CARRY_FILES);
        volume = Volume.forLinux(on(Volume.OPT_FOR_LINUX));
        addon = on(Volume.OPT_ADDON);
    }

    private boolean on(String key) {
        Object v = prefs.get(key);
        return v instanceof Boolean ? (Boolean) v : SettingsStore.defaultOn(key);
    }

    private String text(String key) {
        Object v = prefs.get(key);
        return v instanceof String ? (String) v : null;
    }

    // The sound: anything but a known value is the default, the speaker.
    static String audio(String v) {
        return SettingsStore.known(SettingsStore.AUDIO_VALUES, v) ? v : "speaker";
    }

    // Bluetooth in Linux: anything but a known value is the default, `last`: as it was when Linux last ran, off until
    // it was turned on there once.
    static String bluetooth(String v) {
        return SettingsStore.known(SettingsStore.BLUETOOTH_VALUES, v) ? v : "last";
    }

    // The size the PC renders a stream at, in %: anything but a known value is the default, 100.
    static String detail(String v) {
        return SettingsStore.known(SettingsStore.DETAIL_VALUES, v) ? v : "100";
    }

    // The Wi-Fi radio's power saving in Linux: anything but a known value is the default, `auto`: off while a client
    // streams.
    static String wifiPowerSave(String v) {
        return SettingsStore.known(SettingsStore.WIFI_PS_VALUES, v) ? v : "auto";
    }

    // The country the user typed for Linux's Wi-Fi, or null: Android's own (Launcher asks for it).
    String wifiCountry() {
        String c = text(WifiCountry.KEY);
        return WifiCountry.valid(c) ? c : null;
    }

    // NAME -> text of the settings files that carry the options to Linux.
    Map<String, String> files() {
        Map<String, String> m = new LinkedHashMap<String, String>();
        m.put("client", on(SettingsStore.LOBBY) ? "lobby\n" : "none\n");
        m.put("usb_shell", word(SettingsStore.USB_SHELL));
        for (String same : new String[] {"lobby_controllers", "lobby_6dof", "mic", "haptics", "proximity", SettingsStore.AUTO_SLEEP,
            SettingsStore.LOW_DELAY, SettingsStore.DECODE_GUARD}) {
            m.put(same, word(same));
        }
        m.put("audio", audio(text(SettingsStore.AUDIO)) + "\n");
        m.put("bluetooth", bluetooth(text(SettingsStore.BLUETOOTH)) + "\n");
        m.put("stream_detail", detail(text(SettingsStore.DETAIL)) + "\n");
        m.put("wifi_power_save", wifiPowerSave(text(SettingsStore.WIFI_PS)) + "\n");
        // With the volume, Linux keeps its home and state directories there; without it, in RAM.
        m.put("volume_mount", Volume.mountSetting(volume, Volume.REQUIRED, Volume.RETURN_IF_NOT_MOUNTED));
        return m;
    }

    private String word(String key) {
        return on(key) ? "on\n" : "off\n";
    }
}
