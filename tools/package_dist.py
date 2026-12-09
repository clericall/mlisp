# Builds a clean distribution folder.
#
# The point is ship-list discipline: the working tree contains the offset
# recipe (HANDOFF.md, ESP_RECIPE.md, dump.txt, _ro.txt), build scripts and
# tooling. None of that should ever reach a customer, because it documents
# exactly how the fields are found.
#
# Usage:  python tools\package_dist.py [--with-platform-tools]
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIST = os.path.join(ROOT, "dist")

# The MSBuild output dir. build_client.bat links into x64\Release, NOT the repo
# root, so the packager has to look there or it ships whatever stale copy of the
# exes happens to be sitting at the top level.
BUILD_DIR = os.path.join(ROOT, "x64", "Release")

# Everything the launcher and client actually need at runtime.
FILES = [
    "MLESP.exe",
    "MLESPLauncher.exe",
    "minimap.jpg",
    "mlesp_auth.ini",
]
DIRS = [
    "icons",
    "daemon",           # only mlrd.exe is copied, see below
]
# Files inside DIRS that are required (everything else in those dirs is skipped).
DIR_FILES = {
    "daemon": ["mlrd.exe"],
}
# Never ship these, even if they reappear in the tree.
BANNED = [
    "HANDOFF.md", "ESP_RECIPE.md", "NEXT_AI.md", "lo.md",
    "dump.txt", "_ro.txt", "_client_out.txt", "_client_err.txt",
    "readmetofollow where we are at.txt", "KIMI K2.6 Code System prompt __.md",
]


def copy_file(src, dst):
    if not os.path.isfile(src):
        print("  MISSING  %s" % os.path.basename(src))
        return False
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)
    print("  + %s (%d bytes)" % (os.path.relpath(dst, DIST),
                                 os.path.getsize(dst)))
    return True


def main():
    if os.path.isdir(DIST):
        shutil.rmtree(DIST)
    os.makedirs(DIST)

    print("Packaging to %s" % DIST)

    for rel in FILES:
        src = os.path.join(ROOT, rel)
        # Prefer the freshly built binary, fall back to the top-level copy.
        if rel.endswith(".exe") and os.path.isfile(os.path.join(BUILD_DIR, rel)):
            src = os.path.join(BUILD_DIR, rel)
        copy_file(src, os.path.join(DIST, rel))

    for d in DIRS:
        wanted = DIR_FILES.get(d)
        src_dir = os.path.join(ROOT, d)
        if not os.path.isdir(src_dir):
            print("  MISSING DIR  %s" % d)
            continue
        if wanted is None:
            shutil.copytree(src_dir, os.path.join(DIST, d))
            n = sum(len(f) for _, _, f in os.walk(os.path.join(DIST, d)))
            print("  + %s\\ (%d files)" % (d, n))
        else:
            for f in wanted:
                copy_file(os.path.join(src_dir, f), os.path.join(DIST, d, f))

    if "--with-platform-tools" in sys.argv:
        src = os.path.join(ROOT, "platform-tools")
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(DIST, "platform-tools"))
            print("  + platform-tools\\")

    # Sanity check: nothing banned may have been copied.
    leaked = []
    for dirpath, _, files in os.walk(DIST):
        for f in files:
            if f in BANNED:
                leaked.append(os.path.relpath(os.path.join(dirpath, f), DIST))
    print("")
    if leaked:
        print("ERROR - banned files present:")
        for l in leaked:
            print("   ! %s" % l)
        return 1

    total = sum(os.path.getsize(os.path.join(dp, f))
                for dp, _, fs in os.walk(DIST) for f in fs)
    print("OK - %d files, %.2f MB total" % (
        sum(len(fs) for _, _, fs in os.walk(DIST)), total / 1048576.0))
    print("")
    print("Before shipping:")
    print("  * rotate the KeyAuth Application Secret")
    print("  * confirm mlesp_auth.ini has name/ownerid but no secret")
    print("  * the shipped daemon binary no longer contains field/class names")
    return 0


if __name__ == "__main__":
    sys.exit(main())
