# MLESP offset discovery recipe

Everything needed to turn the working transport into a working ESP. The
class/field/method names below come from the working internal mod in
`Mobile-Legends-ESP-Mod-Menu-main\app\src\main\jni\Main.cpp` — they are proven
correct for MLBB, we just resolve them externally instead of via hooks.

## The data chain (what the ESP actually reads)

```
BattleManager instance                      <- found once per match
  +off1  m_ShowPlayers   -> List<ShowEntity>
                          items @ +0x10 (object array)
                          size  @ +0x18 (int)
    [i] -> ShowEntity
      +off2  _logicFighter -> LogicFighter*
        +off3  position    -> Vector3 { float x, y, z; }
```

Struct layouts already known (IL2CPP object header = klass 0x0 + monitor 0x8):

| Struct | +0x00 | +0x08 | +0x10 | +0x18 | +0x1C | +0x20 |
|---|---|---|---|---|---|---|
| `List<T>` | klass | monitor | `_items` (array) | `_size` | `_version` | |
| `T[]` array | klass | monitor | `bounds` | `max_length` | | element data |

So externally: `list = read(bm + off1)`; `items = read(list + 0x10)`;
`count = read32(list + 0x18)`; `entity[i] = read(items + 0x20 + 8*i)`.

`Vector3` = 3 floats (12 bytes). MLBB ground plane is X/Z; Y is height.
World coordinates are small floats (map is roughly ~0..100 per axis).

## Step 1 — get the dump (one-time per game update)

Run `fetch_game_data.bat`. It pulls from the live process:

- `dump_input\liblogic.so` — MLBB's renamed il2cpp native library
  (NOTE: x86_64 ELF on LDPlayer, not ARM64)
- `dump_input\global-metadata.dat`

Then run Il2CppDumper (https://github.com/Perfare/Il2CppDumper):

- Executable: `liblogic.so`, Metadata: `global-metadata.dat`
- Produces `dump.cs` and `script.json` next to them.

## Step 2 — the four numbers to find in dump.cs

Search dump.cs for these classes and record:

| # | Search for | Record |
|---|---|---|
| 1 | `class BattleManager` (namespace empty) | field offset of `m_ShowPlayers`; any **static** field (singleton pattern); RVA of `Update()` |
| 2 | `class ShowEntity` | field offset of `_logicFighter` |
| 3 | `class LogicFighter` in namespace `Battle` | RVA of `get_Position()` — field offsets of any position-ish backing field |
| 4 | `class Camera` in `UnityEngine` | field offsets of `worldToCameraMatrix` / `projectionMatrix` (or dump `Screen.width/height` path) |

Il2CppDumper prints field offsets like `public List<ShowEntity> m_ShowPlayers; // 0x18`
and method RVAs in a comment on the method line.

`get_Position` trick if no backing field is obvious: disassemble the
`get_Position` RVA in the dumped `liblogic.so` (x86_64: look for
`mov rax, [rcx+imm32]` — that imm is the field offset; the internal
equivalent for ARM was `LDR imm12`).

## Step 3 — finding the BattleManager INSTANCE (the hard external part)

The internal mod captured it by hooking `BattleManager.Update()`. We cannot
hook, so use one of:

1. **Static field** (check dump.cs first): if BattleManager has a static
   `m_instance` / `Instance` / `s_instance` field, Il2CppDumper gives its RVA
   inside liblogic.so → `instance = read(liblogicBase + RVA)`. Cleanest.
2. **Klass-pointer scan**: scan all readable regions for 8-byte values equal
   to the BattleManager *class* pointer (class pointer values are in the
   dump's `script.json` / or resolvable via metadata), then validate each
   candidate: `bm + off1` must be a readable pointer whose `+0x18` count is
   0..12 (5 heroes per side + minions). The validation makes it robust.
3. Known-position anchor via `m_ShowPlayers` count changing between lobby
   and match.

Client already has `Regions()` + `ReadRaw()` — enough to implement the scan.

## Step 4 — projection (world -> screen)

Two options, build the radar first:

**A. Radar / minimap (recommended first — no camera needed):**
Draw a fixed 2D map on the PC overlay and plot each hero at
`(x, z)` normalized by known map bounds (calibrate once: walk a hero corner
to corner in practice mode and record min/max x/z). Entities visible through
fog on a minimap-style overlay. This ships the first visible ESP with zero
camera work.

**B. On-screen boxes (needs camera):**
Find the main Camera instance (klass-scan or a static in `UnityEngine.Camera`;
MLBB typically has one active battle camera). Read
`worldToCameraMatrix` (4x4 float) and `projectionMatrix` (4x4 float) at the
offsets from dump.cs, then use the existing `WorldToScreen.h`:
`vp = projection * worldToCamera` (column-major — mind Unity's layout),
`screen.x = (ndc.x*0.5+0.5)*width`, `screen.y = (1-(ndc.y*0.5+0.5))*height`.
Validate against a visible minion: project it, check it lands on screen where
it appears.

## Step 5 — read loop

Per frame (60 fps target): one OP_READ_BATCH containing
- all `items[]` slots (up to 32)
- each entity's `_logicFighter` pointer
- each fighter's position (+ team field for colors, e.g. grep dump.cs for
  `m_campType` / `teamId` / `m_TeamId` on ShowEntity or LogicFighter)

One round trip, ~1 KB — the transport already supports this
(`IMemory::ReadBatch`, daemon `do_batch` with process_vm_readv).

## Safety notes carried over

- PID, module base, and instance address all change per launch — resolve
  dynamically, never hard-code.
- Match not running → `m_ShowPlayers` count is 0 or list pointer invalid;
  always validate before walking.
- Test in Practice vs AI first; see the behavioral-detection notes in the
  original planning txt (usage discipline is the real risk, not the reads).
