// SPDX-License-Identifier: GPL-3.0-or-later
//
// Little-endian numbers in byte arrays, and the CRC-32C btrfs uses. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class Le {
    private static final int[] CRC = new int[8 * 256];

    static {
        for (int i = 0; i < 256; i++) {
            int c = i;
            for (int k = 0; k < 8; k++) {
                c = (c & 1) != 0 ? c >>> 1 ^ 0x82f63b78 : c >>> 1;
            }
            CRC[i] = c;
        }
        for (int i = 256; i < CRC.length; i++) {
            CRC[i] = CRC[i - 256] >>> 8 ^ CRC[CRC[i - 256] & 0xff];
        }
    }

    private Le() {
    }

    static int u16(byte[] b, int o) {
        return b[o] & 0xff | (b[o + 1] & 0xff) << 8;
    }

    static int i32(byte[] b, int o) {
        return u16(b, o) | u16(b, o + 2) << 16;
    }

    static long u32(byte[] b, int o) {
        return i32(b, o) & 0xffffffffL;
    }

    static long i64(byte[] b, int o) {
        return u32(b, o) | (long) i32(b, o + 4) << 32;
    }

    static ByteBuffer buffer(int size) {
        return ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
    }

    // The CRC-32C (Castagnoli) of LEN bytes, eight at a time.
    static int crc32c(byte[] b, int off, int len) {
        int c = -1;
        int o = off;
        int end = off + len;
        for (; end - o >= 8; o += 8) {
            c ^= i32(b, o);
            c = CRC[7 * 256 + (c & 0xff)] ^ CRC[6 * 256 + (c >>> 8 & 0xff)] ^ CRC[5 * 256 + (c >>> 16 & 0xff)]
                    ^ CRC[4 * 256 + (c >>> 24)] ^ CRC[3 * 256 + (b[o + 4] & 0xff)] ^ CRC[2 * 256 + (b[o + 5] & 0xff)]
                    ^ CRC[256 + (b[o + 6] & 0xff)] ^ CRC[b[o + 7] & 0xff];
        }
        for (; o < end; o++) {
            c = c >>> 8 ^ CRC[(c ^ b[o]) & 0xff];
        }
        return ~c;
    }
}
