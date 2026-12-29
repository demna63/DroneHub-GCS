#!/bin/bash
# All measurements of docs/B9_MISSION_PLAN_ka.md, one simulator at a time: all.sh OUT ARDUCOPTER PX4 [INSTANCE, 8 if not given]
#   OUT         folder for the results; one that has some already is refused
#   ARDUCOPTER  ardupilot/build/sitl/bin/arducopter
#   PX4         PX4-Autopilot/build/px4_sitl_sih
set -u
[ $# -ge 3 ] || { sed -n 2,5p "$0"; exit 2; }
out=$1; here=$(cd "$(dirname "$0")" && pwd); python=${PYTHON:-python3}
[ -e "$out/progress.txt" ] && { echo "$out has results already"; exit 2; }
mkdir -p "$out"; out=$(cd "$out" && pwd)
one() {     # name, script, its arguments
    echo "$(date +%T) $1" >> "$out/progress.txt"
    "$python" "$here/$2" "${@:3}" --work "$out/$1" > "$out/$1.txt" 2>&1
    echo "  exit $?, $(grep -c ^complete "$out/$1.txt") complete" >> "$out/progress.txt"
    rm -rf "$out/$1/files"      # a copy of the autopilot
}
for vehicle in arducopter px4; do
    [ $vehicle = px4 ] && built=$3 || built=$2
    with=(--vehicle $vehicle --$vehicle "$built" --instance "${4:-8}")
    one $vehicle-measure measure.py "${with[@]}"
    one $vehicle-round-trip rules.py round-trip "${with[@]}"
    one $vehicle-bad-link rules.py bad-link "${with[@]}"
done
echo "$(date +%T) end" >> "$out/progress.txt"
