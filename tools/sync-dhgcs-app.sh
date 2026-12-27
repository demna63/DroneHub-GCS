#!/usr/bin/env bash
# After a macOS build: <build>/DroneHubGCS.app and the shortcut in the repo root open the bundle that was just built.
# The Desktop shortcut opens the installed release (/Applications); it follows the build only when nothing is installed.
set -euo pipefail

BUILD_DIR="$(cd "${1:?usage: sync-dhgcs-app.sh <build directory>}" && pwd -P)"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
RELEASE_APP="$BUILD_DIR/Release/DroneHubGCS.app"
CANONICAL="$BUILD_DIR/DroneHubGCS.app"
LEGACY="$BUILD_DIR/DroneHubGCS_App.app"
ROOT_APP="$REPO_ROOT/DroneHubGCS.app"
INSTALLED_APP="${DRONEHUB_INSTALLED_APP:-/Applications/DroneHubGCS.app}"
DESKTOP_APP="${HOME}/Desktop/DroneHubGCS.app"
LSREGISTER="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"

if [[ ! -d "$RELEASE_APP" ]]; then
  echo "sync-dhgcs-app: Release bundle missing, skipping: $RELEASE_APP" >&2
  exit 0
fi

# Points a shortcut at a bundle. A real bundle at that place is somebody's app: it stays.
link_app() {
  local target="$1" link="$2"
  if [[ -e "$link" && ! -L "$link" ]]; then
    echo "sync-dhgcs-app: $link is not a shortcut, left as it is" >&2
    return 0
  fi
  ln -sfn "$target" "$link"
}

# --- wrong-cwd artifact: cmake run inside qgroundcontrol/ made an empty duplicate tree ---
NESTED_CRUFT="$(dirname "$BUILD_DIR")/qgroundcontrol"
if [[ -d "$NESTED_CRUFT" && ! -L "$NESTED_CRUFT" ]] && [[ -z "$(find "$NESTED_CRUFT" -type f -print -quit)" ]]; then
  echo "sync-dhgcs-app: removing empty nested dir $NESTED_CRUFT"
  rm -rf "$NESTED_CRUFT"
fi
rm -rf "$LEGACY"

# --- build/DroneHubGCS.app → Release ---
link_app "Release/DroneHubGCS.app" "$CANONICAL"

codesign --force --deep -s - "$RELEASE_APP" >/dev/null 2>&1 || true

# A build directory outside this repository (a test, a second checkout) changes no shortcuts
case "$BUILD_DIR/" in
  "$REPO_ROOT"/*) ;;
  *) exit 0 ;;
esac

link_app "${RELEASE_APP#"$REPO_ROOT"/}" "$ROOT_APP"

if [[ -d "$INSTALLED_APP" ]]; then
  link_app "$INSTALLED_APP" "$DESKTOP_APP"
else
  link_app "$RELEASE_APP" "$DESKTOP_APP"
  # Only then: both bundles have the same id, and macOS must go on opening the installed one
  if [[ -x "$LSREGISTER" ]]; then
    "$LSREGISTER" -f "$RELEASE_APP" || true
  fi
fi

echo "sync-dhgcs-app: this build:  $ROOT_APP"
echo "sync-dhgcs-app: Desktop:     $(readlink "$DESKTOP_APP" 2>/dev/null || echo "$DESKTOP_APP")"
