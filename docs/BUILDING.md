# Building DroneHub GCS

This repository is an overlay. `bootstrap.sh` clones QGroundControl `v5.1.5` into `qgroundcontrol/` (git-ignored), links
`custom/` and the translation into it, applies the patches and fetches the Georgian font.

## You need

- Qt **6.11.1** with the modules listed in `qgroundcontrol/.github/build-config.json`
- CMake 3.25 or later, Ninja, Python 3.10 or later
- GStreamer 1.28.4 for video (optional: add `-DQGC_ENABLE_GST_VIDEOSTREAMING=OFF` to build without it)

Keep the clone out of folders that iCloud, OneDrive or Dropbox synchronize.

## Build

```bash
git clone https://github.com/demna63/DroneHub-GCS.git
cd DroneHub-GCS
./bootstrap.sh

# macOS (Apple silicon)
cmake -S qgroundcontrol -B qgroundcontrol/build -G Ninja \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.11.1/macos" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_BUILD_TYPE=Release
cmake --build qgroundcontrol/build
open qgroundcontrol/build/Release/DroneHubGCS.app
```

On Linux use `-DCMAKE_PREFIX_PATH="$HOME/Qt/6.11.1/gcc_64"` and leave out the architecture; the app is
`qgroundcontrol/build/Release/DroneHubGCS`. For Windows and Android the workflows are the reference:
`.github/workflows/build.yml` and `android.yml`.

- `.venv ... has no pip` at configure: `qgroundcontrol/.venv/bin/python -m ensurepip --upgrade`, then configure again.
- `CONFLICT <name>.patch` at configure: `git -C qgroundcontrol checkout -- src`, then configure again.

## Where things are

| Path | What |
|---|---|
| `custom/src/` | C++: the plugin, defaults, battery watch, plan checks, CoT/JSON output, Claude connection |
| `custom/res/Custom/` | QML that replaces or adds views, and the theme |
| `custom/patches/` | Small changes to QGroundControl, applied at configure |
| `custom/test/` | Unit tests that need only Qt |
| `translations/` | Georgian |
| `tools/` | Checks, translation and simulator scripts ([list](../tools/README.md)) |

## Checks and tests

These run on every pull request:

```bash
python3 tools/check-hud-tokens.py
python3 tools/check-translation-stats.py
python3 tools/check-ka-terminology.py
python3 tools/check-mavlink-actions.py
bash tools/check-conflict-copies.sh
bash tools/check-patches.sh        # patches on a clean QGroundControl
```

To try the app without a drone: `./tools/start-sitl-session.sh` (PX4), or `--simulator` for a small MAVLink simulator.
Set `PX4_DIR` to your PX4-Autopilot folder.
