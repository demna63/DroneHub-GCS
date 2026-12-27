#!/usr/bin/env bash
# Writes nearly every parameter of a real ArduCopter (SITL) through the app's own list, then compares
# what the autopilot reports with what the app wanted. The comparison does not use the app.
#
#   tools/sitl-params.sh <DroneHubGCS built with -DQGC_BUILD_TESTING=ON> [work dir]
#
# Linux x86_64. Needs python3 with pymavlink, and curl. Starts and stops only its own simulator.
# Env: SITL_BIN (use this arducopter instead of the download), SITL_UDP (default 14560).
set -euo pipefail

# Pinned: a new ArduCopter must arrive as a change of this file, not as a surprise in an unrelated run.
COPTER_VERSION=4.7.3
COPTER_SHA256=37e8502e9dd7ed19f4e825c37e2992f4128d41f1cc92837c1dc07a172b62cb1e

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CHECK="$ROOT/tools/check-params-sitl.py"
UDP="${SITL_UDP:-14560}"
TCP=tcp:127.0.0.1:5760

die() { echo "sitl-params: $*" >&2; exit 1; }

[[ $# -ge 1 ]] || die "usage: tools/sitl-params.sh <DroneHubGCS> [work dir]"
APP="$(realpath "$1")"
[[ -x "$APP" ]] || die "not an executable: $APP"
python3 -c 'import pymavlink' 2>/dev/null || die "pymavlink is missing (pip install pymavlink)"

WORK="${2:-$(mktemp -d)}"
mkdir -p "$WORK"
WORK="$(realpath "$WORK")"
cd "$WORK"
# The simulator keeps its parameters in eeprom.bin: a second run must start from the defaults too.
rm -f eeprom.bin before.json wanted.json

COPTER="${SITL_BIN:-$WORK/arducopter}"
if [[ -z "${SITL_BIN:-}" ]]; then
  if ! echo "$COPTER_SHA256  $COPTER" | sha256sum -c --status 2>/dev/null; then
    curl -fsSL --retry 3 -o "$COPTER" \
      "https://firmware.ardupilot.org/Copter/stable-$COPTER_VERSION/SITL_x86_64_linux_gnu/arducopter"
    echo "$COPTER_SHA256  $COPTER" | sha256sum -c --status || die "arducopter $COPTER_VERSION: wrong checksum"
  fi
  chmod +x "$COPTER"
fi
if [[ ! -s copter.parm ]]; then
  curl -fsSL --retry 3 -o copter.parm \
    "https://raw.githubusercontent.com/ArduPilot/ardupilot/Copter-$COPTER_VERSION/Tools/autotest/default_params/copter.parm"
fi

"$COPTER" --model + --speedup 1 --defaults copter.parm --home 42.66,44.64,1750,0 \
  --serial1 "udpclient:127.0.0.1:$UDP" > sitl.log 2>&1 &
SITL_PID=$!
trap 'kill "$SITL_PID" 2>/dev/null || true; wait "$SITL_PID" 2>/dev/null || true' EXIT

for _ in $(seq 30); do
  grep -q 'SERIAL0 on TCP port 5760' sitl.log && break
  kill -0 "$SITL_PID" 2>/dev/null || { cat sitl.log >&2; die "the simulator stopped"; }
  sleep 1
done
grep -q 'SERIAL0 on TCP port 5760' sitl.log || { cat sitl.log >&2; die "the simulator is not on port 5760"; }

echo "==> before"
python3 "$CHECK" read "$TCP" before.json

echo "==> the app writes"
status=0
DRONEHUB_TEST_UDP="$UDP" DRONEHUB_TEST_OUT="$WORK/wanted.json" QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}" \
  timeout 1200 "$APP" --unittest:StagedParametersTest > app.log 2>&1 || status=$?
grep -E '_realAutopilot|result:|"?parameters"? |stopped at|^Totals|FAIL!' app.log || true
# A skipped test also ends with 0, so the file it leaves is the proof that it ran.
[[ -s wanted.json ]] || { tail -60 app.log >&2; die "the app wrote nothing (exit $status)"; }

echo "==> after, read without the app"
python3 "$CHECK" check "$TCP" before.json wanted.json
[[ $status -eq 0 ]] || { tail -60 app.log >&2; die "StagedParametersTest failed (exit $status)"; }
