#!/usr/bin/env python3
"""Verify the built Sileo feed without dpkg.

Checks the ar/deb structure, control fields, payload paths and modes, the
Packages checksums, Release hashes, and that each feed references its own deb.

Usage: python sileo/verify_repo.py --dir sileo-dist --version 0.2.0
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import sys
import tarfile
from pathlib import Path

PACKAGE = "com.mlesp.ios"
ARCH = {"rootless": "iphoneos-arm64", "rootful": "iphoneos-arm"}


def fail(msg: str) -> None:
    print(f"FAIL: {msg}")
    raise SystemExit(1)


def ar_members(data: bytes):
    if not data.startswith(b"!<arch>\n"):
        fail("not an ar archive")
    off = 8
    longnames = b""
    while off + 60 <= len(data):
        header = data[off:off + 60]
        name = header[:16].decode("ascii", "replace").strip()
        try:
            size = int(header[48:58].decode("ascii").strip())
        except ValueError:
            fail(f"bad ar header at {off}")
        body = data[off + 60:off + 60 + size]
        if name == "//":
            longnames = body
        elif name.startswith("/") and name[1:].isdigit():
            idx = int(name[1:])
            name = longnames[idx:].split(b"/\n", 1)[0].decode("ascii", "replace")
        else:
            name = name.rstrip("/")
        yield name, body
        off += 60 + size + (size % 2)


def tar_members(blob: bytes):
    with tarfile.open(fileobj=io.BytesIO(blob), mode="r:*") as tar:
        return {m.name.lstrip("./"): m for m in tar.getmembers()}


def parse_packages(text: str) -> list[dict[str, str]]:
    entries, cur = [], {}
    for line in text.splitlines():
        if not line.strip():
            if cur:
                entries.append(cur)
                cur = {}
            continue
        if line[:1] in (" ", "\t"):
            continue
        if ":" in line:
            k, v = line.split(":", 1)
            cur[k.strip()] = v.strip()
    if cur:
        entries.append(cur)
    return entries


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True, type=Path)
    ap.add_argument("--version", required=True)
    args = ap.parse_args()

    root: Path = args.dir
    if not (root / "index.html").exists():
        fail("missing landing page index.html")
    if not (root / "CydiaIcon.png").exists():
        fail("missing CydiaIcon.png at repo root")

    for flavor, arch in ARCH.items():
        feed = root / flavor
        for name in ("Packages", "Packages.gz", "Release", "CydiaIcon.png"):
            if not (feed / name).exists():
                fail(f"{flavor}: missing {name}")

        packages_raw = (feed / "Packages").read_bytes()
        packages_text = packages_raw.decode("utf-8")
        with gzip.open(feed / "Packages.gz", "rb") as gz:
            if gz.read() != packages_raw:
                fail(f"{flavor}: Packages.gz does not match Packages")

        entries = parse_packages(packages_text)
        if len(entries) != 1:
            fail(f"{flavor}: expected one package, got {len(entries)}")
        pkg = entries[0]

        if pkg.get("Package") != PACKAGE:
            fail(f"{flavor}: wrong Package {pkg.get('Package')}")
        if pkg.get("Version") != args.version:
            fail(f"{flavor}: wrong Version {pkg.get('Version')}")
        if pkg.get("Architecture") != arch:
            fail(f"{flavor}: wrong Architecture {pkg.get('Architecture')}")

        deb_name = f"{PACKAGE}_{args.version}_{arch}.deb"
        deb = feed / deb_name
        if not deb.exists():
            fail(f"{flavor}: missing {deb_name}")
        if pkg.get("Filename") != f"./{deb_name}":
            fail(f"{flavor}: Packages Filename is {pkg.get('Filename')}")

        data = deb.read_bytes()
        expected = {
            "Size": str(len(data)),
            "MD5sum": hashlib.md5(data).hexdigest(),
            "SHA1": hashlib.sha1(data).hexdigest(),
            "SHA256": hashlib.sha256(data).hexdigest(),
        }
        for key, want in expected.items():
            if pkg.get(key) != want:
                fail(f"{flavor}: {key} mismatch in Packages")

        members = dict(ar_members(data))
        if "debian-binary" not in members:
            fail(f"{flavor}: missing debian-binary")
        if members["debian-binary"] != b"2.0\n":
            fail(f"{flavor}: bad debian-binary")

        control = tar_members(members["control.tar.gz"])
        for script in ("control", "postinst", "prerm", "postrm"):
            if script not in control:
                fail(f"{flavor}: control.tar missing {script}")

        control_text = b""
        with tarfile.open(fileobj=io.BytesIO(members["control.tar.gz"]), mode="r:*") as tar:
            for m in tar.getmembers():
                if m.name.lstrip("./") == "control":
                    control_text = tar.extractfile(m).read()
                if m.name.lstrip("./") in ("postinst", "prerm", "postrm"):
                    if not (m.mode & 0o111):
                        fail(f"{flavor}: {m.name} is not executable")
            if b"Package: " + PACKAGE.encode() not in control_text:
                fail(f"{flavor}: control has no Package field")
            if b"Architecture: " + arch.encode() not in control_text:
                fail(f"{flavor}: control has no Architecture field")

        payload = tar_members(members["data.tar.gz"])
        prefix = "var/jb/" if flavor == "rootless" else ""
        required = [
            prefix + "usr/bin/mlespd",
            prefix + "Applications/MLESP.app/MLESP",
            prefix + "Applications/MLESP.app/Info.plist",
            prefix + "Applications/MLESP.app/AppIcon60x60@3x.png",
            prefix + "Library/LaunchDaemons/com.mlesp.daemon.plist",
        ]
        for path in required:
            if path not in payload:
                fail(f"{flavor}: payload missing {path}")
        if payload[prefix + "usr/bin/mlespd"].mode & 0o111 == 0:
            fail(f"{flavor}: mlespd is not executable")
        if payload[prefix + "Library/LaunchDaemons/com.mlesp.daemon.plist"].mode & 0o444 == 0:
            fail(f"{flavor}: launchd plist is not readable")

        release = (feed / "Release").read_text(encoding="utf-8")
        for line in release.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2] in ("Packages", "Packages.gz"):
                name, digest = parts[2], parts[0]
                blob = (feed / name).read_bytes()
                if len(digest) == 64:
                    if hashlib.sha256(blob).hexdigest() != digest:
                        fail(f"{flavor}: Release SHA256 mismatch for {name}")
                else:
                    if hashlib.md5(blob).hexdigest() != digest:
                        fail(f"{flavor}: Release MD5 mismatch for {name}")
        if f"Architectures: {arch}" not in release:
            fail(f"{flavor}: Release has wrong architecture")

        print(f"  {flavor:8} {deb_name}  {len(data)} bytes  ok")

    page = (root / "index.html").read_text(encoding="utf-8")
    if args.version not in page:
        fail("landing page is missing the version")
    if "{{" in page:
        fail("landing page still has unreplaced template tokens")

    print("PASS: feed structure, payloads, checksums and Release all match")
    return 0


if __name__ == "__main__":
    sys.exit(main())
