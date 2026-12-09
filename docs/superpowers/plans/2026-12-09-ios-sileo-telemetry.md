# iOS Sileo Telemetry Demo Implementation Plan

**Goal:** Install and run a synthetic telemetry daemon on a jailbroken iPhone X running iOS 16, using a package built by GitHub Actions.

**Architecture:** An ARM64 executable serves generated positions on the phone's loopback interface. A Windows smoke test reads those frames through SSH. GitHub Actions builds the executable and creates separate Sileo feeds for rootless and rootful installs.

**Tech Stack:** C, Xcode iPhoneOS SDK, Python, `dpkg-deb`, GitHub Actions, GitHub Pages.

**Spec:** [Scope](#scope) in this document.

## Scope

- Keep the deliverable in a standalone `ios-telemetry-demo/` folder. Publish only that folder, not anything from the existing Android daemon, launcher, or licensing configuration.
- Generate positions only. No access to other processes, no game integration, and no memory or address requests. The Windows launcher is unchanged; it currently expects to connect to a game.
- Run manually in the foreground from the iPhone shell as an ordinary user. Do not add a launch service or require root to run it.
- Build in the cloud. A public GitHub Pages feed is optional and needs the owner's approval and authenticated access to their repository.

## Review Focus

- A listener reachable over Wi-Fi rather than only over loopback would expose the service unnecessarily.
- A frame must identify itself as a fixture, and positions should change between frames.
- Stopping the process must close existing connections; a newly started process must accept a fresh connection.
- The `.deb` architecture and the installed path must match the phone's jailbreak scheme.
- The Sileo index must refer to the package actually published; testing the binary alone is not enough.

## Task 1: Build and test the demo daemon

**Files:** `ios-telemetry-demo/src/radar-fixture.c`, `ios-telemetry-demo/tests/smoke.py`.

**Interface:** `radar-fixture` listens on `127.0.0.1:28961` and sends newline-delimited JSON. Each frame has `version: 1`, `source: "fixture"`, a numeric `seq`, and `points` containing one synthetic point with numeric `id`, `x`, and `y`. The stream accepts no commands.

- [ ] Write a smoke test that reads two complete lines and checks the schema, `seq` increasing by one, and the point moving. Check that the process listens only on loopback. Stop and restart it, then check that the old connection closes and a new connection gets a frame.
- [ ] Run the test before building the daemon. It should fail to connect.
- [ ] Implement the fixture stream with a fixed tick rate and handle client disconnect without exiting the listener.
- [ ] Build and run the source on the CI host and run the smoke test. On a macOS runner, cross-compile it using the iPhoneOS SDK for `arm64-apple-ios16.0`. Verify the resulting Mach-O has an ARM64 slice and targets iOS, not the simulator.

## Task 2: Build packages and publish the feed

**Files:** `ios-telemetry-demo/scripts/package.sh`, `ios-telemetry-demo/.github/workflows/build.yml`, `ios-telemetry-demo/README.md`.

**Interface:** `scripts/package.sh <iphone-binary> <output-directory>` creates flat feeds in `<output-directory>/rootless/` and `<output-directory>/rootful/`. The package ID is `com.telemetrydemo.radar-fixture` in both feeds.

- [ ] Add a packaging check. Require `dpkg-deb -f ... Architecture` to report `iphoneos-arm64` for rootless and `iphoneos-arm` for rootful. Require the executable at `/var/jb/usr/bin/radar-fixture` and `/usr/bin/radar-fixture`, respectively. Verify that each `Packages.gz` references the local `.deb` and its SHA-256 matches.
- [ ] Run the check against an empty output directory and confirm it fails for missing packages.
- [ ] Generate the two `.deb` files, `Packages`, `Packages.gz`, and `Release` metadata. Do not add post-install scripts or alter device trust settings.
- [ ] Make the GitHub workflow cross-compile on macOS, package and check on Linux, and attach build outputs. A separate deploy job publishes the feed from the default branch once Pages is approved and enabled.
- [ ] On the phone, run `dpkg --print-architecture`. For `iphoneos-arm64`, add `https://OWNER.github.io/REPO/rootless/` in **Sileo → Sources → +**; for `iphoneos-arm`, use `/rootful/`. Verify that Sileo finds and installs **Radar Fixture**, then start it from the shell and run the Windows smoke reader over an SSH tunnel with the game closed.
