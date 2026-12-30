#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Talk to a headset that runs the installer, or Linux with its USB switch on. Linux PCs only, nothing to install.

  oqvr-usb.py info                     what is connected
  oqvr-usb.py backup DIR               copy everything but Android's user data to DIR. A backup that was cut short goes on
  oqvr-usb.py table                    the partitions, and whether their table is whole
  oqvr-usb.py repair                   a partition table that was cut off, from its other copy
  oqvr-usb.py restore DIR PARTITION    put one partition of the backup back, such as 0/p02-persist
  oqvr-usb.py restore-table DIR        the partition table, if no copy of it can be read
  oqvr-usb.py make-room DIR SIZE       make Linux's partitions: SIZE is 10, 40, 90 (GiB) or max. Erases everything in
                                       Android. DIR is this headset's backup
  oqvr-usb.py stock                    remove Linux and give its storage back to Android
  oqvr-usb.py image FILE               write a system image
  oqvr-usb.py report FILE              save the headset's report
  oqvr-usb.py recovery-key FILE        save the recovery key, while the headset's first start offers it. Whoever has this
                                       file and the headset can open its storage
  oqvr-usb.py restart android|linux

The web installer does the same, and either can go on with the other's backup; headset-backup.py checks one. What loses
something asks first; --yes answers for you. A backup is private: it holds what makes this headset yours. Keep
it, and give it to nobody.

To use it without root, copy installer/70-oqvr.rules to /etc/udev/rules.d and plug the headset in again.
"""
import argparse
import ctypes
import errno
import fcntl
import glob
import hashlib
import importlib.util
import io
import os
import re
import secrets
import struct
import sys

MAGIC, FRAME = b"OQU1", struct.Struct("<4sIII")
REQUEST, OK, ERR, INFO, DATA = 1, 2, 3, 4, 5
TEXT_MAX, DATA_MAX = 64 << 10, 128 << 10
SILENCE = 15            # s; the headset says something every 2 s while it works
INTERFACE = bytes((0xff, ord("O"), ord("Q")))

_spec = importlib.util.spec_from_file_location("headset_backup", os.path.join(os.path.dirname(os.path.abspath(__file__)), "headset-backup.py"))
folder_of = importlib.util.module_from_spec(_spec)      # the backup's folder: its list and its files
_spec.loader.exec_module(folder_of)
BLOCK = folder_of.BLOCK
PIECE = 4 << 20     # what the headset gives a hash for
TRIES = 4           # more, and something changes the storage while it is read


class Failed(Exception):
    pass


class Refused(Failed):
    """The headset said no. code is its first word."""

    def __init__(self, text):
        self.code, _, rest = text.partition(" ")
        super().__init__(rest or text)


# ---- USB, through the kernel's usbfs ----------------------------------------------------------------------------------
class Transfer(ctypes.Structure):
    _fields_ = [("endpoint", ctypes.c_uint), ("length", ctypes.c_uint), ("timeout", ctypes.c_uint), ("data", ctypes.c_void_p)]


class Control(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_uint8), ("request", ctypes.c_uint8), ("value", ctypes.c_uint16), ("index", ctypes.c_uint16),
                ("length", ctypes.c_uint16), ("timeout", ctypes.c_uint32), ("data", ctypes.c_void_p)]


def ioc(direction, number, size):
    return direction << 30 | size << 16 | ord("U") << 8 | number


CONTROL, BULK = ioc(3, 0, ctypes.sizeof(Control)), ioc(3, 2, ctypes.sizeof(Transfer))
CLAIM, RELEASE = ioc(2, 15, 4), ioc(2, 16, 4)


class Usb:
    """One interface of a device, as three calls: reset, send, receive."""
    CHUNK = 128 << 10   # in one call; a multiple of any packet size

    def __init__(self, node, number, end_in, end_out):
        self.number, self.end_in, self.end_out = number, end_in, end_out
        try:
            self.fd = os.open(node, os.O_RDWR | os.O_CLOEXEC)
            fcntl.ioctl(self.fd, CLAIM, struct.pack("I", number))
        except PermissionError:
            raise Failed(f"No access to the headset ({node}). Install installer/70-oqvr.rules, or run this as root.") from None
        except OSError as e:
            raise Failed("Another program uses the headset. Close it." if e.errno == errno.EBUSY else f"{node}: {e.strerror}") from None

    @classmethod
    def find(cls):
        found = []
        for d in glob.glob("/sys/bus/usb/devices/*:*"):
            def value(name, at=d):
                with open(os.path.join(at, name)) as f:
                    return f.read().strip()
            try:
                if bytes.fromhex(value("bInterfaceClass") + value("bInterfaceSubClass") + value("bInterfaceProtocol")) != INTERFACE:
                    continue
                ends = [int(os.path.basename(e)[3:], 16) for e in glob.glob(d + "/ep_*")]
                device = d.rpartition(":")[0]
                node = f"/dev/bus/usb/{int(value('busnum', device)):03}/{int(value('devnum', device)):03}"
                found.append((node, int(value("bInterfaceNumber"), 16), *(next(e for e in ends if (e & 0x80) == way) for way in (0x80, 0))))
            except (OSError, StopIteration, ValueError):
                continue        # unplugged meanwhile
        if len(found) != 1:
            raise Failed("No headset found. Is it running the installer, and is the cable a data cable?" if not found
                         else "More than one headset is connected. Unplug the others.")
        return cls(*found[0])

    def _bulk(self, end, buf, offset, length, limit):
        t = Transfer(end, length, int(limit * 1000), ctypes.addressof(buf) + offset)
        try:
            return fcntl.ioctl(self.fd, BULK, t)
        except OSError as e:
            raise Failed("The headset does not answer." if e.errno == errno.ETIMEDOUT else f"The connection was lost ({e.strerror}).") from None

    def reset(self):
        try:
            fcntl.ioctl(self.fd, CONTROL, Control(0x41, 1, 0, self.number, 0, 5000, None))
        except OSError as e:
            raise Failed("The headset is still busy. Wait a minute and try again." if e.errno == errno.EPIPE
                         else f"The connection was lost ({e.strerror}).") from None

    def send(self, data):
        buf, at = ctypes.create_string_buffer(bytes(data), len(data)), 0
        while at < len(data):
            at += self._bulk(self.end_out, buf, at, min(len(data) - at, self.CHUNK), SILENCE)

    def receive(self, n):
        """One transfer: up to n bytes, fewer if the headset ends it."""
        buf, at = ctypes.create_string_buffer(n), 0
        while at < n:
            want = min(n - at, self.CHUNK)
            got = self._bulk(self.end_in, buf, at, want, SILENCE)
            at += got
            if got < want:
                break
        return buf.raw[:at]

    def close(self):
        try:
            fcntl.ioctl(self.fd, RELEASE, struct.pack("I", self.number))
        except OSError:
            pass
        os.close(self.fd)


# ---- the protocol: userspace/oqvr-usb/README.md -----------------------------------------------------------------------
class Headset:
    def __init__(self, usb):
        self.usb, self.token = usb, None
        usb.reset()
        nonce = secrets.token_hex(8)
        self._send(REQUEST, f"hello 1 {nonce}".encode())
        for _ in range(64):     # what an interrupted transfer has left on the way comes first
            head = usb.receive(1024)[-FRAME.size:]
            if len(head) < FRAME.size or head[:4] != MAGIC:
                continue
            _, kind, length, zero = FRAME.unpack(head)
            if kind not in (OK, ERR, INFO) or zero or not 0 < length <= TEXT_MAX:
                continue
            text = usb.receive(length).decode("ascii", "replace")
            if kind == ERR:
                raise Refused(text.replace(nonce + " ", ""))
            if kind == OK and text.startswith(nonce + " oqvr-usb 1 "):
                words = text.split(" ")
                self.token, self.facts = words[3], dict(w.split("=", 1) for w in words[4:] if "=" in w)
                return
        raise Failed("The headset's answer makes no sense. Unplug it and try again.")

    def _send(self, kind, data):
        self.usb.send(FRAME.pack(MAGIC, kind, len(data), 0))
        self.usb.send(data)

    def _receive(self):
        head = self.usb.receive(FRAME.size)
        if len(head) == FRAME.size:
            magic, kind, length, zero = FRAME.unpack(head)
            if magic == MAGIC and kind in (OK, ERR, INFO, DATA) and not zero and length <= (DATA_MAX if kind == DATA else TEXT_MAX):
                data = self.usb.receive(length) if length else b""
                if len(data) == length:
                    return kind, data
        raise Failed("The headset's answer makes no sense. Unplug it and try again.")

    def ask(self, *words, sink=None, source=None, sent=lambda n: None, sums=None):
        """One request; the text of the answer. sink(bytes) takes data from the headset, source is a file that gives it, sums
        a dictionary for the hashes of a read's pieces."""
        self._send(REQUEST, " ".join((self.token, *map(str, words))).encode())
        done = 0
        while True:
            kind, data = self._receive()
            if kind == DATA and sink:
                sink(data)
                continue
            if kind == DATA:
                raise Failed("The headset sent data nobody asked for.")
            text = data.decode("ascii", "replace")
            if kind == OK:
                return text
            if kind == ERR:
                raise Refused(text)
            word, _, rest = text.partition(" ")
            if word == "sum" and sums is not None:
                n, _, sha = rest.partition(" ")
                sums[int(n)] = sha
            elif word == "send" and source and rest.isdecimal() and 0 < int(rest) <= DATA_MAX:
                part = source.read(int(rest))
                if len(part) != int(rest):
                    raise Failed("The file is shorter than it was.")
                self._send(DATA, part)
                done += len(part)
                sent(done)


# ---- backups ----------------------------------------------------------------------------------------------------------
def write_list(folder, name, text):
    path = os.path.join(folder, name)
    with open(os.open(path + ".new", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "wb") as f:
        f.write(text.encode())
        f.flush()
        os.fsync(f.fileno())
    os.replace(path + ".new", path)


def with_sums(text, sums):
    """The headset's list with the sums there are, as headset-backup.py reads it."""
    return "\n".join(f"{line} {sums[tuple(line.split(' ')[1:3])]}" if tuple(line.split(" ")[1:3]) in sums and line.startswith("region ")
                     else line for line in text.split("\n"))


def begin(headset, folder):
    """(the headset's list, its regions, sums known from an earlier try, whether the folder is a complete backup)"""
    text = headset.ask("list") + "\n"
    regions = folder_of.parse(text)[2]
    os.makedirs(folder, mode=0o700, exist_ok=True)
    for name in ("list", "list.part"):
        path = os.path.join(folder, name)
        if not os.path.exists(path):
            continue
        with open(path, encoding="ascii") as f:
            old = f.read()
        who, _, had = folder_of.parse(old)
        if who != folder_of.parse(text)[0]:
            raise Failed("This folder holds the backup of another headset. Choose an empty one.")
        if name == "list" and with_sums(text, {(str(r[0]), r[1]): r[4] for r in had}) != folder_of.dated(old, ""):
            raise Failed("The headset's partitions have changed since this backup. Choose an empty folder for a new one.")
        known = {r[:4] for r in regions}
        return text, regions, {(str(r[0]), r[1]): r[4] for r in had if r[4] and r[:4] in known}, name == "list"
    if os.listdir(folder):
        raise Failed("Choose an empty folder.")
    return text, regions, {}, False


def one_pass(headset, path, place, size, start, end, show):
    """Bytes start to end into the file, which keeps what has come if it is cut off. (hashes of all pieces, of the region)"""
    sums = {}
    if start == end:        # only compared
        got = headset.ask("read", place, start, end, sums=sums)
    else:
        with open(os.open(path, os.O_RDWR | os.O_CREAT, 0o600), "r+b") as f:
            f.seek(start)

            def sink(data):
                f.write(data)
                show(f.tell())
            try:
                got = headset.ask("read", place, start, end, sink=sink, sums=sums)
            finally:
                f.flush()
                os.fsync(f.fileno())
    if not re.fullmatch(rf"{size} [0-9a-f]{{64}}", got) or sorted(sums) != list(range((size + PIECE - 1) // PIECE)):
        raise Failed(f"{place} came incomplete.")
    return sums, got.split(" ")[1]


def wrong_pieces(path, size, sums):
    """Those of the file that are not what the headset has."""
    with open(path, "rb") as f:
        return [n for n in range(len(sums)) if hashlib.sha256(f.read(PIECE)).hexdigest() != sums[n]]


def fetch(headset, folder, region, complete, show):
    """Until every piece of the file is what one and the same pass has found on the headset. That pass's hash."""
    unit, name, _, count, sha = region
    place, size, path = f"{unit}/{name}", count * BLOCK, folder_of.path_of(folder, unit, name)
    have = os.path.getsize(path) if os.path.exists(path) else 0
    damaged = f"{os.path.basename(path)} in this folder is damaged. Keep the folder, and choose an empty one for a new backup."
    if complete and have != size:       # a finished backup is never written to
        raise Failed(damaged)
    if have > size:
        os.truncate(path, size)
    start, end = size if have >= size else have // PIECE * PIECE, size
    for _ in range(TRIES):
        sums, now = one_pass(headset, path, place, size, start, end, show)
        wrong = wrong_pieces(path, size, sums)
        if complete and wrong and now == sha:
            raise Failed(damaged)
        if complete and (wrong or now != sha):
            raise Failed(f"{place} is no longer the same as in this backup. Choose an empty folder for a new one.")
        if not wrong:
            folder_of.check_file(folder, unit, name, count, now)
            return now
        start, end = wrong[0] * PIECE, min((wrong[-1] + 1) * PIECE, size)
    raise Failed(f"{place} is not the same on this PC as in the headset. Try again.")


def backup(headset, folder):
    text, regions, sums, complete = begin(headset, folder)
    total, before = sum(r[3] for r in regions) * BLOCK, 0
    if not complete:        # from here on the folder is known as a backup that is not complete
        write_list(folder, "list.part", with_sums(text, sums))
    for unit, name, start, count, _ in regions:
        key = (str(unit), name)
        progress(before, total, f"{unit}/{name}")
        sums[key] = fetch(headset, folder, (unit, name, start, count, sums.get(key)), complete, lambda at: progress(before + at, total, f"{unit}/{name}"))
        if not complete:
            write_list(folder, "list.part", with_sums(text, sums))
        before += count * BLOCK
    if not complete:
        write_list(folder, "list", folder_of.dated(with_sums(text, sums)))
        os.unlink(os.path.join(folder, "list.part"))
    print(f"\nComplete: {len(regions)} partitions and gaps, {total / 1e9:.1f} GB in {folder}. Keep it, and give it to nobody.")


class Joined:
    """Bytes and files, read as one."""

    def __init__(self, first, paths):
        self.f, self.paths = io.BytesIO(first), list(paths)

    def read(self, n):
        out = b""
        while len(out) < n and self.f:
            b = self.f.read(n - len(out))
            out += b
            if not b:
                self.f.close()
                self.f = open(self.paths.pop(0), "rb") if self.paths else None
        return out


def from_backup(headset, folder, names):
    """(the list's bytes, the files' paths, their size). The headset checks all of it too, but a large partition only while
    it writes it: a file that changed on this PC must not get that far."""
    who, _, regions = folder_of.read_list(folder)
    found = [r for n in names for r in regions if f"{r[0]}/{r[1]}" == n]
    if len(found) != len(names):
        raise Failed(f"The backup has no {names[0]}. It has: {', '.join(f'{r[0]}/{r[1]}' for r in regions)}")
    folder_of.check_files(folder, found)
    with open(os.path.join(folder, "list"), "rb") as f:
        return f.read(), [folder_of.path_of(folder, r[0], r[1]) for r in found], sum(r[3] for r in found) * BLOCK


def restore(headset, folder, place, sure):
    listed, paths, size = from_backup(headset, folder, [place])
    text = folder_of.list_text(folder)
    confirm(sure, f"Put {place} back?", f"{folder_of.age(text)[:-1]}, headset {folder_of.parse(text)[0]}.",
            "What is in this partition now is written over. Nothing else changes.",
            *(["It fits only the Quest OS version the backup was made with."] if place.endswith("super") else []),
            "Leave the cable in. If it is cut short, do it again.")
    print(headset.ask("restore", place, len(listed), size, source=Joined(listed, paths), sent=lambda n: progress(n, len(listed) + size, place)))


def restore_table(headset, folder, sure):
    """Only sent: the headset compares it with the list, and the list's name with its own."""
    listed, *paths = (os.path.join(folder, n) for n in ("list", "unit0-head.img", "unit0-tail.img"))
    if not os.path.exists(listed):
        raise Failed(f"{folder} is no complete backup.")
    sizes = [os.path.getsize(p) for p in (listed, *paths)]
    text = folder_of.list_text(folder)
    who = re.search(r"^headset (.*)$", text, re.M)
    confirm(sure, "Put the partition table back?", f"{folder_of.age(text)[:-1]}, headset {who[1] if who else 'unknown'}.",
            "If Quest OS was updated since, this table is out of date.", "If OQVR was installed since, it is lost, with everything in it.",
            "Leave the cable in until it is done.")
    print(headset.ask("restore-table", sizes[0], sum(sizes[1:]), source=Joined(b"", [listed, *paths])))


# ---- the rest ---------------------------------------------------------------------------------------------------------
def progress(done, total, what):
    if sys.stdout.isatty():
        print(f"\r{100 * done // total:3} %  {what:<40.40}", end="", flush=True)


def confirm(sure, title, *lines):
    """Once for each command that loses something, before its first write."""
    print("\n".join((title, *(f"  - {line}" for line in lines))), flush=True)
    if sure:
        return
    try:
        said = input("Type yes to go on: ")
    except EOFError:
        said = ""
    if said.strip().lower() != "yes":
        raise Failed("Nothing was changed.")


def table_id(text):
    m = re.search(r"^table ([0-9a-f]{64})$", text, re.M)
    if not m:
        raise Failed("The partition table cannot be used as it is:\n" + text)
    return m[1]


def make_room(headset, folder, size, sure):
    if not os.path.exists(os.path.join(folder, "list")):
        raise Failed(f"{folder} is no complete backup. Run backup first.")
    text = headset.ask("plan")
    m = re.search(rf"^size {re.escape(size)} android (\d+) MiB$", text, re.M)
    if not m:
        raise Failed(f"{size} does not fit this headset. It could have:\n{text}")
    keeps = f"{int(m[1]) / 1024:.0f} GB"
    confirm(sure, "Make room for Linux on this Quest 2?", f"Headset {folder_of.parse(headset.ask('list') + chr(10))[0]}.",
            "Everything you have in Android is erased: games, files, accounts and settings.",
            "Quest OS and the headset's calibration stay.", f"Android keeps {keeps} of storage, Linux gets the rest." if size == "max" else f"Linux gets {size} GB of storage, Android keeps {keeps}.",
            f"First the backup in {folder} is compared with the headset. It is the way back, so keep it. What you have in Android is not in it.",
            "Leave the cable in and the PC on until it is done.")
    backup(headset, folder)
    print(headset.ask("make-room", size, table_id(text)))


def stock(headset, sure):
    table = table_id(headset.ask("table"))
    confirm(sure, "Remove OQVR from this Quest 2?", f"Headset {folder_of.parse(headset.ask('list') + chr(10))[0]}.",
            "Linux is erased, with all its apps, files and settings.", "Quest OS and what you have in Android stay.",
            "Android can use the space again after a factory reset. Only that erases what you have in Android.",
            "Leave the cable in until it is done.")
    print(headset.ask("stock", table))


def older(a, b):
    """Whether version a comes before b. A test release comes before its release."""
    x, y = (re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:-pre(\d+))?", v or "") for v in (a, b))
    return bool(x and y) and [float(n or "inf") for n in x.groups()] < [float(n or "inf") for n in y.groups()]


def image_version(path):
    """Only for the question: the headset checks the signature and everything else."""
    with open(path, "rb") as f:
        m = re.search(rb'"version": ?"([0-9a-z.-]{1,31})"', f.read(1 << 20))
    return m[1].decode() if m else None


def image(headset, path, sure):
    size, new, now = os.path.getsize(path), image_version(path), headset.facts.get("version")
    if headset.facts.get("role") == "system" and older(new, now):
        confirm(sure, "Install an older version?", f"OQVR {now} is running. {new} is older.",
                "Your apps and files stay. The older version may not know settings of the newer one.", "The version you have stays too, beside it.",
                "Leave the cable in and the PC on until it is done.")
    with open(path, "rb") as f:
        print(headset.ask("image", size, source=f, sent=lambda n: progress(n, size, "writing")))


def report(headset, path):
    with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        try:
            headset.ask("report", sink=f.write)
        except BaseException:
            os.unlink(path)
            raise


def recovery_key(headset, path):
    """To this file and nowhere else: not shown, not beside a backup."""
    if headset.facts.get("recovery-key") != "waiting":
        raise Failed('The headset offers no recovery key now. It does at its first start, after "Save on PC".')
    if any(os.path.exists(os.path.join(os.path.dirname(path) or ".", n)) for n in ("list", "list.part")):
        raise Failed("This folder holds a backup. Save the key somewhere else.")
    with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f:
        try:
            key = headset.ask("recovery-key")
            if not re.fullmatch("[0-9]{24}", key):
                raise Failed("The headset's answer makes no sense. Try again.")
            f.write(f"OQVR recovery key: {' '.join(re.findall('....', key))}\n")
            f.flush()
            os.fsync(f.fileno())
        except BaseException:
            os.unlink(path)
            raise
    print(f"Saved in {path}. Whoever has this file and the headset can open its storage. Now go on in the headset.")


def main(connect=Usb.find):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True, metavar="COMMAND")
    for name, words in (("info", ()), ("backup", ("DIR",)), ("table", ()), ("repair", ()), ("restore", ("DIR", "PARTITION")),
                        ("restore-table", ("DIR",)), ("make-room", ("DIR", "SIZE")), ("stock", ()),
                        ("image", ("FILE",)), ("report", ("FILE",)), ("recovery-key", ("FILE",)), ("restart", ("SYSTEM",))):
        p = sub.add_parser(name)
        for w in words:
            p.add_argument(w)
        p.add_argument("--yes", action="store_true", help="do not ask")
    a, usb = ap.parse_args(), None
    try:
        usb = connect()
        headset = Headset(usb)
        if a.cmd == "info":
            print(" ".join(f"{k}={v}" for k, v in headset.facts.items()))
        elif a.cmd == "backup":
            backup(headset, a.DIR)
        elif a.cmd == "restore":
            restore(headset, a.DIR, a.PARTITION, a.yes)
        elif a.cmd == "restore-table":
            restore_table(headset, a.DIR, a.yes)
        elif a.cmd == "make-room":
            make_room(headset, a.DIR, a.SIZE, a.yes)
        elif a.cmd in ("table", "repair"):
            print(headset.ask(a.cmd))
        elif a.cmd == "stock":
            stock(headset, a.yes)
        elif a.cmd == "image":
            image(headset, a.FILE, a.yes)
        elif a.cmd == "report":
            report(headset, a.FILE)
        elif a.cmd == "recovery-key":
            recovery_key(headset, a.FILE)
        else:
            headset.ask("restart", a.SYSTEM)
    except (Failed, folder_of.Refused, OSError, ValueError) as e:
        print(f"oqvr-usb: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\nStopped.", file=sys.stderr)
        return 130
    finally:
        if usb:
            usb.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
