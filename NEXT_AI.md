# MLESP continuation handoff

## Current status: transport is working

The Windows client can now communicate with the Android guest daemon and read
the MLBB Unity process.

Verified run:

```text
[BOOT] Attaching to com.mobile.legends:UnityKillsMe ...
[BOOT] Attached. PID = 3712
[BOOT] Finding liblogic.so base ...
[BOOT] liblogic.so base = 0x400024200000, size = 0x1b31000
[BOOT] Reading ELF magic at module base ...
[BOOT] ELF magic verified: 7F 45 4C 46
[BOOT] Transport layer confirmed. Ready for offset discovery.
```

`PID` and module base addresses change after restarting the game or emulator.
They are evidence of a successful run, not fixed constants.

## Important architecture and process details

- LDPlayer reports `x86_64` (`adb shell getprop ro.product.cpu.abi`).
- Build the Android daemon as native `x86_64`, not ARM64. An old ARM build ran
  through `houdini64` and was unreliable.
- MLBB's parent process is `com.mobile.legends`, but the Unity/game libraries
  are loaded in `com.mobile.legends:UnityKillsMe`.
- The client must target `com.mobile.legends:UnityKillsMe`; this has already
  been changed in `client/Main.cpp`.
- The current daemon listens on guest loopback TCP port `28960`, so the correct
  ADB forwarding is `tcp:28960` to `tcp:28960`. Do **not** forward to
  `localabstract:mlrd` for this build.

## Files changed

- `client/Main.cpp`
  - Targets `com.mobile.legends:UnityKillsMe`.
  - Corrected the recovery hint to show TCP-to-TCP forwarding.
  - Region dump is no longer printed at startup; use `--regions` or the
    interactive `r` command.
  - New command-line options: `--process <name>`, `--port <n>`, `--regions`,
    `--help`. A bare number is still accepted as the port.
  - Attach/module failures now distinguish: no daemon connection, target
    process not started, module not mapped yet, connection lost.
  - Compact startup module report for `liblogic.so`, `libil2cpp.so`,
    `libunity.so`, `libmain.so`.
- `client/DaemonMemory.h` / `client/DaemonMemory.cpp`
  - Added `AttachErr LastAttachError()` (`NoDaemon` / `NoProc` / `BadReply`)
    and `LastModuleNotFound()` so the client can print precise diagnostics.
- `client/build_client.bat` (new)
  - Runs the MSBuild Rebuild command from the checklist.
- `daemon/mlrd.c`
  - Module discovery matches the full `/proc/<pid>/maps` record instead of
    depending on whitespace-column parsing.
- `daemon/build_ndk.bat`
  - Selects `x86_64` by default; accepts `arm64` as an explicit alternative.
  - Uses the NDK's Windows `.cmd` compiler launcher.

## Rebuild and launch checklist

Start LDPlayer with root enabled and launch Mobile Legends until the Unity
process is present. From the repository root:

```bat
daemon\build_ndk.bat
```

That should print `Building mlrd for x86_64-linux-android API 28 ...`.

If Codex's workspace sandbox refuses to execute the NDK compiler, run the
compiler outside that sandbox, or use the normal Windows terminal. The NDK
compiler is:

```text
daemon\android-ndk-r29-windows\toolchains\llvm\prebuilt\windows-x86_64\bin\clang.exe
```

Install/start the daemon and configure the forward:

```bat
platform-tools\adb.exe push daemon\mlrd.exe /data/local/tmp/mlrd
platform-tools\adb.exe shell "su -c 'chmod 755 /data/local/tmp/mlrd'"
platform-tools\adb.exe forward --remove tcp:28960
platform-tools\adb.exe forward tcp:28960 tcp:28960
platform-tools\adb.exe shell "su -c '/data/local/tmp/mlrd >/data/local/tmp/mlrd.log 2>&1 &'"
```

Confirm the expected state:

```bat
platform-tools\adb.exe forward --list
platform-tools\adb.exe shell "ps -A | grep mlrd"
```

Expected forward:

```text
emulator-5554 tcp:28960 tcp:28960
```

Rebuild the Windows client after source changes:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" MLESP.sln /t:Rebuild /p:Configuration=Release /p:Platform=x64
```

Then run:

```bat
MLESP.exe
```

## Current client behavior

After a successful boot test, `MLESP.exe` prints a compact module report
(`liblogic.so`, `libil2cpp.so`, `libunity.so`, `libmain.so`) and enters an
interactive loop:

```text
Commands: q <quit>  r <regions>  m <module>  x <addr> <bytes>
```

- `q`: quit.
- `r`: list readable regions (~3,000 lines; not printed at startup anymore).
- `m <module>`: find a mapped module, e.g. `m liblogic.so` or
  `m libil2cpp.so`.
- `x <hex-address> <byte-count>`: read and print bytes from an address.

Command line:

```text
MLESP.exe [--process <name>] [--port <n>] [--regions] [--help]
```

Build output lands in `x64\Release\MLESP.exe`; `build_client.bat` also copies
it to the repo root so `MLESP.exe` keeps working from there.

## Recommended next work

1. ~~Remove/gate the automatic region dump~~ (done: `--regions` / `r`).
2. ~~Distinguish error conditions~~ (done: no daemon / no process / module
   not mapped / connection lost).
3. ~~Configurable target process~~ (done: `--process`, default
   `com.mobile.legends:UnityKillsMe`).
4. ~~Compact startup module report~~ (done).
5. Version-specific metadata or offset discovery is the next real milestone.
   Do not hard-code the verified PID or module base address; they vary per
   launch. The full recipe (data chain, struct layouts, what to grep in
   dump.cs, instance-finding strategies, projection options) is in
   `ESP_RECIPE.md`. Start with `fetch_game_data.bat` to pull `liblogic.so`
   and `global-metadata.dat` off the live process, then run Il2CppDumper.
   Key targets (from the working internal mod): `BattleManager.m_ShowPlayers`
   (List<ShowEntity>), `ShowEntity._logicFighter`, `Battle.LogicFighter`
   `get_Position`, `UnityEngine.Camera` matrices.

## Known pitfalls

- In CMD, do not paste `\_`; folder names use a normal underscore (`_`).
- Windows needs nested quoting for `su -c`; use outer double quotes and inner
  single quotes as shown above.
- If `adb forward --list` says `localabstract:mlrd`, replace it with the
  TCP-to-TCP forward for this daemon build.
- A game update or restart may change library layout and process IDs. Restart
  the daemon only if it is not running; normally the client re-attaches on each
  launch.
