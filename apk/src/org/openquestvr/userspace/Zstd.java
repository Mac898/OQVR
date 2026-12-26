// SPDX-License-Identifier: GPL-3.0-or-later
//
// Decompression of one Zstandard frame (RFC 8878) into an array that is also its window: enough for btrfs, whose
// compressed extents hold at most 128 KiB each. No dictionaries. The input is not trusted: every table, length and
// distance is checked. An object holds the tables and is used by one thread. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class Zstd {
    private static final int BLOCK_MAX = 1 << 17;
    private static final int HUF_LOG = 11;

    private static final int[] LL_BASE = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28,
        32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
    private static final int[] LL_BITS = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6,
        7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    private static final int[] ML_BASE = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
        24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027,
        2051, 4099, 8195, 16387, 32771, 65539};
    private static final int[] ML_BITS = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    private static final short[] LL_DEFAULT = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2,
        2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
    private static final short[] ML_DEFAULT = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
    private static final short[] OF_DEFAULT = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
        -1, -1, -1, -1, -1};

    // One FSE decoding table (RFC 8878, 4.1.1).
    private static final class Fse {
        final byte[] symbol;
        final byte[] bits;
        final short[] base;
        int log = -1;           // -1: not there

        Fse(int maxLog) {
            symbol = new byte[1 << maxLog];
            bits = new byte[1 << maxLog];
            base = new short[1 << maxLog];
        }

        void one(int s) {
            symbol[0] = (byte) s;
            bits[0] = 0;
            base[0] = 0;
            log = 0;
        }

        void build(short[] norm, int symbols, int tableLog) throws IOException {
            int size = 1 << tableLog;
            int high = size - 1;
            int[] next = new int[symbols];
            for (int s = 0; s < symbols; s++) {
                if (norm[s] == -1) {
                    symbol[high--] = (byte) s;
                    next[s] = 1;
                } else {
                    next[s] = norm[s];
                }
            }
            int step = (size >> 1) + (size >> 3) + 3;
            int pos = 0;
            for (int s = 0; s < symbols; s++) {
                for (int i = 0; i < norm[s]; i++) {
                    symbol[pos] = (byte) s;
                    do {
                        pos = (pos + step) & (size - 1);
                    } while (pos > high);
                }
            }
            if (pos != 0) {
                throw bad("table");
            }
            for (int i = 0; i < size; i++) {
                int n = next[symbol[i] & 0xff]++;
                int b = tableLog - (31 - Integer.numberOfLeadingZeros(n));
                bits[i] = (byte) b;
                base[i] = (short) ((n << b) - size);
            }
            log = tableLog;
        }
    }

    private final Fse ll = new Fse(9);
    private final Fse of = new Fse(8);
    private final Fse ml = new Fse(9);
    private final Fse weightsTable = new Fse(6);
    private final short[] norm = new short[256];
    private final int[] weights = new int[256];
    private final byte[] hufSymbol = new byte[1 << HUF_LOG];
    private final byte[] hufBits = new byte[1 << HUF_LOG];
    private int hufLog;         // 0: no table yet
    private final byte[] lits = new byte[BLOCK_MAX];
    private int litCount;
    private final int[] rep = new int[3];

    private byte[] in;
    private ByteBuffer words;
    private int ip;
    private int end;
    private byte[] out;
    private int op;

    // The backward bit stream: bitPos bits are left before byte bitBase; reads past its start give zeros.
    private int bitBase;
    private int bitPos;

    private static IOException bad(String what) {
        return new IOException("zstd data is damaged (" + what + ")");
    }

    // The frame in LEN bytes of IN at OFF (what follows the frame is ignored) into OUT from 0; returns its size.
    int decompress(byte[] in, int off, int len, byte[] out) throws IOException {
        this.in = in;
        this.out = out;
        words = ByteBuffer.wrap(in).order(ByteOrder.LITTLE_ENDIAN);
        ip = off;
        end = off + len;
        op = 0;
        if (le(4) != 0xfd2fb528L) {
            throw bad("no frame");
        }
        int desc = (int) le(1);
        boolean single = (desc & 0x20) != 0;
        if ((desc & 8) != 0) {
            throw bad("frame header");
        }
        if (!single) {
            le(1);              // the window size: the whole output is kept
        }
        int[] dictBytes = {0, 1, 2, 4};
        if (le(dictBytes[desc & 3]) != 0) {
            throw bad("needs a dictionary");
        }
        int[] sizeBytes = {single ? 1 : 0, 2, 4, 8};
        le(sizeBytes[desc >> 6]);
        hufLog = 0;
        ll.log = -1;
        of.log = -1;
        ml.log = -1;
        rep[0] = 1;
        rep[1] = 4;
        rep[2] = 8;
        while (true) {
            int h = (int) le(3);
            int size = h >> 3;
            switch ((h >> 1) & 3) {
                case 0:
                    room(size);
                    need(size);
                    System.arraycopy(in, ip, out, op, size);
                    ip += size;
                    op += size;
                    break;
                case 1:
                    room(size);
                    need(1);
                    java.util.Arrays.fill(out, op, op + size, in[ip++]);
                    op += size;
                    break;
                case 2:
                    if (size > BLOCK_MAX) {
                        throw bad("block size");
                    }
                    need(size);
                    block(ip + size);
                    ip += size;
                    break;
                default:
                    throw bad("block type");
            }
            if ((h & 1) != 0) {
                return op;
            }
        }
    }

    private void need(int n) throws IOException {
        if (n < 0 || n > end - ip) {
            throw bad("it ends early");
        }
    }

    private void room(int n) throws IOException {
        if (n < 0 || n > out.length - op) {
            throw bad("more data than its extent holds");
        }
    }

    // N bytes little-endian.
    private long le(int n) throws IOException {
        need(n);
        long v = 0;
        for (int i = 0; i < n; i++) {
            v |= (in[ip++] & 0xffL) << (8 * i);
        }
        return v;
    }

    private void block(int stop) throws IOException {
        int frameEnd = end;
        int blockStart = ip;
        end = stop;
        literals();
        sequences();
        end = frameEnd;
        ip = blockStart;
    }

    // --- bits, read backwards -----------------------------------------------------------------------------------------

    private void bitsFrom(int from, int to) throws IOException {
        if (to <= from || in[to - 1] == 0) {
            throw bad("bit stream");
        }
        bitBase = from;
        bitPos = (to - from) * 8 - 8 + (31 - Integer.numberOfLeadingZeros(in[to - 1] & 0xff));
    }

    // The N bits (at most 31) before bit position POS + N.
    private int at(int pos, int n) {
        if (pos < 0) {
            int have = pos + n;
            return have <= 0 ? 0 : at(0, have) << -pos;
        }
        int i = bitBase + (pos >> 3);
        long w;
        if (i + 8 <= in.length) {
            w = words.getLong(i);
        } else {
            w = 0;
            for (int k = 0; i + k < in.length; k++) {
                w |= (in[i + k] & 0xffL) << (8 * k);
            }
        }
        return (int) (w >>> (pos & 7)) & ((1 << n) - 1);
    }

    private int bits(int n) {
        bitPos -= n;
        return n == 0 ? 0 : at(bitPos, n);
    }

    // --- tables -------------------------------------------------------------------------------------------------------

    // An FSE table description at ip (RFC 8878, 4.1.1), read forwards.
    private void readFse(Fse t, int maxLog, int maxSymbol) throws IOException {
        int bit = 0;
        int log = forward(bit, 4) + 5;
        bit += 4;
        if (log > maxLog) {
            throw bad("table size");
        }
        int left = (1 << log) + 1;
        int s = 0;
        while (left > 1) {
            if (s > maxSymbol) {
                throw bad("table symbols");
            }
            int n = 32 - Integer.numberOfLeadingZeros(left);
            int v = forward(bit, n);
            int low = v & ((1 << (n - 1)) - 1);
            int spare = (1 << n) - 1 - left;
            if (low < spare) {
                v = low;
                bit += n - 1;
            } else {
                if (v >= 1 << (n - 1)) {
                    v -= spare;
                }
                bit += n;
            }
            int p = v - 1;
            left -= Math.abs(p);
            if (left < 1) {
                throw bad("table counts");
            }
            norm[s++] = (short) p;
            if (p == 0) {
                int r;
                do {
                    r = forward(bit, 2);
                    bit += 2;
                    if (s + r > maxSymbol + 1) {
                        throw bad("table symbols");
                    }
                    for (int i = 0; i < r; i++) {
                        norm[s++] = 0;
                    }
                } while (r == 3);
            }
        }
        int bytes = (bit + 7) >> 3;
        need(bytes);
        ip += bytes;
        t.build(norm, s, log);
    }

    private int forward(int bit, int n) {
        int v = 0;
        for (int i = 0; i < 3; i++) {
            int k = ip + (bit >> 3) + i;
            v |= k < end ? (in[k] & 0xff) << (8 * i) : 0;
        }
        return v >> (bit & 7) & ((1 << n) - 1);
    }

    // The Huffman table's weights at ip (RFC 8878, 4.2.1), then the table.
    private void readHuffman() throws IOException {
        int head = (int) le(1);
        int count;
        if (head >= 128) {
            count = head - 127;
            need((count + 1) / 2);
            for (int i = 0; i < count; i++) {
                int b = in[ip + i / 2] & 0xff;
                weights[i] = (i & 1) == 0 ? b >> 4 : b & 15;
            }
            ip += (count + 1) / 2;
        } else {
            need(head);
            int stop = ip + head;
            int outer = end;
            end = stop;
            readFse(weightsTable, 6, 12);
            end = outer;
            bitsFrom(ip, stop);
            Fse t = weightsTable;
            int a = bits(t.log);
            int b = bits(t.log);
            count = 0;
            while (true) {
                if (count > 253 || bitPos < 0) {
                    throw bad("Huffman weights");
                }
                weights[count++] = t.symbol[a];
                a = t.base[a] + bits(t.bits[a]);
                if (bitPos < 0) {
                    weights[count++] = t.symbol[b];
                    break;
                }
                weights[count++] = t.symbol[b];
                b = t.base[b] + bits(t.bits[b]);
                if (bitPos < 0) {
                    weights[count++] = t.symbol[a];
                    break;
                }
            }
            ip = stop;
        }
        int sum = 0;
        for (int i = 0; i < count; i++) {
            if (weights[i] > HUF_LOG) {
                throw bad("Huffman weights");
            }
            sum += weights[i] == 0 ? 0 : 1 << (weights[i] - 1);
        }
        if (sum == 0 || count > 255) {
            throw bad("Huffman weights");
        }
        int log = 32 - Integer.numberOfLeadingZeros(sum);
        int rest = (1 << log) - sum;
        if (log > HUF_LOG || Integer.bitCount(rest) != 1) {
            throw bad("Huffman weights");
        }
        weights[count++] = 32 - Integer.numberOfLeadingZeros(rest);
        int pos = 0;
        for (int w = 1; w <= log; w++) {
            for (int s = 0; s < count; s++) {
                if (weights[s] == w) {
                    int n = 1 << (w - 1);
                    for (int i = 0; i < n; i++, pos++) {
                        hufSymbol[pos] = (byte) s;
                        hufBits[pos] = (byte) (log + 1 - w);
                    }
                }
            }
        }
        hufLog = log;
    }

    // --- literals -----------------------------------------------------------------------------------------------------

    private void literals() throws IOException {
        need(1);
        int b = in[ip] & 0xff;
        int type = b & 3;
        int form = (b >> 2) & 3;
        if (type < 2) {
            int n = (int) ((form & 1) == 0 ? le(1) >> 3 : form == 1 ? le(2) >> 4 : le(3) >> 4);
            if (n > BLOCK_MAX) {
                throw bad("literals");
            }
            if (type == 0) {
                need(n);
                System.arraycopy(in, ip, lits, 0, n);
                ip += n;
            } else {
                need(1);
                java.util.Arrays.fill(lits, 0, n, in[ip++]);
            }
            litCount = n;
            return;
        }
        int width = form < 2 ? 10 : form == 2 ? 14 : 18;
        long h = le(form < 2 ? 3 : form == 2 ? 4 : 5) >> 4;
        int n = (int) h & ((1 << width) - 1);
        int size = (int) (h >> width) & ((1 << width) - 1);
        need(size);
        if (n > BLOCK_MAX) {
            throw bad("literals");
        }
        int stop = ip + size;
        int outer = end;
        end = stop;
        if (type == 2) {
            readHuffman();
        } else if (hufLog == 0) {
            throw bad("no Huffman table");
        }
        if (form == 0) {
            huffman(ip, stop, 0, n);
        } else {
            int a = (int) le(2);
            int c = (int) le(2);
            int d = (int) le(2);
            int each = (n + 3) / 4;
            if (a + c + d > stop - ip || 3 * each > n) {
                throw bad("literal streams");
            }
            huffman(ip, ip + a, 0, each);
            huffman(ip + a, ip + a + c, each, 2 * each);
            huffman(ip + a + c, ip + a + c + d, 2 * each, 3 * each);
            huffman(ip + a + c + d, stop, 3 * each, n);
        }
        end = outer;
        ip = stop;
        litCount = n;
    }

    private void huffman(int from, int to, int outFrom, int outTo) throws IOException {
        bitsFrom(from, to);
        int log = hufLog;
        int pos = bitPos;
        for (int i = outFrom; i < outTo; i++) {
            int e = at(pos - log, log);
            lits[i] = hufSymbol[e];
            pos -= hufBits[e];
        }
        if (pos != 0) {
            throw bad("literal stream");
        }
    }

    // --- sequences ----------------------------------------------------------------------------------------------------

    private void table(int mode, Fse t, int maxLog, short[] def, int defLog, int maxSymbol) throws IOException {
        switch (mode) {
            case 0:
                t.build(def, def.length, defLog);
                break;
            case 1:
                int s = (int) le(1);
                if (s > maxSymbol) {
                    throw bad("table symbols");
                }
                t.one(s);
                break;
            case 2:
                readFse(t, maxLog, maxSymbol);
                break;
            default:
                if (t.log < 0) {
                    throw bad("no table to repeat");
                }
        }
    }

    private void sequences() throws IOException {
        int n = (int) le(1);
        if (n >= 255) {
            n = (int) le(2) + 0x7f00;
        } else if (n >= 128) {
            n = ((n - 128) << 8) + (int) le(1);
        }
        int lit = 0;
        if (n > 0) {
            int modes = (int) le(1);
            table(modes >> 6, ll, 9, LL_DEFAULT, 6, 35);
            table(modes >> 4 & 3, of, 8, OF_DEFAULT, 5, 31);
            table(modes >> 2 & 3, ml, 9, ML_DEFAULT, 6, 52);
            bitsFrom(ip, end);
            int l = bits(ll.log);
            int o = bits(of.log);
            int m = bits(ml.log);
            for (int i = 0; i < n; i++) {
                int code = of.symbol[o];
                long value = (1L << code) + (bits(code) & 0xffffffffL);
                int mc = ml.symbol[m];
                int match = ML_BASE[mc] + bits(ML_BITS[mc]);
                int lc = ll.symbol[l];
                int count = LL_BASE[lc] + bits(LL_BITS[lc]);
                if (i + 1 < n) {
                    l = ll.base[l] + bits(ll.bits[l]);
                    m = ml.base[m] + bits(ml.bits[m]);
                    o = of.base[o] + bits(of.bits[o]);
                }
                if (bitPos < 0 || value > Integer.MAX_VALUE) {
                    throw bad("sequences");
                }
                int distance = distance((int) value, count);
                if (count > litCount - lit) {
                    throw bad("sequence literals");
                }
                room(count + match);
                System.arraycopy(lits, lit, out, op, count);
                lit += count;
                op += count;
                if (distance <= 0 || distance > op) {
                    throw bad("match distance");
                }
                if (distance >= match) {
                    System.arraycopy(out, op - distance, out, op, match);
                    op += match;
                } else {
                    for (int k = 0; k < match; k++, op++) {
                        out[op] = out[op - distance];
                    }
                }
            }
            if (bitPos != 0) {
                throw bad("sequences");
            }
        }
        int rest = litCount - lit;
        room(rest);
        System.arraycopy(lits, lit, out, op, rest);
        op += rest;
    }

    // The match distance for an offset value, with the three repeated ones (RFC 8878, 3.1.1.5).
    private int distance(int value, int count) {
        int d;
        if (value > 3) {
            d = value - 3;
        } else {
            int i = value - (count == 0 ? 0 : 1);
            if (i == 0) {
                return rep[0];
            }
            d = i == 3 ? rep[0] - 1 : rep[i];
            if (i == 1) {
                rep[1] = rep[0];
                rep[0] = d;
                return d;
            }
        }
        rep[2] = rep[1];
        rep[1] = rep[0];
        rep[0] = d;
        return d;
    }
}
