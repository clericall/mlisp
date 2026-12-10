# MLESP Sileo repository

One package installs the radar app, the daemon, the probe, and a launchd job.
Published from this repository's GitHub Pages root:

- rootless feed: `https://clericall.github.io/mlisp/rootless/`
- rootful feed: `https://clericall.github.io/mlisp/rootful/`
- landing page: `https://clericall.github.io/mlisp/`

Sileo → Sources → **+** → paste one URL → install **MLESP**.

## What gets installed

| path | rootless | rootful |
|---|---|---|
| app | `/var/jb/Applications/MLESP.app` | `/Applications/MLESP.app` |
| daemon | `/var/jb/usr/bin/mlespd` | `/usr/bin/mlespd` |
| probe | `/var/jb/usr/bin/memprobe` | `/usr/bin/memprobe` |
| launchd | `/var/jb/Library/LaunchDaemons/com.mlesp.daemon.plist` | `/Library/LaunchDaemons/com.mlesp.daemon.plist` |
| log | `/var/jb/var/log/mlespd.log` | `/var/log/mlespd.log` |

The post-install script bootstraps `com.mlesp.daemon` (with a `launchctl load`
fallback for older jailbreaks) and runs `uicache -a`. The daemon has `RunAtLoad`
and `KeepAlive`, so it is already listening on `127.0.0.1:28960` when the app is
first opened.

## Build locally

`build_repo.py` needs no `dpkg`. It writes the ar archives, control/data tars,
`Packages`, `Packages.gz` and `Release` itself, so it also runs on Windows.

```sh
python sileo/make_assets.py            # only when changing the icon
python sileo/build_repo.py \
    --daemon dist/ios-bundle/mlespd \
    --probe  dist/ios-bundle/memprobe \
    --app    dist/ios-bundle/MLESP.app \
    --out    dist/sileo \
    --version 0.2.0
python sileo/verify_repo.py --dir dist/sileo --version 0.2.0
```

In CI the binaries come from `.github/workflows/ios-release.yml`: macOS builds
and signs all three arm64 Mach-O files, Ubuntu packages and verifies the feed,
then `actions/deploy-pages` publishes `dist/sileo` to Pages.

## Publishing

The workflow assumes GitHub Pages is enabled with **Source: GitHub Actions**.
If the deploy job says Pages is not enabled:

```sh
curl -X POST \
  -H "Authorization: Bearer $GITHUB_TOKEN" \
  -H "Accept: application/vnd.github+json" \
  https://api.github.com/repos/clericall/mlisp/pages \
  -d '{"build_type":"workflow"}'
```

Then run **ios-release** from the Actions tab (or push a change under `sileo/`).

## Versioning

Bump `MLESP_VERSION` in the workflow, the app `Info.plist`, and use the same
value for `--version`. Sileo compares `Version`; installing over an existing
copy requires a strictly higher version (or a remove first).

The feed is unsigned. Sileo will show its normal unverified-source warning;
packages are still hash-checked by `verify_repo.py` and `dpkg-deb` in CI. A
signed `Release.gpg` would require keeping a private key in CI, which this
repository deliberately does not do.

## App contract

The app auto-connects on launch and on foreground:

1. `OP_PING` on `127.0.0.1:28960`.
2. `OP_ATTACH` with `MobileLegends` (retries every 2 s while MLBB is closed).
3. `OP_ESP_FRAME` at 10 Hz.

It renders the same `MlrdEspEntry` payload the PC client reads. Status means:

| pill | meaning |
|---|---|
| `OFFLINE` | daemon socket refused; launchd job not running or port busy |
| `LINKING` | TCP connect in progress |
| `LINKED` | daemon answered, target not attached (MLBB closed or task port refused) |
| `ATTACHED` | task port open, frame has no entities |
| `SCANNING` | daemon returned `state=1`; offset discovery is still running |
| `LIVE` | frame contains entities |

**The radar stays empty until the iOS offset discovery lands.** `mlespd` still
answers `OP_ESP_FRAME` with `count=0, state=1`; the app shows `DISCOVERING` and
draws no contacts. That is the current honest state of the port, not a bug in
the package.
