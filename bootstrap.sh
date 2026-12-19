#!/usr/bin/env bash
# DroneHub GCS — bootstrap.
# Clones QGroundControl, wires this repo's custom/ + translations into it.
# idempotent: ხელახლა გაშვება უსაფრთხოა.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
QGC_DIR="$ROOT/qgroundcontrol"
QGC_TAG="${QGC_TAG:-v5.1.5}"   # pin; override: QGC_TAG=master ./bootstrap.sh

echo "==> DroneHub GCS bootstrap"
echo "    root: $ROOT"
echo "    QGC tag: $QGC_TAG"

# 1. QGC წყაროები (recursive submodules)
if [ ! -d "$QGC_DIR/.git" ]; then
  echo "==> cloning QGroundControl ($QGC_TAG)..."
  git clone --recursive --branch "$QGC_TAG" \
    https://github.com/mavlink/qgroundcontrol.git "$QGC_DIR"
else
  echo "==> QGC already present, syncing submodules..."
  git -C "$QGC_DIR" submodule update --init --recursive
fi

# 2. upstream remote (merge-ისთვის)
if ! git -C "$QGC_DIR" remote | grep -q '^upstream$'; then
  git -C "$QGC_DIR" remote add upstream https://github.com/mavlink/qgroundcontrol.git
fi

# 3. ჩვენი custom/ ჩასმა QGC-ში (symlink — ერთი წყარო)
echo "==> linking custom/ and translations into QGC..."
rm -rf "$QGC_DIR/custom"
ln -s "$ROOT/custom" "$QGC_DIR/custom"
ln -sf "$ROOT/translations/qgc_ka.ts" "$QGC_DIR/translations/qgc_ka.ts"
# cmake cache / older wiring may reference qgc_source_ka.ts — same canonical file
ln -sf "$ROOT/translations/qgc_ka.ts" "$QGC_DIR/translations/qgc_source_ka.ts"
ln -sf "$ROOT/translations/qgc_json_ka.ts" "$QGC_DIR/translations/qgc_json_ka.ts"

# QML overrides: NOT symlinked here. custom/CMakeLists.txt syncs every DRONEHUB_*_SRC/_DST
# pair into the QGC 5.1 source tree at configure time (FlyView → src/FlyView, toolbar →
# src/Toolbar, ...). The old 5.0 symlinks (src/FlightDisplay, src/QmlControls/FlyViewToolBar)
# pointed at directories that no longer exist and aborted this script under `set -e`.

# 3a. custom/patches (configure re-runs this; it is idempotent and fails on a conflicting tree)
"$ROOT/tools/apply-qgc-patches.sh" "$QGC_DIR"

# 3b. Copy custom application icon into deploy folders
if [ -f "$ROOT/custom/res/icons/macx.icns" ]; then
  cp "$ROOT/custom/res/icons/macx.icns" "$QGC_DIR/deploy/macos/macx.icns"
fi

# 4. Georgian font (gitignored — fetch if missing)
if [ ! -f "$ROOT/custom/res/fonts/NotoSansGeorgian.ttf" ]; then
  if ! "$ROOT/tools/fetch-georgian-font.sh"; then
    echo "!!  bootstrap გაგრძელდება ფონტის გარეშე."
  fi
fi

# Platform hint for Qt path
case "$(uname -s)" in
  Darwin) QT_CMAKE_PREFIX='$HOME/Qt/6.11.1/macos'; ARCH_FLAG=' -DCMAKE_OSX_ARCHITECTURES=arm64' ;;
  *)      QT_CMAKE_PREFIX='$HOME/Qt/6.11.1/gcc_64'; ARCH_FLAG='' ;;
esac

cat <<EOF

==> მზადაა. შემდეგ:
    cd qgroundcontrol
    cmake -B build -G Ninja \\
      -DCMAKE_PREFIX_PATH="${QT_CMAKE_PREFIX}"${ARCH_FLAG} \\
      -DQGC_CUSTOM_BUILD=ON -DCMAKE_BUILD_TYPE=Release \\
      -DQGC_ENABLE_GST_VIDEOSTREAMING=OFF
    cmake --build build

    (GStreamer video: -DQGC_ENABLE_GST_VIDEOSTREAMING=ON + tools/install-gstreamer-macos.sh)
    If configure reports ".venv ... has no pip":
      .venv/bin/python -m ensurepip --upgrade   (then re-run cmake)
    If configure reports "CONFLICT <name>.patch": git checkout -- src   (then re-run cmake)

    Canonical app (macOS): qgroundcontrol/build/Release/DroneHubGCS.app
    Run: $ROOT/tools/run-dhgcs.sh

    Qt 6.11.1 (upstream v5.1.x pin), Python >= 3.10, GStreamer 1.28.4. (Android: NDK r27c toolchain.)
EOF
