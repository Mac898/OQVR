// SPDX-License-Identifier: GPL-3.0-or-later
//
// LZO1X decompression of one block of bytes, as btrfs uses it (the format: the kernel's Documentation/staging/lzo.rst).
// The input is not trusted: every read and copy is checked against both arrays. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.IOException;

final class Lzo {
    private final byte[] in;
    private final int end;
    private final byte[] out;
    private final int limit;
    private int ip;
    private int op;
    private final int start;

    private Lzo(byte[] in, int off, int len, byte[] out, int outOff, int outLen) {
        this.in = in;
        this.out = out;
        ip = off;
        end = off + len;
        op = outOff;
        start = outOff;
        limit = outOff + outLen;
    }

    // LEN bytes of IN at OFF into OUT at OUTOFF, at most OUTLEN; returns how many came out.
    static int decompress(byte[] in, int off, int len, byte[] out, int outOff, int outLen) throws IOException {
        Lzo l = new Lzo(in, off, len, out, outOff, outLen);
        l.run();
        return l.op - outOff;
    }

    private int next() throws IOException {
        if (ip >= end) {
            throw new IOException("LZO data ends early");
        }
        return in[ip++] & 0xff;
    }

    // A length continued in further bytes: 255 for each zero byte, then the last one.
    private int more(int base) throws IOException {
        int n = base;
        int b;
        while ((b = next()) == 0) {
            n += 255;
            if (n > limit) {
                throw new IOException("LZO length out of range");
            }
        }
        return n + b;
    }

    private void literals(int n) throws IOException {
        if (n > end - ip || n > limit - op) {
            throw new IOException("LZO literals out of range");
        }
        System.arraycopy(in, ip, out, op, n);
        ip += n;
        op += n;
    }

    private void match(int distance, int n) throws IOException {
        if (distance > op - start || n > limit - op) {
            throw new IOException("LZO match out of range");
        }
        for (int i = 0; i < n; i++, op++) {
            out[op] = out[op - distance];
        }
    }

    private void run() throws IOException {
        // The literals copied by the last instruction: 0 to 3 with a match, 4 for a literal run.
        int state = 0;
        int t = next();
        if (t > 17) {
            t -= 17;
            literals(t);
            state = Math.min(t, 4);
            t = next();
        }
        while (true) {
            int tail;
            if (t < 16 && state == 0) {
                literals((t == 0 ? more(15) : t) + 3);
                state = 4;
                t = next();
                continue;
            } else if (t < 16) {
                tail = t & 3;
                int d = (t >> 2) + (next() << 2) + 1;
                if (state == 4) {
                    match(d + 2048, 3);
                } else {
                    match(d, 2);
                }
            } else if (t >= 64) {
                tail = t & 3;
                match(((t >> 2) & 7) + (next() << 3) + 1, (t >> 5) + 1);
            } else {
                boolean far = t < 32;
                int mask = far ? 7 : 31;
                int n = ((t & mask) == 0 ? more(mask) : t & mask) + 2;
                int w = next();
                w |= next() << 8;
                tail = w & 3;
                int d = (w >> 2) + (far ? (t & 8) << 11 : 1);
                if (far && d == 0) {
                    return;     // the end mark
                }
                match(far ? d + 16384 : d, n);
            }
            literals(tail);
            state = tail;
            t = next();
        }
    }
}
