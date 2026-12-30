#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Publish a build's packages as a signed opkg feed. Host only; needs gpg, gpgv and rclone.

  publish-packages.py publish BUILD --stream STREAM --target TARGET --key DIR
                                              the stream becomes the packages of BUILD (oqvr-packages.tar, or the release
                                              directory that holds it)
  publish-packages.py move PACKAGE... --from STREAM --stream STREAM --target TARGET --key DIR
                                              list packages of one stream in another; no package is uploaded again
  publish-packages.py upload STAGE --target TARGET --key DIR
                                              finish an upload that was cut short, from the folder it named

  --stream STREAM   a series, such as 0.7, or its tests, 0.7-testing
  --target TARGET   a local folder, or r2:BUCKET with --r2-env FILE: a file only you can read, with AWS_ACCESS_KEY_ID,
                    AWS_SECRET_ACCESS_KEY, AWS_ENDPOINT_URL and AWS_REGION, one NAME=VALUE a line
  --key DIR         what package-key-new.sh made. GnuPG asks for the passphrase
  --dry-run         say what would change: nothing signed, nothing written to TARGET

The feed:
  pool/FILE.ipk                          every package file, once. A file never changes under its name
  STREAM/Packages.gz, Packages.asc       opkg's index, and the signature of the index as unpacked. Each entry says its
                                         stream, so that no index passes for another stream's
  STREAM/Packages.changelog, .asc        the packages' changelogs, one after the other, in Debian's format, and its signature
On the headset: rootfs/apps/feed.conf.

Refused: contents that changed while the version did not; a version lower than the published one, which no headset would
take; a dependency that neither the stream nor the root image meets; a changelog whose newest entry is not for the version published; a package
with the licence CLOSED; a published index this key did not sign. The upload goes pool, changelog, index, signature.
A headset that asks in between sees an index and a signature that do not match, and installs nothing.
"""
import argparse
import gzip
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile

STREAM = re.compile(r"\d+\.\d+(-testing)?")
FILE = re.compile(r"[A-Za-z0-9][A-Za-z0-9+._~-]*\.ipk")
FEED = "oqvr-packages"
R2_KEYS = ("AWS_ACCESS_KEY_ID", "AWS_SECRET_ACCESS_KEY", "AWS_ENDPOINT_URL", "AWS_REGION")


class Refused(Exception):
    pass


# ---- versions and dependencies --------------------------------------------------------------------------------------
END = ([0], 0)


def order(v):
    """A sort key for a version, in Debian's order, which is opkg's."""
    epoch, _, rest = v.rpartition(":")
    upstream, _, revision = rest.rpartition("-") if "-" in rest else (rest, "", "")

    def part(s):
        # "~" sorts before the end of the text, letters before the other characters
        out = [([-1 if c == "~" else ord(c) + (0 if c.isalpha() else 256) for c in text] + [0], int(number or 0))
               for text, number in re.findall(r"(\D*)(\d*)", s)]
        while out and out[-1] == END:
            out.pop()
        return out + [END]
    return int(epoch or 0), part(upstream), part(revision)


OPS = {"=": lambda a, b: a == b, ">=": lambda a, b: a >= b, "<=": lambda a, b: a <= b,
       ">>": lambda a, b: a > b, "<<": lambda a, b: a < b}


def relations(text):
    """[[(name, operator or None, version)]]: all of the outer list, one of each inner list."""
    out = []
    for group in filter(None, (g.strip() for g in text.split(","))):
        alts = []
        for alt in group.split("|"):
            m = re.fullmatch(r"\s*(\S+)(?:\s+\(\s*([<>=]+)\s*([^)\s]+)\s*\))?\s*", alt)
            if not m or (m[2] and m[2] not in OPS):
                raise Refused(f"cannot read the dependency {group!r}")
            alts.append(m.groups())
        out.append(alts)
    return out


def unmet(pkgs, base=()):
    """["PACKAGE needs X"] for what the packages {name: Package} do not hold themselves and the root image's, BASE, neither."""
    has = {}
    for p in [*pkgs.values(), *base]:
        has.setdefault(p.name, []).append(p.version)
        for alts in relations(p.get("Provides")):
            for name, _, version in alts:
                has.setdefault(name, []).append(version)        # None: any
    out = []
    for p in pkgs.values():
        for alts in relations(p.get("Depends")) + relations(p.get("Pre-Depends")):
            if not any(op is None or v is None or OPS[op](order(v), order(version))
                       for name, op, version in alts for v in has.get(name, [])):
                out.append(f"{p.name} needs " + " or ".join(n + (f" ({op} {v})" if op else "") for n, op, v in alts))
    return out


# ---- the index and the changelogs -----------------------------------------------------------------------------------
class Package:
    """One entry of an index, its text as opkg-make-index wrote it, without the stream (`write` adds that)."""

    def __init__(self, text):
        self.stream = "".join(re.findall(r"(?m)^Stream: (.*)$", text))
        text = re.sub(r"(?m)^Stream: .*\n?", "", text).strip("\n")
        self.text = text
        self.fields = dict(re.findall(r"(?m)^([A-Za-z0-9-]+): *(.*)$", text))
        self.name, self.version, self.sha256 = self.get("Package"), self.get("Version"), self.get("SHA256sum")
        self.file, self.recipe = os.path.basename(self.get("Filename")), self.get("OE")
        if not (self.name and self.version and FILE.fullmatch(self.file) and re.fullmatch(r"[0-9a-f]{64}", self.sha256)
                and self.get("Size").isdigit()):
            raise Refused(f"an index entry without a name, version, sha256, size or usable file name: {text[:80]!r}")
        self.size = int(self.get("Size"))
        self.id = (self.name, self.version, self.get("Architecture"))

    def __eq__(self, other):
        return self.text == other.text

    def get(self, field):
        return self.fields.get(field, "")

    def pooled(self):
        """The entry for a stream's index. opkg asks for the stream's URL + Filename; curl resolves the `..`."""
        return Package(re.sub(r"(?m)^Filename: .*$", lambda _: f"Filename: ../pool/{self.file}", self.text))


class Installed:
    """One entry of opkg's records of what is installed."""

    def __init__(self, text):
        self.fields = dict(re.findall(r"(?m)^([A-Za-z0-9-]+): *(.*)$", text))
        self.name, self.version = self.get("Package"), self.get("Version")

    def get(self, field):
        return self.fields.get(field, "")


def read_index(text):
    out = {}
    for par in re.split(r"\n\s*\n", text):
        if par.strip():
            p = Package(par.strip("\n"))
            if p.name in out:
                raise Refused(f"the index lists {p.name} twice")
            out[p.name] = p
    return out


ENTRY = re.compile(r"(?m)^([a-z0-9][a-z0-9+.-]*) \(([^()\s]+)\) [^;\n]+;.*$")


def read_changelogs(text):
    """{recipe: (newest version, its entries)} of changelogs in Debian's format, one after the other."""
    out, heads = {}, list(ENTRY.finditer(text))
    if text[:heads[0].start() if heads else None].strip():
        raise Refused(f"not a changelog in Debian's format: {text.strip()[:60]!r}")
    for m, end in zip(heads, [h.start() for h in heads[1:]] + [len(text)]):
        version, before = out.get(m[1], (m[2], ""))
        out[m[1]] = version, before + text[m.start():end].rstrip() + "\n\n"
    return out


# ---- signatures -----------------------------------------------------------------------------------------------------
class Key:
    def __init__(self, d):
        self.dir, self.ring = os.path.realpath(d), os.path.join(os.path.realpath(d), "oqvr-packages.gpg")
        try:
            with open(os.path.join(self.dir, "fingerprint")) as f:
                self.fpr = f.read().strip()
            mode = os.stat(self.dir).st_mode & 0o777
        except OSError as e:
            raise Refused(f"no package key in {d} ({e.strerror}); package-key-new.sh makes one")
        if not re.fullmatch(r"[0-9A-F]{40}", self.fpr) or not os.path.isfile(self.ring):
            raise Refused(f"{d} is not what package-key-new.sh made")
        if mode & 0o077:
            raise Refused(f"{d} is mode {mode:o}: make it 700 (owner only)")
        r = subprocess.run(["git", "-C", self.dir, "rev-parse", "--is-inside-work-tree"], capture_output=True, text=True)
        if r.stdout.strip() == "true":
            raise Refused(f"{d} lies inside a git work tree; keep the key outside every repository")

    def signed(self, path):
        """When this key signed PATH, from PATH.asc (Unix time); None if it did not."""
        if not (os.path.isfile(path) and os.path.isfile(path + ".asc")):
            return None
        r = subprocess.run(["gpgv", "--status-fd", "1", "--keyring", self.ring, path + ".asc", path],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        m = re.search(rf"(?m)^\[GNUPG:\] VALIDSIG {self.fpr} \S+ (\d+) ", r.stdout)
        return int(m[1]) if r.returncode == 0 and m else None

    def sign(self, paths):
        env = dict(os.environ)
        if sys.stdin.isatty():
            env["GPG_TTY"] = os.ttyname(0)
        try:
            for p in paths:
                r = subprocess.run(["gpg", "--homedir", self.dir, "--batch", "--yes", "--quiet", "--armor", "--local-user",
                                    self.fpr, "--output", p + ".asc", "--detach-sign", p], env=env)
                if r.returncode or self.signed(p) is None:
                    raise Refused("not signed: gpg failed, or the key is not the one of oqvr-packages.gpg")
        finally:                                # the agent would keep the key unlocked
            subprocess.run(["gpgconf", "--homedir", self.dir, "--kill", "gpg-agent"], stderr=subprocess.DEVNULL)


# ---- where the feed is ----------------------------------------------------------------------------------------------
class Target:
    """A folder or an R2 bucket, both through rclone, without a configuration file."""

    def __init__(self, where, env_file):
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("RCLONE_", "AWS_"))}
        if where.startswith("r2:"):
            if not re.fullmatch(r"r2:[a-z0-9][a-z0-9-]+", where) or not env_file:
                raise Refused("an R2 target is r2:BUCKET, with --r2-env FILE")
            self.root = ":s3:" + where[3:]
            keys = self.secrets(env_file)
            self.env.update(keys, RCLONE_S3_PROVIDER="Cloudflare", RCLONE_S3_ENV_AUTH="true", RCLONE_S3_NO_CHECK_BUCKET="true",
                            RCLONE_S3_ENDPOINT=keys["AWS_ENDPOINT_URL"], RCLONE_S3_REGION=keys["AWS_REGION"])
        elif re.match(r"[A-Za-z0-9_-]*:", where):
            raise Refused(f"target {where!r}: a folder or r2:BUCKET")
        else:
            self.root = os.path.abspath(where)

    @staticmethod
    def secrets(path):
        try:
            if os.stat(path).st_mode & 0o077:
                raise Refused(f"others can read {path}: make it 600 (owner only)")
            with open(path) as f:
                words = shlex.split(f.read(), comments=True)
        except (OSError, ValueError) as e:
            raise Refused(f"{path}: {e.__class__.__name__}")
        got = dict(w.split("=", 1) for w in words if "=" in w)
        lacks = [k for k in R2_KEYS if not got.get(k)]
        if lacks:
            raise Refused(f"{path} does not set {', '.join(lacks)}")
        return {k: got[k] for k in R2_KEYS}

    def rclone(self, *args, ok=(0,)):
        r = subprocess.run(["rclone", "--config", "", *args], env=self.env, capture_output=True, text=True)
        if r.returncode not in ok:
            raise Refused(f"rclone {args[0]} failed: " + (r.stderr.strip()[-600:] or f"exit {r.returncode}"))
        return r.stdout.splitlines()

    def names(self, sub=""):
        """What is there; nothing for a folder that is not (exit 3). Any other failure is one."""
        return self.rclone("lsf", f"{self.root}/{sub}".rstrip("/"), ok=(0, 3))

    def fetch(self, stream, to):
        """The stream's files as published, the index also unpacked, as `Packages`. False if there is no index."""
        if "Packages.gz" not in self.names(stream):
            return False
        self.rclone("copy", "--include", "/Packages*", f"{self.root}/{stream}", to)
        with open(os.path.join(to, "Packages"), "wb") as out:
            try:
                with gzip.open(os.path.join(to, "Packages.gz")) as f:
                    shutil.copyfileobj(f, out)
            except (OSError, EOFError):
                out.truncate(0)                 # no signature fits it
        return True

    def pool(self, stage, dry=False):
        """New files only: --immutable fails where a file of that name has other contents."""
        self.rclone("copy", "--immutable", "--checksum", *(["--dry-run"] if dry else []), os.path.join(stage, "pool"),
                    f"{self.root}/pool")

    def upload(self, stage, stream):
        self.pool(stage)
        for f in ("Packages.changelog", "Packages.changelog.asc", "Packages.gz", "Packages.asc"):
            self.rclone("copyto", "--checksum", os.path.join(stage, stream, f), f"{self.root}/{stream}/{f}")


# ---- the commands ---------------------------------------------------------------------------------------------------
def published(target, key, work):
    """{stream: ({name: Package}, {recipe: changelog})} of every stream at the target, each checked against the key."""
    out = {}
    for s in [n[:-1] for n in target.names() if n.endswith("/") and STREAM.fullmatch(n[:-1])]:
        d = os.path.join(work, s)
        os.makedirs(d)
        if not target.fetch(s, d):
            continue
        for f in ("Packages", "Packages.changelog"):
            if key.signed(os.path.join(d, f)) is None:
                raise Refused(f"{s}: the published {f} does not match its signature by this key. If an upload was cut short, "
                              "finish it: publish-packages.py upload STAGE")
        with open(os.path.join(d, "Packages")) as f, open(os.path.join(d, "Packages.changelog")) as g:
            out[s] = read_index(f.read()), read_changelogs(g.read())
        others = {p.stream or "none" for p in out[s][0].values()} - {s}
        if others:
            raise Refused(f"{s}: the published index is for the stream {', '.join(sorted(others))}")
    return out


def from_build(build, pool):
    """The packages and changelogs of a build, and the packages of its root image, which meet dependencies and are never
    published. The package files go to the folder POOL, each checked against the index."""
    if os.path.isdir(build):
        build = os.path.join(build, FEED + ".tar")
    logs = {}
    try:
        with tarfile.open(build) as t:
            pkgs = read_index(t.extractfile(f"{FEED}/Packages").read().decode())
            records = t.extractfile(f"{FEED}/base-status").read().decode()
            base = [p for p in map(Installed, re.split(r"\n\s*\n", records)) if p.name]
            for p in pkgs.values():
                h, dst = hashlib.sha256(), os.path.join(pool, p.file)
                with t.extractfile(f"{FEED}/{p.file}") as src, open(dst, "wb") as out:
                    for block in iter(lambda: src.read(1 << 20), b""):
                        h.update(block)
                        out.write(block)
                if h.hexdigest() != p.sha256 or os.path.getsize(dst) != p.size:
                    raise Refused(f"{build}: {p.file} is not the file its index lists")
                if "CLOSED" in p.get("License").split():
                    raise Refused(f"{p.name}: licence CLOSED, not for publishing")
            for m in t.getmembers():
                if m.isfile() and re.fullmatch(rf"{FEED}/changelogs/[^/]+\.changelog", m.name):
                    recipe = os.path.basename(m.name)[:-len(".changelog")]
                    got = read_changelogs(t.extractfile(m).read().decode())
                    if list(got) != [recipe]:
                        raise Refused(f"{recipe}.changelog has entries for {', '.join(got) or 'nothing'}")
                    version, have = got[recipe][0], {p.version for p in pkgs.values() if p.recipe == recipe}
                    if have and version not in have:
                        raise Refused(f"{recipe}: the newest entry of its changelog is {version}, the package is {', '.join(have)}")
                    if have:
                        logs.update(got)
    except (OSError, KeyError, tarfile.TarError) as e:
        raise Refused(f"{build}: {e}")
    return {n: p.pooled() for n, p in pkgs.items()}, logs, base


def compare(new, streams, stream, lacks):
    """The packages that are new or raised in the stream. Refuses what a headset would not or must not take. LACKS: the
    dependencies they do not meet."""
    old, bad = streams.get(stream, ({}, {}))[0], []
    for s, (pkgs, _) in streams.items():
        bad += [f"{p.name} {p.version}: other contents than published in {s} under the same version; raise the version"
                for p in new.values() if p.name in pkgs and pkgs[p.name].id == p.id and pkgs[p.name].sha256 != p.sha256]
    bad += [f"{p.name} {p.version} is lower than {old[p.name].version}, published in {stream}"
            for p in new.values() if p.name in old and order(p.version) < order(old[p.name].version)]
    bad += lacks
    if bad:
        raise Refused("\n  ".join(["the stream stays as it is:"] + list(dict.fromkeys(bad))))
    changed = sorted((p for p in new.values() if p.name not in old or old[p.name].version != p.version), key=lambda p: p.name)
    for p in changed:
        print(f"  {p.name} {old[p.name].version + ' -> ' if p.name in old else 'new: '}{p.version}  {p.size / 1e6:.1f} MB")
    for n in sorted(set(old) - set(new)):
        print(f"  {n} {old[n].version} no longer listed")
    print(f"{stream}: {len(new)} packages, {len(changed)} new or raised ({sum(p.size for p in changed) / 1e6:.1f} MB)")
    return changed


def write(stage, stream, pkgs, logs):
    """The stream's files; returns those to sign."""
    d = os.path.join(stage, stream)
    os.makedirs(d)
    index = "".join(f"{pkgs[n].text}\nStream: {stream}\n\n" for n in sorted(pkgs)).encode()
    for name, data in (("Packages", index), ("Packages.gz", gzip.compress(index, mtime=0)),
                       ("Packages.changelog", "".join(logs[r][1] for r in sorted(logs)).encode())):
        with open(os.path.join(d, name), "wb") as f:
            f.write(data)
    return [os.path.join(d, "Packages"), os.path.join(d, "Packages.changelog")]


def send(target, stage, stream):
    try:
        target.upload(stage, stream)
    except (Refused, KeyboardInterrupt) as e:
        raise Refused(f"{e if str(e) else 'stopped'}\nThe upload is not complete. Finish it with: "
                      f"publish-packages.py upload {stage}")
    shutil.rmtree(stage)
    print(f"{stream}: published")


def publish(a, target, key, work):
    streams, stage = published(target, key, work), tempfile.mkdtemp(prefix="oqvr-feed-")
    try:
        os.mkdir(os.path.join(stage, "pool"))
        if a.command == "publish":
            pkgs, logs, base = from_build(a.build, os.path.join(stage, "pool"))
            lacks = unmet(pkgs, base)
        else:
            if a.source not in streams:
                raise Refused(f"nothing is published in {a.source}")
            (src, src_logs), (pkgs, logs) = streams[a.source], map(dict, streams.get(a.stream, ({}, {})))
            for n in a.packages:
                if n not in src:
                    raise Refused(f"{a.source} has no package {n}")
                pkgs[n] = src[n]
                if src[n].recipe in src_logs:
                    logs[src[n].recipe] = src_logs[src[n].recipe]
            # What a published stream does not meet itself, the root image does: it was checked against that when published.
            known = {x for s in (a.source, a.stream) if s in streams for x in unmet(streams[s][0])}
            lacks = [x for x in unmet(pkgs) if x not in known]
        silent = [p.name for p in compare(pkgs, streams, a.stream, lacks) if p.recipe not in logs]
        if silent:
            print(f"no changelog: {', '.join(silent)}")
        if streams.get(a.stream) == (pkgs, logs):
            print("nothing to publish")
            return
        target.pool(stage, dry=True)            # before anyone types a passphrase
        paths = write(stage, a.stream, pkgs, logs)
        if a.dry_run:
            print("dry run: nothing signed, nothing written")
            return
        key.sign(paths)
        ready, stage = stage, None
        send(target, ready, a.stream)
    finally:
        if stage:
            shutil.rmtree(stage)


def finish(a, target, key, work):
    found = [s for s in os.listdir(a.stage) if STREAM.fullmatch(s)] if os.path.isdir(os.path.join(a.stage, "pool")) else []
    if len(found) != 1:
        raise Refused(f"{a.stage} is not what an upload left")
    stream, d = found[0], os.path.join(a.stage, found[0])
    ours = key.signed(os.path.join(d, "Packages"))
    with open(os.path.join(d, "Packages"), "rb") as f, gzip.open(os.path.join(d, "Packages.gz")) as g:
        if ours is None or key.signed(os.path.join(d, "Packages.changelog")) is None or f.read() != g.read():
            raise Refused(f"{a.stage}: not signed by this key")
    if target.fetch(stream, work) and (key.signed(os.path.join(work, "Packages")) or 0) > ours:
        raise Refused(f"{stream}: a newer index is published already")
    if a.dry_run:
        print(f"dry run: would finish the upload of {stream}")
        return
    send(target, a.stage, stream)


def main(argv):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                usage="publish-packages.py publish|move|upload ... (below)")
    sub = p.add_subparsers(dest="command", required=True)
    for c in ("publish", "move", "upload"):
        q = sub.add_parser(c)
        if c == "publish":
            q.add_argument("build")
        elif c == "move":
            q.add_argument("packages", nargs="+")
            q.add_argument("--from", dest="source", required=True)
        else:
            q.add_argument("stage")
        if c != "upload":
            q.add_argument("--stream", required=True)
        q.add_argument("--target", required=True)
        q.add_argument("--r2-env")
        q.add_argument("--key", required=True)
        q.add_argument("--dry-run", action="store_true")
    a = p.parse_args(argv)
    try:
        for s in (getattr(a, "stream", None), getattr(a, "source", None)):
            if s and not STREAM.fullmatch(s):
                raise Refused(f"a stream is a series such as 0.7, or 0.7-testing; got {s!r}")
        with tempfile.TemporaryDirectory(prefix="oqvr-feed-") as work:
            (finish if a.command == "upload" else publish)(a, Target(a.target, a.r2_env), Key(a.key), work)
    except Refused as e:
        print(f"publish-packages: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
