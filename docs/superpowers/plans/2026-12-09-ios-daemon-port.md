# iOS Daemon Port Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add an iOS daemon that locates the Mobile Legends process, reads its memory via Mach APIs, and serves the existing 68-byte entity protocol, so a native iOS overlay/radar client can consume it.

**Architecture:** The Android daemon's `/proc/<pid>/mem` scan is replaced by jailbreak-capable Mach IPC: `task_for_pid(task_list_self(), pid, &info)` for the task port, `process_vm_readv` for reads, and Mach VM-region enumeration to walk mappings. The daemon serves the same protocol over a local socket that a new native iOS client consumes.

**Tech Stack:** C daemon against the iOS SDK, SwiftUI/UIKit client, Mach IPC, local unix/TCP socket.

**Spec:** Derived from the existing Android implementation — `daemon/mlrd.c` (scan + cache), `client/Protocol.h` (68-byte framing), `shared/` (auth/launch gate). The spec's protection model (no plaintext field names in shipped binary, server-gated offsets) carries over.

## Global Constraints

- iOS has **no `/proc`**; all process-memory access must go through Mach task APIs.
- Device is **jailbroken + root**, so `task_for_pid` and `process_vm_readv` are expected to be permitted — this must be proven, not assumed (Task 1).
- The iOS MLBB binary is a **different build** from the Android one, so the Android ARM64 offsets (and the LDPlayer shim workaround) almost certainly do **not** transfer. Fresh discovery on device is mandatory; the A1/A2 Android protection work does not cover iOS.
- The daemon must keep shipping **no field/class names** (obfuscated string table pattern applies again, with iOS literals).
- The Windows client cannot run on iOS; an iOS-native client is required regardless of daemon progress.

## Review Focus

1. `task_for_pid` failing (EPERM) without proper entitlements → Task 1 step verifies.
2. Region enumeration unreliable / version-specific → Task 1 spike.
3. Process discovery: name-based vs path-based false positives on iOS.
4. Protocol framing over the iOS socket (unix domain vs TCP) must match client.
5. Signing/sideload path for a free Apple ID on the jailbroken device.

---

### Task 1: Device memory-access feasibility spike

**Files:**
- Create: `ios/memprobe/main.c`
- Test: device run of the probe (no host test possible)

**Interfaces:**
- Consumes: `task_for_pid` task list; process list via `sysctl(KERN_PROCARGS...)`.
- Produces: readable-region list + successful sample read.

- [ ] **Step 1: Write the failing test**

```c
// ios/memprobe/main.c
// Find process whose name contains "obile"; task_for_pid; enumerate VM
// regions via mach_vm_region_recurse (or task_info); read first region bytes.
int main(void) { ... }
```

- [ ] **Step 2: Run test to verify it fails**

Run: build + sideload probe, execute on device over SSH.
Expected: fails / no output proving access works.

- [ ] **Step 3: Implement minimal probe**

Write the probe binary using Mach task APIs only.

- [ ] **Step 4: Run test to verify it passes**

Run: `ssh root@... /data/local/tmp/memprobe`.
Expected: prints readable regions count and a byte dump.

- [ ] **Step 5: Commit**

### Task 2: iOS daemon skeleton + socket server

**Files:**
- Create: `ios/daemon/main.c`

**Interfaces:**
- Consumes: Task 1 task port primitives.
- Produces: `mlesp_daemon_start(socket_path)` and `mlesp_daemon_read`.

- [ ] Write failing test: none host-side (device only) → verify socket accepts a client.
- [ ] Implement daemon: bind unix socket at `/tmp/mlesp.sock`, accept, read framing, forward via same field-scan functions.
- [ ] Commit

### Task 3: Field discovery on iOS

**Files:**
- Modify: new discovery path in `ios/daemon`.

- [ ] Step 1: Run full discovery on device, capture offsets into `mlesp_layout5`.
- [ ] Step 2: Wire cache write/read parity with Android (reuse LayoutCrypto with new tag/salt).
- [ ] Commit

### Task 4: Native iOS client

**Files:**
- Create: `ios/client/` (SwiftUI app).

**Interfaces:**
- Consumes: local socket stream from Task 2.
- Produces: radar + overlay rendering.

### Task 5: Build + sideload pipeline

**Files:**
- Create: `ios/build.sh`, `ios/signing.md`.

- [ ] Step 1: Cross-compile daemon + client for arm64 iOS via Xcode toolchain.
- [ ] Step 2: Sideload via AltStore/TrollStore or free dev signing on device.
- [ ] Commit

## Execution Handoff

"Plan complete and saved to `docs/superpowers/plans/2026-12-09-ios-daemon-port.md`. Please review the plan. Which execution approach would you prefer?

- **Subagent-driven** - ...
- **Native** - ...

For this plan I recommend Native, because the tasks are tightly coupled on the same device and the interfaces between Task 1 and Task 2 are small.

Does the plan capture what you want, and which approach should we use?"
