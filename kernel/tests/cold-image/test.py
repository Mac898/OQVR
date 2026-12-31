#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""kernel/cold/pack.py on made-up trees and board overlays. Host only; needs dtc and fdtoverlay.

    python3 -I kernel/tests/cold-image/test.py
"""
import contextlib
import gzip
import io
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "cold"))
import pack  # noqa: E402

TREE = """/dts-v1/;
/ { compatible = "oculus,hollywood", "qcom,sm8250"; #address-cells = <2>; #size-cells = <2>;
	chosen { };
	intc: interrupt-controller { phandle = <7>; };
	smmu { compatible = "%s"; interrupt-parent = <&intc>; };
	%s
};
"""
BOARD = """/dts-v1/;
/plugin/;
/ { compatible = "qcom,kona"; qcom,board-id = <64 %d>;
	fragment@0 { target = <&soc>; __overlay__ { own: thing { compatible = "a,b"; link = <&own &tlmm>; }; }; };
	fragment@1 { target = <&BOB>; __overlay__ { regulator-min-microvolt = <1>; status = "okay"; }; };
	%s
};
"""
passed = failed = 0


def check(name, ok):
    global passed, failed
    passed += bool(ok)
    failed += not ok
    print(f"{'PASS' if ok else 'FAIL'}  {name}")


def dtc(tmp, name, text):
    out = tmp / name
    subprocess.run(["dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", str(out)], input=text.encode(), check=True)
    return out


def table(blobs):
    at, rows = 32 + 32 * len(blobs), b""
    for b in blobs:
        rows += struct.pack(">8I", len(b), at, 0, 0, 0, 0, 0, 0)
        at += len(b)
    return struct.pack(">8I", pack.DTBO_MAGIC, at, 32, 32, len(blobs), 32, 4096, 0) + rows + b"".join(blobs)


def main():
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        n = 0

        def run(entry, *more, **files):
            """(exit code, the image or None, what was said)"""
            nonlocal n
            n += 1
            out = files.pop("out", tmp / f"out{n}")
            args = [entry, "--image", str(files.get("image", tmp / "Image")), "--dtb", str(files.get("dtb", tree)),
                    "--initramfs", str(files.get("initramfs", tmp / "init.gz")), "--out", str(out), *map(str, more)]
            said = io.StringIO()
            with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
                rc = pack.main(args)
            return rc, out.read_bytes() if rc == 0 else None, said.getvalue()

        def parts(img):
            v = struct.unpack_from("<8s10I16s512s32s1024sIQIIQ", img)
            kernel, ramdisk, dtbo, at, dtb = v[1], v[3], v[15], v[16], v[18]
            page = lambda x: (x + 4095) // 4096 * 4096      # noqa: E731
            r = 4096 + page(kernel)
            t = r + page(ramdisk)
            if dtbo:
                assert at == t
            f = tmp / "got.dtb"
            f.write_bytes(img[t + page(dtbo):][:dtb])
            return v, img[4096:4096 + kernel], img[r:r + ramdisk], img[t:t + dtbo], pack.nodes_of(f)

        kernel = bytearray(8192)
        kernel[16:24] = struct.pack("<Q", 40 << 20)
        kernel[56:60] = b"ARM\x64"
        kernel[100:140] = b"Linux version 6.18.55-test (who@where) x"
        (tmp / "Image").write_bytes(kernel)
        ramdisk = gzip.compress(b"070701" + bytes(100))
        (tmp / "init.gz").write_bytes(ramdisk)
        tree = dtc(tmp, "tree.dtb", TREE % ("qcom,smmu-500", ""))
        board = dtc(tmp, "board.dtbo", BOARD % (17, ""))
        both = tmp / "dtbo.img"
        both.write_bytes(table([board.read_bytes(), dtc(tmp, "b2.dtbo", BOARD % (18, "fragment@2 { target = <&extra>; __overlay__ { }; };")).read_bytes()]))

        rc, img, said = run("ram", "--overlay", both)
        check("ram: an image", rc == 0)
        v, k, r, o, t = parts(img)
        check("header version 2, page 4096, the parts as given",
              v[0] == b"ANDROID!" and v[8] == 4096 and v[9] == 2 and k == kernel and r == ramdisk and not o)
        args = t["/chosen"]["bootargs"]
        check("the command line is in the tree, with the kernel's release",
              "rdinit=/init" in args and "6.18.55-test" in args and "@" not in args and not v[12].strip(b"\0"))
        check("the SoC's ID is there, no PMIC's", "0x164" in t["/"]["qcom,msm-id"] and not any("pmic" in p for p in t["/"]))
        stubs = [p for p in t if p.startswith(f"/{pack.STUBS}/")]
        check("a node for every label of every overlay, none that a driver looks at",
              {p.rsplit("/", 1)[1] for p in stubs} == {"soc", "tlmm", "BOB", "extra"}
              and not any("compatible" in t[p] for p in [*stubs, f"/{pack.STUBS}"]))
        rc, _, _ = run("ram", "--overlay", board)
        check("one overlay alone is taken too", rc == 0)

        bad = dtc(tmp, "bad.dtbo", BOARD % (17, 'fragment@2 { target-path = "/smmu"; __overlay__ { status = "disabled"; }; };'))
        rc, _, said = run("ram", "--overlay", bad)
        check("an overlay that changes our tree is refused, with where", rc == 1 and "/smmu" in said)
        rc, _, _ = run("ram", "--overlay", tmp / "init.gz")
        check("a file that is no overlay is refused", rc == 1)
        (tmp / "cut").write_bytes(both.read_bytes()[:400])
        rc, _, _ = run("ram", "--overlay", tmp / "cut")
        check("a cut-off dtbo image is refused", rc == 1)

        rc, img, _ = run("recovery")
        v, k, r, o, t = parts(img)
        ids = []
        for blob in pack.overlays(o):
            (tmp / "x.dtbo").write_bytes(blob)
            nodes = pack.nodes_of(tmp / "x.dtbo")
            ids.append(nodes["/"]["qcom,board-id"])
            check("recovery: the overlay asks for no label", pack.labels(nodes) == [])
        check("recovery: an overlay for each retail board", len(ids) == 2 and ids[0] != ids[1] and all("0x40" in i for i in ids))

        for name, compatible, more in (("a tree for a start from Android", "oculus,hollywood-apps-smmu-inherit", ""),
                                       ("a tree with qcom,pmic-id cells", "x", "qcom,pmic-id-size = <16>;"),):
            t = dtc(tmp, "no.dtb", (TREE % (compatible, "")).replace("chosen", more + " chosen", 1))
            check(f"{name} is refused", all(run(e, *a, dtb=t)[0] == 1 for e, a in (("ram", ("--overlay", both)), ("recovery", ()))))

        old = tmp / "old"
        old.write_bytes(b"keep")
        rc = run("recovery", out=old)[0]
        check("a file that exists is not written", rc == 1 and old.read_bytes() == b"keep")
        link = tmp / "link"
        link.symlink_to(tmp / "nowhere")
        check("nor is one behind a link", run("recovery", out=link)[0] == 1 and not (tmp / "nowhere").exists())
        kernel[16:24] = struct.pack("<Q", 253 << 20)
        (tmp / "big").write_bytes(kernel)
        check("a kernel too large for the memory is refused", run("recovery", image=tmp / "big")[0] == 1)
        (tmp / "fat.gz").write_bytes(ramdisk + bytes(64 << 20))
        check("an initramfs that is damaged or too large is refused", run("recovery", initramfs=tmp / "fat.gz")[0] == 1)
    print(f"{passed}/{passed + failed} passed")
    return failed != 0


if __name__ == "__main__":
    sys.exit(main())
