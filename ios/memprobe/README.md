# memprobe

Feasibility probe for the iOS port. It proves, on the actual device, that we
can enumerate processes, resolve a pid to a name/path, get a task port, walk VM
regions, read memory, and scan for a byte string. Those are the exact
primitives `mlespd` needs.

If `task_for_pid` fails, stop: the daemon cannot work on that jailbreak until
the entitlement/signing problem is fixed. That is why this exists as a separate
binary.

## Build

macOS + Xcode:

```sh
cd ios/memprobe
./build.sh                 # arm64, unsigned
./build.sh --sign          # arm64 + ldid with memprobe.entitlements
MIN_IOS=15.0 ./build.sh    # override deployment target
```

No Mac: the `ios-memprobe` GitHub Actions workflow builds and uploads the
artifact on a `macos-14` runner.

## Deploy (rootless, jail at `/var/jb`)

```sh
scp memprobe root@<device>:/var/jb/usr/bin/memprobe
ssh root@<device> 'chmod +x /var/jb/usr/bin/memprobe'
```

Rootful: use `/usr/bin/memprobe`.

Unsigned build → sign on device:

```sh
scp memprobe.entitlements root@<device>:/var/jb/usr/bin/
ssh root@<device> 'ldid -S/var/jb/usr/bin/memprobe.entitlements /var/jb/usr/bin/memprobe'
```

## Run

```sh
# processes visible at all?
/var/jb/usr/bin/memprobe --list

# Mach code without task_for_pid
/var/jb/usr/bin/memprobe --self --all

# attach by name substring
/var/jb/usr/bin/memprobe legends

# explicit pid
/var/jb/usr/bin/memprobe --pid 1234

# the discovery primitive
/var/jb/usr/bin/memprobe legends --find m_ShowPlayers --max 2048

# hexdump an address found above
/var/jb/usr/bin/memprobe legends --read 0x10a3c0000 64
```

Exit codes: `0` ok, `2` cannot enumerate processes, `3` no process matched,
`4` `task_for_pid` failed, `5` no VM regions, `6` nothing could be read.

## Healthy run

```
[find] pid=1234 comm=MobileLegends path=/var/containers/Bundle/Application/.../MobileLegends
[task_for_pid] pid=1234 -> kr=0 (SUCCESS)
[regions] count=812 mapped=2048 MB readable=1536 MB first_read=0x102a00000 first_exec=0x102a00000
[read] 0x102a00000: cf fa ed fe ...  (Mach-O 64 (arm64))
[find] "m_ShowPlayers" (cap 2048 MB)
  hit 0x10b2f4c10  (region 0x10b200000 + 0xf4c10)
[find] 1 hit(s), scanned 1536 MB
```

`cf fa ed fe` is the arm64 Mach-O magic; it confirms the read is real.

## `task_for_pid` failures

```
[task_for_pid] pid=1234 -> kr=5 (FAILURE)
```

`KERN_FAILURE` (5), `KERN_NO_ACCESS`, or EPERM means the kernel refused the
task port. In order:

- **Not root.** `id -u` must print `0`; re-run over `ssh root@...`.
- **Entitlements not applied.** `ldid -e /var/jb/usr/bin/memprobe` must show
  `platform-application` and `com.apple.system-task-ports`. Re-sign if not.
- **Jailbreak bypass not active.** On Dopamine/palera1n confirm the bootstrap
  is running (`/var/jb/usr/bin/launchctl print system | head`). Try a shell
  spawned from the jailbreak context rather than a sandboxed app's shell.
- **iOS 15+ hardened target.** The entitlements file asks for the platform
  task-port grant. If it still fails, move the probe to a launchd daemon under
  `/var/jb/Library/LaunchDaemons/` instead of running it from SSH.
- **Kernel refuses regardless.** Then the target cannot be attached to on that
  build, and the port is not viable as designed. Do not paper over this.

`--self` isolates the two cases:

```sh
/var/jb/usr/bin/memprobe --self --all
```

If `--self` works and `--pid` does not, the Mach implementation is fine and the
problem is permissions.
