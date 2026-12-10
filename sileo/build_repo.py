#!/usr/bin/env python3
"""Build the MLESP Sileo repository (rootless + rootful flat feeds).

This deliberately does not need dpkg: it writes Debian ar archives and the
Packages/Release indexes directly, so the same script runs on Windows, macOS
and Linux. CI still verifies the result with dpkg-deb on Ubuntu.

Usage:
  python sileo/build_repo.py \
      --daemon dist/mlespd \
      --probe  dist/memprobe \
      --app    dist/MLESP.app \
      --out    sileo-dist \
      --version 0.2.0
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import os
import shutil
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PACKAGE = "com.mlesp.ios"
MAINTAINER = "clericall <onlylaimy@gmail.com>"
HOMEPAGE = "https://github.com/clericall/mlisp"
DESCRIPTION = (
    "MLESP radar and memory daemon\n"
    " One package installs the MLESP radar app and the mlespd daemon.\n"
    " The daemon starts under launchd and listens on 127.0.0.1:28960.\n"
    " Requires a jailbroken device with rootless or rootful dpkg."
)

FLAVORS = {
    "rootless": {
        "arch": "iphoneos-arm64",
        "prefix": "var/jb",
        "plist": "sileo/payload/com.mlesp.daemon.rootless.plist",
        "app": "var/jb/Applications/MLESP.app",
        "plist_path": "var/jb/Library/LaunchDaemons/com.mlesp.daemon.plist",
        "log_dir": "var/jb/var/log",
        "icon": "file:///var/jb/Applications/MLESP.app/AppIcon60x60@3x.png",
    },
    "rootful": {
        "arch": "iphoneos-arm",
        "prefix": "",
        "plist": "sileo/payload/com.mlesp.daemon.rootful.plist",
        "app": "Applications/MLESP.app",
        "plist_path": "Library/LaunchDaemons/com.mlesp.daemon.plist",
        "log_dir": "var/log",
        "icon": "file:///Applications/MLESP.app/AppIcon60x60@3x.png",
    },
}


# ---------------------------------------------------------------------------
# Debian packaging primitives
# ---------------------------------------------------------------------------

def _gz(data: bytes) -> bytes:
    out = io.BytesIO()
    with gzip.GzipFile(fileobj=out, mode="wb", mtime=0) as gz:
        gz.write(data)
    return out.getvalue()


def _tar(entries: list[tuple[str, bytes | None, int]], owner: str) -> bytes:
    """entries: (name, content or None for directory, mode)."""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tar:
        for name, content, mode in entries:
            info = tarfile.TarInfo(name)
            info.mode = mode
            info.uid = 0
            info.gid = 0
            info.uname = "root"
            info.gname = owner
            info.mtime = 0
            if content is None:
                info.type = tarfile.DIRTYPE
                info.size = 0
                tar.addfile(info)
            else:
                info.size = len(content)
                tar.addfile(info, io.BytesIO(content))
    return _gz(raw.getvalue())


def _ar(members: list[tuple[str, bytes]]) -> bytes:
    out = bytearray(b"!<arch>\n")
    for name, payload in members:
        header = (
            f"{name:<16}"
            f"{0:<12}"
            f"{0:<6}"
            f"{0:<6}"
            f"{0o100644:<8o}"
            f"{len(payload):<10}"
            "`\n"
        ).encode("ascii")
        if len(header) != 60:
            raise ValueError(f"ar header for {name} is {len(header)} bytes")
        out += header
        out += payload
        if len(payload) % 2:
            out += b"\n"
    return bytes(out)


def build_deb(stage: Path, out: Path, control: str,
              scripts: dict[str, str]) -> None:
    control_entries: list[tuple[str, bytes | None, int]] = [
        ("./control", control.encode("utf-8"), 0o644),
    ]
    for name, body in scripts.items():
        control_entries.append((f"./{name}", body.encode("utf-8"), 0o755))

    data_entries: list[tuple[str, bytes | None, int]] = []
    for path in sorted(stage.rglob("*")):
        rel = path.relative_to(stage).as_posix()
        if path.is_dir():
            data_entries.append((f"./{rel}", None, 0o755))
        else:
            # Set modes by role, not by the host filesystem: Windows cannot
            # represent 0755 and would otherwise publish a non-executable bin.
            executable = path.name in ("mlespd", "memprobe", "MLESP")
            data_entries.append((f"./{rel}", path.read_bytes(),
                                 0o755 if executable else 0o644))

    members = [
        ("debian-binary", b"2.0\n"),
        ("control.tar.gz", _tar(control_entries, "root")),
        ("data.tar.gz", _tar(data_entries, "root")),
    ]
    out.write_bytes(_ar(members))


# ---------------------------------------------------------------------------
# Staging
# ---------------------------------------------------------------------------

def copy_file(src: Path, dst: Path, mode: int) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)
    os.chmod(dst, mode)


def copy_tree(src: Path, dst: Path) -> None:
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst)


def stage_flavor(stage: Path, flavor: str, daemon: Path, probe: Path | None,
                 app: Path) -> None:
    cfg = FLAVORS[flavor]
    prefix = Path(cfg["prefix"]) if cfg["prefix"] else Path()

    copy_file(daemon, stage / prefix / "usr/bin/mlespd", 0o755)
    if probe and probe.exists():
        copy_file(probe, stage / prefix / "usr/bin/memprobe", 0o755)

    copy_tree(app, stage / cfg["app"])
    exe = stage / cfg["app"] / "MLESP"
    if exe.exists():
        os.chmod(exe, 0o755)
    for p in (stage / cfg["app"]).rglob("*"):
        if p.is_file() and p.name != "MLESP":
            os.chmod(p, 0o644)

    copy_file(ROOT / cfg["plist"], stage / cfg["plist_path"], 0o644)
    (stage / cfg["log_dir"]).mkdir(parents=True, exist_ok=True)


def control_text(flavor: str, version: str, installed_kb: int) -> str:
    cfg = FLAVORS[flavor]
    return (
        f"Package: {PACKAGE}\n"
        f"Name: MLESP\n"
        f"Version: {version}\n"
        f"Architecture: {cfg['arch']}\n"
        f"Description: {DESCRIPTION}\n"
        f"Maintainer: {MAINTAINER}\n"
        f"Author: clericall\n"
        f"Section: Utilities\n"
        f"Priority: optional\n"
        f"Installed-Size: {installed_kb}\n"
        f"Depends: firmware (>= 14.0)\n"
        f"Homepage: {HOMEPAGE}\n"
        f"Icon: {cfg['icon']}\n"
    )


def postinst(flavor: str) -> str:
    cfg = FLAVORS[flavor]
    plist = "/" + cfg["plist_path"]
    app = "/" + cfg["app"]
    log = "/" + cfg["log_dir"] + "/mlespd.log"
    return f"""#!/bin/sh
set -e
PLIST="{plist}"
APP="{app}"
LOG="{log}"

mkdir -p "$(dirname "$LOG")"
touch "$LOG"
chmod 644 "$LOG" 2>/dev/null || true

LAUNCHCTL=""
for L in /var/jb/usr/bin/launchctl /var/jb/bin/launchctl /usr/bin/launchctl /bin/launchctl; do
    if [ -x "$L" ]; then
        LAUNCHCTL="$L"
        break
    fi
done
if [ -z "$LAUNCHCTL" ] && command -v launchctl >/dev/null 2>&1; then
    LAUNCHCTL="$(command -v launchctl)"
fi

if [ -n "$LAUNCHCTL" ]; then
    "$LAUNCHCTL" bootout system "$PLIST" >/dev/null 2>&1 || true
    if ! "$LAUNCHCTL" bootstrap system "$PLIST" >/dev/null 2>&1; then
        "$LAUNCHCTL" load -w "$PLIST" >/dev/null 2>&1 || true
    fi
fi

for U in /var/jb/usr/bin/uicache /usr/bin/uicache; do
    if [ -x "$U" ]; then
        "$U" -a >/dev/null 2>&1 || "$U" -p "$APP" >/dev/null 2>&1 || true
        break
    fi
done

exit 0
"""


def prerm(flavor: str) -> str:
    plist = "/" + FLAVORS[flavor]["plist_path"]
    return f"""#!/bin/sh
PLIST="{plist}"
LAUNCHCTL=""
for L in /var/jb/usr/bin/launchctl /var/jb/bin/launchctl /usr/bin/launchctl /bin/launchctl; do
    if [ -x "$L" ]; then
        LAUNCHCTL="$L"
        break
    fi
done
if [ -z "$LAUNCHCTL" ] && command -v launchctl >/dev/null 2>&1; then
    LAUNCHCTL="$(command -v launchctl)"
fi
if [ -n "$LAUNCHCTL" ]; then
    "$LAUNCHCTL" bootout system "$PLIST" >/dev/null 2>&1 || \\
        "$LAUNCHCTL" unload -w "$PLIST" >/dev/null 2>&1 || true
fi
exit 0
"""


def postrm() -> str:
    return """#!/bin/sh
for U in /var/jb/usr/bin/uicache /usr/bin/uicache; do
    if [ -x "$U" ]; then
        "$U" -a >/dev/null 2>&1 || true
        break
    fi
done
exit 0
"""


# ---------------------------------------------------------------------------
# Repository index
# ---------------------------------------------------------------------------

def deb_control(deb: Path) -> str:
    """Read control out of a .deb without dpkg (used for the Packages index)."""
    data = deb.read_bytes()
    if not data.startswith(b"!<arch>\n"):
        raise ValueError(f"{deb} is not an ar archive")
    off = 8
    while off + 60 <= len(data):
        header = data[off:off + 60]
        name = header[:16].decode("ascii").strip()
        size = int(header[48:58].decode("ascii").strip())
        body = data[off + 60:off + 60 + size]
        if name.startswith("control.tar"):
            with tarfile.open(fileobj=io.BytesIO(body), mode="r:*") as tar:
                for member in tar.getmembers():
                    if member.name.lstrip("./") == "control":
                        return tar.extractfile(member).read().decode("utf-8")
        off += 60 + size + (size % 2)
    raise ValueError(f"no control member in {deb}")


def packages_entry(rel_name: str, deb: Path, control: str) -> str:
    data = deb.read_bytes()
    fields: dict[str, str] = {}
    current = None
    for line in control.splitlines():
        if line[:1] in (" ", "\t") and current:
            fields[current] += "\n" + line
        elif ": " in line:
            k, v = line.split(": ", 1)
            fields[k] = v
            current = k
        else:
            current = None
    fields.update({
        "Filename": f"./{rel_name}",
        "Size": str(len(data)),
        "MD5sum": hashlib.md5(data).hexdigest(),
        "SHA1": hashlib.sha1(data).hexdigest(),
        "SHA256": hashlib.sha256(data).hexdigest(),
    })
    order = [
        "Package", "Name", "Version", "Architecture", "Description", "Section",
        "Priority", "Maintainer", "Author", "Installed-Size", "Depends",
        "Homepage", "Icon", "Filename", "Size", "MD5sum", "SHA1", "SHA256",
    ]
    lines = []
    for key in order:
        if key in fields:
            lines.append(f"{key}: {fields[key]}")
    return "\n".join(lines) + "\n"


def write_release(feed: Path, version: str, flavor: str) -> None:
    packages = (feed / "Packages").read_bytes()
    packages_gz = (feed / "Packages.gz").read_bytes()
    arch = FLAVORS[flavor]["arch"]
    rows_md5 = []
    rows_sha = []
    for name, data in (("Packages", packages), ("Packages.gz", packages_gz)):
        rows_md5.append(f" {hashlib.md5(data).hexdigest()} {len(data):>16} {name}")
        rows_sha.append(f" {hashlib.sha256(data).hexdigest()} {len(data):>16} {name}")
    release = (
        "Origin: MLESP\n"
        "Label: MLESP\n"
        "Suite: stable\n"
        f"Version: {version}\n"
        "Codename: ios\n"
        f"Architectures: {arch}\n"
        "Components: main\n"
        "Description: MLESP iOS radar and memory daemon\n"
        "MD5Sum:\n" + "\n".join(rows_md5) + "\n"
        "SHA256:\n" + "\n".join(rows_sha) + "\n"
    )
    with open(feed / "Release", "w", encoding="utf-8", newline="\n") as fh:
        fh.write(release)


def human_size(n: int) -> str:
    if n >= 1024 * 1024:
        return f"{n / (1024 * 1024):.1f} MB"
    return f"{max(1, round(n / 1024))} KB"


def write_site(out: Path, version: str, base_url: str, sizes: dict[str, int]) -> None:
    template = (ROOT / "sileo/site/index.html").read_text(encoding="utf-8")
    replacements = {
        "{{VERSION}}": version,
        "{{ROOTLESS_URL}}": f"{base_url}/rootless/",
        "{{ROOTFUL_URL}}": f"{base_url}/rootful/",
        "{{ROOTLESS_SIZE}}": human_size(sizes["rootless"]),
        "{{ROOTFUL_SIZE}}": human_size(sizes["rootful"]),
        "{{ROOTLESS_DEB}}": f"com.mlesp.ios_{version}_iphoneos-arm64.deb",
        "{{ROOTFUL_DEB}}": f"com.mlesp.ios_{version}_iphoneos-arm.deb",
    }
    page = template
    for k, v in replacements.items():
        page = page.replace(k, v)
    with open(out / "index.html", "w", encoding="utf-8", newline="\n") as fh:
        fh.write(page)


# ---------------------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--daemon", required=True, type=Path)
    ap.add_argument("--app", required=True, type=Path)
    ap.add_argument("--probe", type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--version", required=True)
    ap.add_argument("--base-url", default="https://clericall.github.io/mlisp")
    args = ap.parse_args()

    for label, path in (("daemon", args.daemon), ("app", args.app)):
        if not path.exists():
            raise SystemExit(f"missing {label}: {path}")
    if not (args.app / "Info.plist").exists():
        raise SystemExit(f"{args.app} does not look like an app bundle")

    out: Path = args.out
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    sizes: dict[str, int] = {}
    for flavor in ("rootless", "rootful"):
        feed = out / flavor
        feed.mkdir()

        with tempfile.TemporaryDirectory() as td:
            stage = Path(td) / "stage"
            stage.mkdir()
            stage_flavor(stage, flavor, args.daemon, args.probe, args.app)

            installed_kb = max(
                1,
                sum(p.stat().st_size for p in stage.rglob("*") if p.is_file()) // 1024 + 1,
            )
            control = control_text(flavor, args.version, installed_kb)
            deb_name = f"{PACKAGE}_{args.version}_{FLAVORS[flavor]['arch']}.deb"
            deb_path = feed / deb_name
            build_deb(stage, deb_path, control, {
                "postinst": postinst(flavor),
                "prerm": prerm(flavor),
                "postrm": postrm(),
            })

        control = deb_control(deb_path)
        (feed / "Packages").write_bytes(
            packages_entry(deb_name, deb_path, control).encode("utf-8"))
        (feed / "Packages.gz").write_bytes(
            _gz((feed / "Packages").read_bytes()))
        write_release(feed, args.version, flavor)

        shutil.copyfile(ROOT / "sileo/assets/CydiaIcon.png", feed / "CydiaIcon.png")
        sizes[flavor] = deb_path.stat().st_size
        print(f"==> {flavor:8} {deb_name}  {human_size(sizes[flavor])}")

    shutil.copyfile(ROOT / "sileo/assets/CydiaIcon.png", out / "CydiaIcon.png")
    write_site(out, args.version, args.base_url.rstrip("/"), sizes)
    robots = ROOT / "sileo/site/robots.txt"
    if robots.exists():
        shutil.copyfile(robots, out / "robots.txt")

    print(f"==> repo   {out.resolve()}")
    print(f"==> source {args.base_url}/rootless/")
    print(f"==> source {args.base_url}/rootful/")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
