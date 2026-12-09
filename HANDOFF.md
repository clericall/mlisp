# MLESP — Project Handoff

Handoff doc for continuing this project in a new chat/session. Read this first.

---

## 1. What this is

**MLESP** is an external memory-read ESP/radar for **Mobile Legends: Bang Bang (MLBB)** running in a
rooted Android emulator. It is **not** an injected/patch cheat — it only *reads* the game's memory
from a separate root process and draws a PC overlay. That read-only design is why it has survived
where in-process internals got banned instantly.

Pipeline:

```
[Android: root daemon reads /proc/<gamepid>/mem]
        |  abstract unix socket  (no device TCP port)
        |  adb forward tcp:28960 -> localabstract:com.android.media.codec2
        v
[Windows: MLESP.exe] -> transparent overlay (boxes/lines/HP) + "MLESP Radar" window
```

**Confirmed working**: 15+ matches on a burner account with no ban. Root + emulator alone were
fine for months, so the ban risk is behavior + internals, not root.

---

## 2. Environment

- OS: Windows, PowerShell 5.1 shell. Project root: `C:\Users\kolaimn\Desktop\MLESP`.
- Emulator: LDPlayer (adb serial `emulator-5554`). Android 14, x86_64, rooted with built-in
  setuid `su` (`/system/xbin/su`) — **no Magisk**, so no DenyList.
- Game: `com.mobile.legends`, Unity/il2cpp. Relevant child process: `com.mobile.legends:UnityKillsMe`
  (this is the one to attach to). Key module: `liblogic.so`.
- adb: `C:\Users\kolaimn\Desktop\MLESP\platform-tools\adb.exe`.
- **Gotcha**: sometimes two aliases show (`127.0.0.1:5555` and `emulator-5554`). Always run
  `adb disconnect 127.0.0.1:5555` first.
- NDK: `daemon\android-ndk-r29-windows`. VS: `C:\Program Files\Microsoft Visual Studio\18\Community`.

---

## 3. Directory / key files

- `shared\Protocol.h` — wire protocol shared by daemon + client. Socket name, port, opcodes,
  `MlrdEspEntry` (pack(1), **68 bytes**).
- `daemon\mlrd.c` — the Android daemon (all discovery + frame collection).
- `daemon\build_ndk.bat` — builds `daemon\mlrd.exe` (a static Android ELF despite `.exe`).
  Usage: `build_ndk.bat` (x86_64, default) or `build_ndk.bat arm64`.
- `client\` — Win32 C++ client.
  - `Main.cpp` — arg parsing, boot test, overlay loop, hotkeys, heartbeat.
  - `DaemonMemory.*` — TCP transport to the forward.
  - `EspStream.*` — fetches a frame (`OP_ESP_FRAME`), maps `MlrdEspEntry` -> `Entity`.
  - `Overlay.*` — full-screen layered click-through ESP (boxes/lines/HP).
  - `RadarWindow.*` — standalone radar window (minimap + dots + hero icons).
  - `Menu.*` — custom MLBB-styled control panel (toggles).
  - `Discovery.*`, `AdbShellMemory.*`, `Il2Cpp.*`, `WorldToScreen.*`, `Proc.*` — older/aux paths.
- `build_client.bat` — MSBuild rebuild of the client -> `x64\Release\MLESP.exe`.
- `run_overlay.bat` -> `launch_overlay.ps1` — deploy/verify/launch (see §6).
- `unload.bat` — stop daemon, delete on-device artifacts, kill client.
- `test_frame.ps1` — raw protocol probe (attach + one frame). Good for debugging.
- `run_capture.ps1` — launches the client for 30 s and captures stdout to `_client_out.txt`.
- `minimap.jpg` — radar background (225x225).
- `icons\` — `<heroId>.png` head icons used by the radar.
- `game_assets\`, `icons_out\` — raw extracted MLBB bundles / PNGs (icon pipeline, §8).

---

## 4. Build

```bat
:: daemon (x86_64 emulator)
C:\Users\kolaimn\Desktop\MLESP\daemon\build_ndk.bat

:: daemon (arm64 physical phone)
C:\Users\kolaimn\Desktop\MLESP\daemon\build_ndk.bat arm64

:: client
C:\Users\kolaimn\Desktop\MLESP\build_client.bat
copy /y x64\Release\MLESP.exe MLESP.exe
```

The build script always writes `daemon\mlrd.exe`, so rebuild for the correct arch before switching
between emulator and phone.

---

## 5. Run

```bat
run_overlay.bat --radar 260 --stream
```

`launch_overlay.ps1`:
1. connects adb (disconnects `127.0.0.1:5555`),
2. **reuses** the daemon if `.mdservice` is already running, else pushes + starts it,
3. sets `adb forward tcp:28960 localabstract:com.android.media.codec2`,
4. polls `OP_ESP_FRAME` until entities exist (prints progress dots), then launches the client.

When done: `unload.bat`.

Useful flags: `--radar <px>`, `--stream` (titled topmost window for Discord/OBS capture),
`--swap --mirrorx --mirrorz`, `--maprot <deg>`, `--mapmin/--mapmax`, `--radarx/--radary`.
In-overlay hotkeys: `X` swap, `C` mirror-h, `V` mirror-v, `Z`/`B` rotate ±5°, `[`/`]` zoom, `R` reset.

`--stream` makes the radar a normal **titled, always-on-top** window named `MLESP Radar`; share that
window in Discord to stream only the radar.

---

## 6. Device-side stealth (current state)

- Binary pushed as **`/data/local/tmp/.mdservice`** (generic process name `.mdservice`).
- Listens on **abstract unix socket** `@com.android.media.codec2` — **no device TCP port**.
- **No log file** in normal use: server mode does `freopen("/dev/null","w",stderr)` unless `--v`.
- `unload.bat` removes the binary + caches.
- One-shot debug commands (`--bm`, `--find`, `--read`, ...) still print normally.
- For verbose debug: set `MLESP_VERBOSE=1` before launch -> `/data/local/tmp/.mdservice.log`.

Still inherently visible: root, emulator, the running `.mdservice`, and the memory reads.
The biggest *operational* leak is the PC-side window title "MLESP Radar" in recordings/streams.

---

## 7. Daemon internals (daemon/mlrd.c)

- `main()` defaults to the abstract socket; `--tcp <port>` forces TCP. `--v` = verbose.
- Server is **single-connection** (one client at a time) and runs a background discovery thread.
- Discovery (MLBB/Unity il2cpp):
  - `esp_resolve_layout()` / `esp_discover()` — find `BattleManager` instance + `ShowEntity` lists
    by scanning for il2cpp name strings (`m_ShowPlayers`, `_logicFighter`, etc.), then resolve
    per-entity offsets (`camp`, `hp`, `hpMax`, `acId`, `id=m_ID`).
  - Layout is cached to `/data/local/tmp/mlesp_layout2.txt` **keyed by pid** (includes the hero-id
    offset `id=0x194`). Cache makes a daemon restart fast *if the game pid is unchanged*.
  - Cold discovery (new game process) is **slow — several minutes** of full-memory passes. This is
    the #1 UX complaint; the launcher now shows progress instead of looking dead.
- `esp_collect()` builds `MlrdEspEntry[]`; only reads cached state (never scans).
- Camera: `cam_solve()` finds projection/view matrices; result cached. Needed for on-screen ESP;
  the radar only needs world positions.
- `g_espIdOff` (hero id) is read from `ShowEntity+0x194`; used for radar hero icons.

Protocol ops (`shared/Protocol.h`): `OP_ATTACH=1, OP_MODULE=2, OP_READ=3, OP_READ_BATCH=4,
OP_REGIONS=5, OP_BYE=6, OP_ESP_FRAME=7, OP_CAM=8`. `MlrdEspEntry` = 68 bytes (pack(1)).

---

## 8. Hero icons pipeline (done)

- Extracted from `Atlas_Hero_Head.unity3d` (individual 128x128 `HeroHead###` textures) in the
  game's `dragon2017/assets/UI/android/` folder using Python + UnityPy.
- Built `icons\<heroId>.png` (143 files; `###` -> numeric id). Client loads `icons\<id>.png`.
- Scripts used: `extract_heads.py`, `build_icons.py` (raw material in `game_assets\`, `icons_out\`).
- Radar draws them as **round 14 px (16 px self)** clipped avatars with a ring.

---

## 9. Current client features

- Transparent full-screen ESP: boxes, HP bars, tracer lines, self marker.
- Standalone radar window: minimap + team-colored dots + round hero icons.
- Dead-hero filter: entities with `hpMax>0 && hp==0` are hidden on the radar and return on respawn
  (`RadarWindow.cpp`). **Not yet applied to on-screen ESP boxes.**
- Custom MLBB-styled menu (`Menu.cpp`) with pill toggles: Boxes / Lines / HP bars / Radar.
- `--stream` mode: titled, always-on-top `MLESP Radar` window for capture; double-buffered (no flicker).

---

## 10. Known issues / gotchas

- **Slow cold discovery** (minutes) whenever the game process pid changes. Reuse the daemon
  (don't restart it) to stay on the fast cached path. Big possible win: restrict memory scans to
  anonymous writable regions only.
- Daemon serves **one client**; multiple `MLESP.exe` instances hang. `launch_overlay.ps1` kills stale ones.
- Offsets are build-specific; a **game update can break discovery** (name-scan usually adapts).
- No Magisk on this emulator (so no DenyList); hiding root isn't currently possible here.
- `client_out.txt` / `_ro.txt` are throwaway capture artifacts.

---

## 11. Open items / next steps

1. **PUBG Mobile (com.tencent.ig)** — different engine (Unreal Engine 4). Recon done:
   `libUE4.so`, anti-cheat `libanogs/libanort/libtgpa/libgamemaster`; **memory reads work**
   (found `PlayerCharacter` strings). Plan: engine switch in daemon -> find `GObjects`/`GNames` ->
   walk `UWorld -> Actors` -> position from `RootComponent->RelativeLocation` (UE4 Z is up) ->
   team/camera. Radar first, then boxes. High ban risk; offsets change every update. **Not started.**
2. Apply the dead-hero filter to on-screen ESP boxes/lines too.
3. Strip embedded `mlrd`/`esp`/window-class strings from the binary.
4. Optional radar calibration helper (2-point) for pixel-accurate dot placement.
5. Reduce cold-discovery cost (anon-rw-only scans).
6. Rename PC window titles/banner to remove the "MLESP" giveaway.

---

## 12. Quick verification commands

```powershell
# raw frame probe (stride is 68 bytes)
powershell -NoProfile -ExecutionPolicy Bypass -File test_frame.ps1

# daemon log (only if started with MLESP_VERBOSE=1)
adb shell "su -c 'cat /data/local/tmp/.mdservice.log'"

# confirm abstract socket + no TCP listener
adb shell "su -c 'cat /proc/net/unix | grep codec2'"
adb forward --list
```


