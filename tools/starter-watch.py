#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Watch a headset that runs the starter (../starter), from the PC on its USB cable.

  starter-watch.py [--report FILE]

Shows charge, voltage, current and temperatures every few seconds. Three readings in a row that pass a limit, or that stay out
while the headset's shell still answers, and it tells the headset to restart, which leads to Android. When the link is lost
it says what to do. Ctrl-C ends the watching and changes nothing. --report also saves the starter's report.

It says only `starter status` and `starter restart` to the headset, over the cable's own address.
"""
import argparse
import re
import socket
import sys
import time

HEADSET, SHELL, REPORT = "10.42.0.2", 23, 2300
EVERY = 3                       # s between readings
ANSWER = 8                      # s for an answer
IN_A_ROW = 3                    # one bad reading ends nothing
MIN_PERCENT, MIN_MV = 10, 3500  # the headset's own stops, in the starter and in Linux
MAX_PACK, MAX_CHIP = 59.0, 110.0
LOST = ("The link is lost. Plug the cable in again. If nothing comes back within a minute, hold the power key for 10 seconds, "
        "then start the headset as usual. Right after `starter jump` or a restart a lost link is what should happen.")


def ask(host, port, words):
    """What the headset's shell prints for WORDS, or None when nobody answers there."""
    end, out = time.monotonic() + ANSWER, b""
    try:
        with socket.create_connection((host, port), timeout=ANSWER) as s:
            sent = False
            while (left := end - time.monotonic()) > 0:
                s.settimeout(left)
                try:
                    b = s.recv(4096)
                except TimeoutError:
                    break
                except ConnectionError:
                    b = b""
                if not b:
                    break
                for verb, option in re.findall(rb"\xff([\xfb\xfd])(.)", b, re.S):       # no telnet options: "won't", "don't"
                    s.sendall(b"\xff" + (b"\xfe" if verb == b"\xfb" else b"\xfc") + option)
                out += re.sub(rb"\xff[\xfb-\xfe].", b"", b, flags=re.S)
                if not sent and out:
                    s.sendall(words.encode() + b"; exit\n")
                    sent = True
    except OSError:
        return None
    return out.decode(errors="replace") if out else None


def reading(text):
    m = re.search(r"^status (up=.*)$", text or "", re.M)
    return {k: float(v) for k, v in re.findall(r"(\w+)=(-?[0-9.]+)", m[1])} if m else None


def judge(r, had_gauge):
    """Why this reading is a bad one, or None."""
    if r is None:
        return "no reading, but the shell answers"
    if "percent" not in r:
        return "the battery gauge went silent" if had_gauge else None
    for bad, why in ((r["percent"] < MIN_PERCENT, f"battery at {r['percent']:.0f} % (stop below {MIN_PERCENT} %)"),
                     (r["mv"] < MIN_MV, f"battery at {r['mv']:.0f} mV (stop below {MIN_MV} mV)"),
                     (r["pack"] >= MAX_PACK, f"battery at {r['pack']:.1f} C (stop at {MAX_PACK:.0f} C)"),
                     (r.get("chip", 0) >= MAX_CHIP, f"chip at {r.get('chip', 0):.1f} C (stop at {MAX_CHIP:.0f} C)")):
        if bad:
            return why
    return None


def line(r):
    pack = (f"{r['percent']:3.0f} %  {r['mv']:.0f} mV  {r['ma']:+.0f} mA  pack {r['pack']:.1f} C" if "percent" in r
            else "THE BATTERY GAUGE CANNOT BE READ")
    return f"{time.strftime('%H:%M:%S')}  up {r['up']:.0f} s  {pack}  chip " + (f"{r['chip']:.1f} C" if "chip" in r else "not known")


def watch(host, port, say=print, wait=time.sleep):
    """0: ended by the user. 1: the headset was told to restart."""
    bad, had_gauge, lost = 0, False, False
    try:
        while True:
            text = ask(host, port, "starter status")
            if text is None:
                if not lost:
                    say(LOST)
                lost, bad = True, 0
            else:
                if lost:
                    say("The link is back.")
                lost, r = False, reading(text)
                why = judge(r, had_gauge)
                had_gauge |= bool(r and "percent" in r)
                if r:
                    say(line(r))
                bad = bad + 1 if why else 0
                if why:
                    say(f"  {why}: {bad} of {IN_A_ROW}")
                if bad >= IN_A_ROW:
                    say(f"Restarting the headset: {why}")
                    ask(host, port, "starter restart")
                    say("If Android does not start within a minute: hold the power key for 10 seconds, then start as usual.")
                    return 1
            wait(EVERY)
    except KeyboardInterrupt:
        return 0


def save_report(host, path):
    for _ in range(20):
        try:
            with socket.create_connection((host, REPORT), timeout=ANSWER) as s:
                data = b"".join(iter(lambda: s.recv(65536), b""))
        except OSError:
            data = b""
        if b"end of report" in data:
            with open(path, "wb") as f:
                f.write(data)
            print(f"report: {path}")
            return
        time.sleep(1)
    print("report: did not come; try `nc 10.42.0.2 2300`")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--report", metavar="FILE")
    a = ap.parse_args()
    if a.report:
        save_report(HEADSET, a.report)
    return watch(HEADSET, SHELL)


if __name__ == "__main__":
    sys.exit(main())
