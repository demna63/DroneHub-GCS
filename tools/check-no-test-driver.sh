#!/usr/bin/env bash
# Fails when the app inside a release artifact was compiled with -DDRONEHUB_TEST_DRIVER=ON: such an app takes
# commands for the vehicle from another program (custom/test/driver).
#
#   tools/check-no-test-driver.sh <.deb | .dmg | .exe installer | .AppImage | .zip | .tar.gz | .apk | app binary> ...
#
# Looks into what is shipped, not into the build settings. Fails too when it finds no app inside.
set -euo pipefail

MARKER=DRONEHUB_TEST_DRIVER_BUILD
die() { echo "check-no-test-driver: $*" >&2; exit 1; }
[[ $# -ge 1 ]] || die "no artifact given"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/check-no-test-driver.XXXXXX")"
MOUNTED=
cleanup() {
  [[ -z "$MOUNTED" ]] || hdiutil detach "$MOUNTED" >/dev/null 2>&1 || hdiutil detach -force "$MOUNTED" >/dev/null 2>&1 || true
  rm -rf "$TMP"
}
trap cleanup EXIT

for artifact in "$@"; do
  [[ -f "$artifact" ]] || die "no such file: $artifact"
  inside="$TMP/inside"
  rm -rf "$inside"
  mkdir -p "$inside"
  case "$artifact" in
    *.deb) dpkg-deb -x "$artifact" "$inside" ;;
    *.apk) unzip -q "$artifact" 'lib/*' -d "$inside" ;;
    *.exe) 7z x -y -o"$inside" "$artifact" >/dev/null ;;      # NSIS installer
    *.dmg)
      MOUNTED="$TMP/dmg"
      mkdir -p "$MOUNTED"
      hdiutil attach -readonly -nobrowse -mountpoint "$MOUNTED" "$artifact" >/dev/null
      cp "$MOUNTED"/*.app/Contents/MacOS/DroneHubGCS "$inside/"
      hdiutil detach "$MOUNTED" >/dev/null || hdiutil detach -force "$MOUNTED" >/dev/null
      MOUNTED=
      ;;
    *.zip)      # the bash of the Windows runners has no unzip
      if command -v unzip >/dev/null; then
        unzip -q "$artifact" -d "$inside"
      else
        7z x -y -o"$inside" "$artifact" >/dev/null
      fi
      ;;
    *.tar.gz) tar -xzf "$artifact" -C "$inside" ;;
    *.AppImage)     # unpacks itself into the current folder; needs no FUSE
      cp "$artifact" "$TMP/app.AppImage"
      chmod +x "$TMP/app.AppImage"
      (cd "$inside" && "$TMP/app.AppImage" --appimage-extract >/dev/null)
      ;;
    *) cp "$artifact" "$inside/" ;;
  esac
  found=0
  while IFS= read -r -d '' app; do
    found=$((found + 1))
    if LC_ALL=C grep -q -a -F "$MARKER" "$app"; then
      die "$artifact: ${app#"$inside"/} has the test driver. It must not be released."
    fi
  done < <(find "$inside" -type f -size +1M \( -iname 'DroneHubGCS' -o -iname 'DroneHubGCS*.exe' -o -iname 'libDroneHubGCS*.so' \) -print0)
  [[ $found -gt 0 ]] || die "$artifact: no app found inside"
  echo "$artifact: no test driver ($found app file(s) checked)"
done
