// SPDX-License-Identifier: GPL-3.0-or-later
//
// The user's settings for Linux, carried in RAM: a small cpio archive (newc, gzip'd) that the launch appends to the
// APK's initramfs. The kernel unpacks it after the main archive, so the files land in /etc/oqvr/user of the RAM root,
// where oqvr-bringup reads them (client, optics.json, root_hash, wpa_supplicant.conf, and the SSH settings of
// SshSettings: authorized_keys, host_ed25519, ssh_from; usb_shell, the USB debug shell switch the init reads;
// wivrn_key, the streaming client's pairing key of WivrnKey; lobby_controllers, on|off for the lobby's controllers;
// lobby_6dof, on|off for the lobby's 6DoF tracking; audio, speaker|headphone|bluetooth|off for the sound; mic, haptics and
// proximity, each on|off for the microphone, the controllers' vibration and the proximity sensor's sleep;
// pc_address, the PC the streaming lobby lists from its start, and pc_autoconnect, on|off for connecting to it by
// itself, of PcAddress, whose pc_set marks the app's last change of the address; utc_offset, the time zone, of
// UtcOffset; launch_id, the launch's tag, 32 hex digits made anew for every launch: the init writes it into
// Linux's log, so the report after the return can tell this launch's log from an earlier session's; volume_mount,
// on|off: on when the launch gives Linux the read-write volume, which stage 2 then mounts on its home and state
// directories; beacon, legacy|enable: the syncboss MCU's beacon command form for this Quest OS build, of Versions.beacon,
// which the init passes on to the controller link; bluetooth, last|on|off;
// stream_low_delay and stream_decode_guard, on|off, and stream_detail, 100|120|140, for the stream from a PC;
// wifi_power_save, auto|off|on;
// wifi_country, the two-letter country of WifiCountry whose Wi-Fi rules the chip is asked for; auto_sleep, on|off for
// sleeping by itself when the headset is taken off).
// It is padded with zeros to a fixed slot (the kernel skips zero padding between archives), so the initramfs always
// has the length the APK's device tree names and nothing in the device tree changes per user.
//
// Only the known names are taken, each a regular file of bounded size; the directory is 0700 and every file 0600,
// owned by root. Nothing here is logged.
package org.openquestvr.userspace;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.Charset;
import java.util.zip.GZIPOutputStream;

final class UserBundle {
    static final String DIR = "etc/oqvr/user";
    // The files oqvr-bringup reads, in archive order, with their size limits.
    static final String[] NAMES = {"client", "optics.json", "root_hash", "wpa_supplicant.conf",
        SshSettings.KEYS, SshSettings.HOST, SshSettings.FROM, "usb_shell", "wivrn_key", "lobby_controllers",
        "lobby_6dof", "audio", "mic", "haptics", "proximity", "pc_address", "pc_autoconnect", "launch_id",
        "volume_mount", "beacon", "bluetooth", "stream_low_delay", "stream_decode_guard", "stream_detail",
        "wifi_power_save", "wifi_country", "auto_sleep", PcAddress.MARK_FILE, UtcOffset.FILE};
    static final int[] LIMITS = {64, 65536, 256, 4096, SshSettings.KEYS_BYTES, 4096, SshSettings.FROM_BYTES, 16, 1024,
        16, 16, 16, 16, 16, 16, 256, 16, 64, 16, 16, 16, 16, 16, 16, 16, 16, 16, PcAddress.MARK_BYTES, UtcOffset.BYTES};
    static final int S_IFDIR = 0040000, S_IFREG = 0100000;

    private UserBundle() {
    }

    // The padded archive of the files of src that are in NAMES (missing ones are left out: the image's defaults or
    // a SKIP stand in for them).
    static byte[] build(File src, int slot) throws IOException {
        ByteArrayOutputStream cpio = new ByteArrayOutputStream();
        int ino = 1;
        entry(cpio, ino++, DIR, S_IFDIR | 0700, new byte[0]);
        for (int i = 0; i < NAMES.length; i++) {
            File f = new File(src, NAMES[i]);
            if (!f.isFile()) {
                continue;
            }
            if (f.length() > LIMITS[i]) {
                throw new IOException(NAMES[i] + " is " + f.length() + " bytes, larger than " + LIMITS[i] + " bytes");
            }
            entry(cpio, ino++, DIR + "/" + NAMES[i], S_IFREG | 0600, Bytes.read(new FileInputStream(f), LIMITS[i]));
        }
        entry(cpio, 0, "TRAILER!!!", 0, new byte[0]);
        while (cpio.size() % 512 != 0) {
            cpio.write(0);
        }
        ByteArrayOutputStream gz = new ByteArrayOutputStream();
        GZIPOutputStream z = new GZIPOutputStream(gz);
        z.write(cpio.toByteArray());
        z.close();
        byte[] packed = gz.toByteArray();
        if (packed.length > slot) {
            throw new IOException("the settings take " + packed.length + " bytes, more than the " + slot + "-byte slot");
        }
        byte[] out = new byte[slot];
        System.arraycopy(packed, 0, out, 0, packed.length);
        return out;
    }

    private static void entry(ByteArrayOutputStream out, int ino, String name, int mode, byte[] data) {
        byte[] n = (name + "\0").getBytes(Charset.forName("US-ASCII"));
        int[] fields = {ino, mode, 0, 0, 1, 0, data.length, 0, 0, 0, 0, n.length, 0};
        StringBuilder h = new StringBuilder("070701");
        for (int f : fields) {
            h.append(String.format(java.util.Locale.ROOT, "%08x", f));
        }
        byte[] hb = h.toString().getBytes(Charset.forName("US-ASCII"));
        out.write(hb, 0, hb.length);
        out.write(n, 0, n.length);
        while (out.size() % 4 != 0) {
            out.write(0);
        }
        out.write(data, 0, data.length);
        while (out.size() % 4 != 0) {
            out.write(0);
        }
    }
}
