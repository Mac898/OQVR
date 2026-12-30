#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the signed list of system images that the web installer reads from the update server. Host only; needs openssl 3.

  image-list.py IMAGE... --key KEY.pem --pub PUB.pem --out DIR

Every image is checked first (system-image.py). DIR gets list.json, list.json.sigs and nothing else; upload them after the
images, all into one folder. openssl asks for the key's passphrase.

list.json: format "oqvr-images", format_version 1, model, issued (a date), images [{version, file, size, sha256}], in the
order given, the first being the one the page offers.
list.json.sigs: {"signatures": [{"algorithm": "ed25519", "signature": base64}]}, each over the bytes of list.json. There is
room for a second kind beside it; readers need ed25519 and ignore what they do not know.
"""
import argparse
import base64
import datetime
import hashlib
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def entry(path, pub):
    p = subprocess.run([sys.executable, "-I", os.path.join(HERE, "system-image.py"), "check", path, "--pub", pub],
                       capture_output=True, text=True)
    if p.returncode:
        sys.exit(f"{path}: {p.stderr.strip()}")
    version, _, rest = p.stdout.partition(" for ")
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while b := f.read(1 << 20):
            h.update(b)
    return rest.partition(",")[0], {"version": version, "file": os.path.basename(path), "size": os.path.getsize(path), "sha256": h.hexdigest()}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="+")
    for o in ("--key", "--pub", "--out"):
        ap.add_argument(o, required=True)
    a = ap.parse_args()
    entries = [entry(i, a.pub) for i in a.image]
    models = {m for m, _ in entries}
    if len(models) != 1 or len({e["file"] for _, e in entries}) != len(entries):
        sys.exit("the images must be for one model, each with a name of its own")
    raw = json.dumps({"format": "oqvr-images", "format_version": 1, "model": models.pop(),
                      "issued": datetime.datetime.now(datetime.timezone.utc).date().isoformat(), "images": [e for _, e in entries]}, indent=1).encode()
    with tempfile.TemporaryDirectory() as d:
        msg, sig = os.path.join(d, "list"), os.path.join(d, "sig")
        with open(msg, "wb") as f:
            f.write(raw)
        # stdin and the terminal stay the user's, for the passphrase
        for cmd in (("-sign", "-inkey", a.key, "-out", sig), ("-verify", "-pubin", "-inkey", a.pub, "-sigfile", sig)):
            p = subprocess.run(["openssl", "pkeyutl", *cmd, "-rawin", "-in", msg], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            if p.returncode:
                sys.exit(f"not signed: KEY and PUB do not fit, or {p.stderr.decode(errors='replace').strip()[-200:]}")
        with open(sig, "rb") as f:
            signature = base64.b64encode(f.read()).decode()
    os.makedirs(a.out, exist_ok=True)
    for name, data in (("list.json", raw),
                       ("list.json.sigs", json.dumps({"signatures": [{"algorithm": "ed25519", "signature": signature}]}).encode())):
        with open(os.path.join(a.out, name), "wb") as f:
            f.write(data)
    print(f"{a.out}: {', '.join(e['version'] for _, e in entries)}")


if __name__ == "__main__":
    main()
