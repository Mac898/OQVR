#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""streamperf: a UDP test shaped like a video stream (frames of BITRATE/FPS bytes, sent as datagram bursts at FPS).

  streamperf.py recv [--port P] [--seconds S] [--runs N] [--bind ADDR] [--force-rcvbuf]
                                                                 the headset side: receive and report each run
  streamperf.py send HOST [--port P] [--mbps M] [--fps F] [--seconds S] [--payload B] [--spread]
                                                                 the PC side: send
  streamperf.py selftest                                         both ends on the loopback, a short low-rate run

The receiver only binds a UDP port and prints; it changes no system setting. Its socket receive buffer is asked
for as WiVRn's client does (5 MiB, capped by net.core.rmem_max); --force-rcvbuf goes past the cap for that socket
only. Every datagram carries the run id, frame number, fragment index and count, and the sender's monotonic send
time of its frame. Reported per second and at the end: throughput, datagrams lost (by sequence), frames complete,
how far apart a frame's first and last datagram arrived (spread), the arrival interval between complete frames,
and the one-way delay variation of each frame (last datagram's arrival minus the frame's send time, minus the
run's minimum: no clock sync needed, the two clocks' offset cancels and their drift is negligible over a run).
"""
import argparse
import socket
import struct
import sys
import threading
import time

MAGIC = b"OQSP"
HDR = struct.Struct("!4sIIIHHQ")  # magic, run, frame, seq (global datagram number), frag, nfrag, send_ns
MAX_SECONDS = 600


def pct(v, p):
    return v[min(len(v) - 1, int(len(v) * p))] if v else 0.0


def stats(name, v):
    v = sorted(v)
    if not v:
        return f"{name}_ms none"
    return (f"{name}_ms mean={1e3 * sum(v) / len(v):.2f} p50={1e3 * pct(v, .5):.2f} p99={1e3 * pct(v, .99):.2f} "
            f"max={1e3 * v[-1]:.2f}")


def send(a):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect((a.host, a.port))
    frame_bytes = int(a.mbps * 1e6 / 8 / a.fps)
    room = a.payload - HDR.size
    nfrag = max(1, -(-frame_bytes // room))
    pad = b"\x5a" * room
    run = (time.time_ns() // 1000) & 0xffffffff
    period = 1.0 / a.fps
    t0 = time.monotonic()
    seq = sent = errors = 0
    frame = 0
    late = 0
    nframes = int(round(a.seconds * a.fps))
    print(f"streamperf send to {a.host}:{a.port} run={run} {a.mbps} Mbit/s at {a.fps} fps: {frame_bytes} bytes "
          f"per frame in {nfrag} datagrams of <= {a.payload} bytes, {'spread over' if a.spread else 'burst at'} "
          f"each frame period, {a.seconds} s", flush=True)
    while True:
        if frame >= nframes:
            break
        due = t0 + frame * period
        now = time.monotonic()
        if due > now:
            time.sleep(due - now)
        elif now - due > period:
            late += 1
        ns = time.monotonic_ns()
        for k in range(nfrag):
            if a.spread and k:
                t = due + period * k / nfrag
                d = t - time.monotonic()
                if d > 0:
                    time.sleep(d)
            n = room if k < nfrag - 1 else frame_bytes - room * (nfrag - 1)
            try:
                s.send(HDR.pack(MAGIC, run, frame, seq, k, nfrag, ns) + pad[:max(0, n)])
                sent += 1
            except OSError:
                errors += 1
            seq += 1
        frame += 1
    el = time.monotonic() - t0
    print(f"streamperf sent frames={frame} datagrams={sent} errors={errors} late_frames={late} wall={el:.2f} s "
          f"mbps={8e-6 * frame * frame_bytes / el:.1f}", flush=True)
    return 0 if sent else 1


IDLE_S = 2.0  # a run ends after this long without a datagram (or when another run's datagrams arrive)


class Run:
    """One sender run (one run id): the counters and per-frame arrival times."""

    def __init__(self, run, t):
        self.run, self.t_first, self.t_last, self.sec_t = run, t, t, t
        self.nbytes = self.ndg = self.bad = self.reorder = self.sec_bytes = self.sec_dg = 0
        self.max_seq = -1
        self.frames = {}  # frame -> [first arrival, last arrival, got, nfrag, send_ns]

    def add(self, t, n, fr, seq, nfrag, ns, out):
        self.t_last = t
        self.nbytes += n
        self.ndg += 1
        self.sec_bytes += n
        self.sec_dg += 1
        if seq < self.max_seq:
            self.reorder += 1
        self.max_seq = max(self.max_seq, seq)
        f = self.frames.get(fr)
        if f is None:
            self.frames[fr] = [t, t, 1, nfrag, ns]
        else:
            f[1] = t
            f[2] += 1
        if t - self.sec_t >= 1.0:
            print(f"streamperf sec mbps={8e-6 * self.sec_bytes / (t - self.sec_t):.1f} datagrams={self.sec_dg}",
                  file=out, flush=True)
            self.sec_bytes, self.sec_dg, self.sec_t = 0, 0, t

    def report(self, out):
        fr = self.frames
        el = max(self.t_last - self.t_first, 1e-6)
        done = sorted(k for k, f in fr.items() if f[2] >= f[3])
        spread = [fr[k][1] - fr[k][0] for k in done]
        gaps = [fr[b][1] - fr[a][1] for a, b in zip(done, done[1:]) if b == a + 1]
        owd = [fr[k][1] - fr[k][4] / 1e9 for k in done]
        base = min(owd) if owd else 0.0
        owd = [x - base for x in owd]
        lost = self.max_seq + 1 - self.ndg
        first, last = min(fr), max(fr)
        print(f"streamperf result run={self.run} mbps={8e-6 * self.nbytes / el:.1f} datagrams={self.ndg} lost={lost} "
              f"reordered={self.reorder} bad={self.bad} frames={last - first + 1} complete={len(done)} "
              f"incomplete={len(fr) - len(done)} missing={last - first + 1 - len(fr)} wall={el:.2f} s",
              file=out, flush=True)
        print(f"streamperf frames run={self.run} {stats('spread', spread)} {stats('interval', gaps)} "
              f"{stats('owd_var', owd)}", file=out, flush=True)


def recv(a, ready=None, out=sys.stdout):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    # default: ask for what WiVRn's client asks for (SO_RCVBUF, 5 MiB), which the kernel caps at net.core.rmem_max;
    # --force-rcvbuf: SO_RCVBUFFORCE (needs CAP_NET_ADMIN), the buffer the link could use without that cap
    opt = getattr(socket, "SO_RCVBUFFORCE", None) if a.force_rcvbuf else socket.SO_RCVBUF
    try:
        s.setsockopt(socket.SOL_SOCKET, opt or socket.SO_RCVBUF, a.rcvbuf)
    except OSError as e:
        print(f"streamperf warn rcvbuf {a.rcvbuf}: {e}", file=out, flush=True)
    s.bind((a.bind, a.port))
    s.settimeout(0.5)
    print(f"streamperf recv on {a.bind}:{s.getsockname()[1]} rcvbuf={s.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)}"
          f" for up to {a.seconds} s", file=out, flush=True)
    if ready:
        ready.set()
    buf = bytearray(65536)
    t_start = time.monotonic()
    cur, seen = None, 0
    while time.monotonic() - t_start < a.seconds:
        if cur and time.monotonic() - cur.t_last > IDLE_S:
            cur.report(out)
            cur, seen = None, seen + 1
            if a.runs and seen >= a.runs:
                break
        try:
            n = s.recv_into(buf)
        except socket.timeout:
            continue
        t = time.monotonic()
        if n < HDR.size:
            if cur:
                cur.bad += 1
            continue
        magic, r, fr, seq, frag, nfrag, ns = HDR.unpack_from(buf)
        if magic != MAGIC:
            if cur:
                cur.bad += 1
            continue
        if cur and r != cur.run:
            cur.report(out)
            cur, seen = None, seen + 1
            if a.runs and seen >= a.runs:
                break
        if cur is None:
            cur = Run(r, t)
            print(f"streamperf run {r} started", file=out, flush=True)
        cur.add(t, n, fr, seq, nfrag, ns, out)
    if cur:
        cur.report(out)
        seen += 1
    if not seen:
        print("streamperf result no datagrams", file=out, flush=True)
    return 0 if seen else 1


def selftest():
    import io
    out = io.StringIO()
    r = argparse.Namespace(bind="127.0.0.1", port=0, seconds=20, rcvbuf=5 << 20, force_rcvbuf=False, runs=2)
    ready = threading.Event()
    # bind first on an ephemeral port, then point the sender at it
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    r.port = port
    th = threading.Thread(target=recv, args=(r, ready, out))
    th.start()
    ready.wait(5)
    for spread in (False, True):
        send(argparse.Namespace(host="127.0.0.1", port=port, mbps=20, fps=60, seconds=1.0, payload=1400,
                                spread=spread))
        time.sleep(0.1)
    th.join(25)
    text = out.getvalue()
    res = [ln for ln in text.splitlines() if ln.startswith("streamperf result run=")]
    ok = len(res) == 2 and all("lost=0" in ln and " complete=60 " in ln and "incomplete=0" in ln and
                               "missing=0" in ln for ln in res)
    print(text, end="")
    print(f"streamperf selftest {'ok' if ok else 'FAIL'}")
    return 0 if ok else 1


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    pr = sub.add_parser("recv")
    pr.add_argument("--port", type=int, default=9800)
    pr.add_argument("--bind", default="0.0.0.0")
    pr.add_argument("--seconds", type=float, default=60)
    pr.add_argument("--runs", type=int, default=0, help="stop after this many sender runs (default: --seconds)")
    pr.add_argument("--rcvbuf", type=int, default=5 << 20, help="socket receive buffer to ask for (WiVRn: 5 MiB)")
    pr.add_argument("--force-rcvbuf", action="store_true", help="SO_RCVBUFFORCE: past net.core.rmem_max (root)")
    ps = sub.add_parser("send")
    ps.add_argument("host")
    ps.add_argument("--port", type=int, default=9800)
    ps.add_argument("--mbps", type=float, default=300)
    ps.add_argument("--fps", type=float, default=120)
    ps.add_argument("--seconds", type=float, default=10)
    ps.add_argument("--payload", type=int, default=1400)
    ps.add_argument("--spread", action="store_true", help="pace the datagrams over the frame period, not a burst")
    sub.add_parser("selftest")
    a = p.parse_args()
    if a.cmd == "selftest":
        return selftest()
    if not 0 < a.seconds <= MAX_SECONDS:
        p.error(f"--seconds: 0 < S <= {MAX_SECONDS}")
    if a.cmd == "recv":
        return recv(a)
    if not (0 < a.mbps <= 5000 and 1 <= a.fps <= 1000 and HDR.size < a.payload <= 65000):
        p.error("--mbps 0..5000, --fps 1..1000, --payload above the 28-byte header, at most 65000")
    return send(a)


if __name__ == "__main__":
    sys.exit(main())
