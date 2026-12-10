# iOS port

Three binaries and one app:

| path | what it is | state |
|---|---|---|
| `ios/memprobe` | feasibility probe: task ports, VM regions, reads, byte scan | source + build ready, needs a device run |
| `ios/daemon` | `mlespd`, the protocol server on Mach primitives | skeleton + all non-ESP ops implemented |
| `ios/app` | `MLESP.app`, UIKit radar client for loopback | builds in CI, packaged for Sileo |
| `shared/Protocol.h` | unchanged Android/iOS wire protocol | shared with `daemon/mlrd.c` |
| `sileo/` | Sileo feed builder, payload plists, landing page | rootless + rootful |

The Android daemon (`daemon/mlrd.c`) is untouched. Everything iOS lives here.

## One-click install (Sileo)

The release workflow builds the daemon, probe and app, packages them into one
`com.mlesp.ios` deb per jailbreak type, and publishes flat feeds to GitHub
Pages:

- rootless (`/var/jb`): `https://clericall.github.io/mlisp/rootless/`
- rootful (`/`): `https://clericall.github.io/mlisp/rootful/`

Add the matching URL in Sileo → Sources → **+**, install **MLESP**, then open
the app. The package's post-install script starts `com.mlesp.daemon` under
launchd; no SSH copy or `launchctl` command is needed. Details and the feed
verification steps are in [`../sileo/README.md`](../sileo/README.md).

`MLESP.app` auto-connects to `127.0.0.1:28960`, sends `OP_ATTACH` for
`MobileLegends`, and polls `OP_ESP_FRAME` at 10 Hz. It draws the same
`MlrdEspEntry` world positions on a 112 × 112 grid as the PC radar, with the
red-team 180° flip. The UI reports `LINKING → LINKED → ATTACHED → SCANNING →
LIVE`; the radar says `DISCOVERING` while the daemon returns `state=1`.

The app is a client, not a second daemon. It cannot draw over MLBB: an iOS app
cannot overlay another app outside a jailbreak-injected/tweak context. The
radar is in-app by design.

## Why a probe first

The whole design rests on `task_for_pid` succeeding for a root process on the
jailbroken device. That is a kernel policy question, not a coding question, and
it varies by jailbreak and iOS version. `memprobe` proves each stage
independently (process list → path → task port → regions → read → pattern scan)
so a failure is attributable instead of ambiguous.

Run `ios/memprobe` first. Do not debug the daemon until the probe prints
`kr=0 (SUCCESS)` and reads a Mach-O header.

## memprobe

```sh
cd ios/memprobe
./build.sh --sign
scp memprobe root@<device>:/var/jb/usr/bin/
ssh root@<device> 'chmod +x /var/jb/usr/bin/memprobe && /var/jb/usr/bin/memprobe --self --all'
ssh root@<device> '/var/jb/usr/bin/memprobe legends --find m_ShowPlayers'
```

Details, expected output, and the `task_for_pid` troubleshooting tree are in
[`memprobe/README.md`](memprobe/README.md). Short version:

- `--self` works but `--pid` fails → permissions/entitlements, not Mach code.
- `-1`/`KERN_FAILURE` on iOS 15+ usually means the platform task-port
  entitlement did not survive signing, or the jailbreak's taskgated/AMFI bypass
  is not active in the shell you used.

## mlespd

`mlespd` keeps the Android wire protocol byte-for-byte:

- `MlrdReq` / `MlrdResp` framing, `OP_PING`, `OP_ATTACH`, `OP_MODULE`,
  `OP_READ`, `OP_READ_BATCH`, `OP_REGIONS`, `OP_BYE`.
- `OP_ATTACH` re-resolves the name on every call, so a target relaunch
  recovers the same way it does on Android.
- `OP_READ_BATCH` returns the same `status[count] + data` layout.
- `OP_REGIONS` returns only readable regions, with the same `MLRD_PROT_*` bits.
- `OP_ESP_FRAME` currently answers `count=0, state=1` (still discovering).
  Task 3 (iOS `bm_*` discovery) fills it in. Clients already handle state=1.

Platform mapping (`ios/daemon/mach_proc.c`):

| Android | iOS |
|---|---|
| `/proc` + `cmdline` | `sysctl(KERN_PROC_ALL)` + `proc_pidpath` |
| `open("/proc/<pid>/mem")` | `task_for_pid` |
| `pread64` / `process_vm_readv` | `vm_read_overwrite` |
| `/proc/<pid>/maps` | `vm_region_recurse_64` |
| maps path match for `OP_MODULE` | `TASK_DYLD_INFO` image list + `LC_SEGMENT_64`, fallback `proc_regionfilename` |

`OP_MODULE` returns the image span (`lowest segment .. highest end`), which is
the same base+size contract the Android daemon returns, so `base + offset`
arithmetic carries over unchanged.

### Build + deploy

```sh
cd ios/daemon
./build.sh --sign
scp mlespd root@<device>:/var/jb/usr/bin/
ssh root@<device> 'chmod +x /var/jb/usr/bin/mlespd'
```

Run it in the foreground first:

```sh
ssh root@<device> '/var/jb/usr/bin/mlespd --name MobileLegends -v'
```

Expected:

```
mlespd: attached pid=1234 name=MobileLegends task=0x...
mlespd: v1 uid=0 listening on unix:/tmp/mlesp.sock tcp:127.0.0.1:28960
```

Keep it running under launchd once attach works:

```sh
scp com.mlesp.daemon.plist root@<device>:/var/jb/Library/LaunchDaemons/
ssh root@<device> 'chmod 644 /var/jb/Library/LaunchDaemons/com.mlesp.daemon.plist'
ssh root@<device> 'launchctl bootstrap system /var/jb/Library/LaunchDaemons/com.mlesp.daemon.plist'
ssh root@<device> 'launchctl print system/com.mlesp.daemon | head -30'
```

Logs: `/var/jb/var/log/mlespd.log`.

### Transports

- **TCP `127.0.0.1:28960`** — default, and the one a sandboxed iOS app can use
  without jailbreak path access. Same port the Windows client uses over
  `adb forward`, so `client/DaemonMemory.cpp` would work unmodified if it were
  portable.
- **unix `/tmp/mlesp.sock`** — for root CLI clients. Optional; disable with
  `--sock none`.

Both listeners are on by default. `--no-tcp` leaves only the unix socket,
`--tcp 0` does the same.

### Smoke test from macOS

With the daemon running and port forwarded over SSH:

```sh
ssh -L 28960:127.0.0.1:28960 root@<device> -N
```

then point the existing client/launcher at `127.0.0.1:28960`. A quick framing
check without the full client:

```sh
python3 - <<'PY'
import socket, struct
s = socket.create_connection(("127.0.0.1", 28960))
s.sendall(struct.pack("<IHHQQI", 0x44524C4D, 0, 0, 0, 0, 0))  # OP_PING
r = s.recv(28)
print(struct.unpack("<IHHQQI", r))
PY
```

Expect `status=0` and `a=1` (protocol version).

### Troubleshooting

- `OP_ATTACH` returns `ST_NOPROC` and the log says `task_for_pid failed` —
  same entitlements/jailbreak problem as `memprobe`, not a protocol bug.
- `OP_MODULE` returns `ST_NOMODULE` — the name did not match a dyld image.
  Use `memprobe --list` to confirm the exact executable name; iOS MLBB is
  normally `MobileLegends`.
- Attach succeeds but reads fail — the address is unmapped or the region is not
  readable. `OP_REGIONS` gives the readable set.
- `mlespd` exits immediately under launchd — check the log; usually the
  `--sock` directory does not exist (use `/tmp/mlesp.sock`) or `ldid`
  entitlements were not applied.

## CI

- `.github/workflows/ios-memprobe.yml` — probe only
- `.github/workflows/ios-daemon.yml` — daemon only
- `.github/workflows/ios-release.yml` — daemon + probe + app, Sileo feeds, Pages

All run on `macos-15`, build with the iPhoneOS SDK, sign with `ldid`, and
upload artifacts. `ios-release` is the one-click path: it packages both feeds
and deploys them to GitHub Pages when Pages is set to **GitHub Actions**.
