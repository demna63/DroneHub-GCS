#!/bin/bash
# All measurements of docs/B10_VEHICLE_PLAN_ka.md, one simulator at a time: all.sh OUT ARDUCOPTER PX4 [INSTANCE, 8 if not given] [PART ...]
#   OUT         folder for the results; a part that has a result already is refused
#   ARDUCOPTER  ardupilot/build/sitl/bin/arducopter
#   PX4         PX4-Autopilot/build/px4_sitl_sih
#   PART        only these, of: first copies stations burst progress modes reasons flying last good bad bad2 slow
set -u
[ $# -ge 3 ] || { sed -n 2,6p "$0"; exit 2; }
out=$1; arducopter=$2; px4=$3; instance=${4:-8}; parts=${*:5}
here=$(cd "$(dirname "$0")" && pwd); python=${PYTHON:-python3}
mkdir -p "$out"; out=$(cd "$out" && pwd)
one() {     # part, script, its arguments
    local name=$vehicle-$1
    [ -e "$out/$name.txt" ] && { echo "$name has a result already"; return; }
    "$python" "$here/$2" --vehicle $vehicle --$vehicle "${!vehicle}" --instance "$instance" --work "$out/$name" "${@:3}" > "$out/$name.txt" 2>&1
    echo "$(date +%T) $name: exit $?, $(grep -c ^complete "$out/$name.txt") complete" | tee -a "$out/progress.txt"
    rm -rf "$out/$name/files"       # a copy of the autopilot
}
for vehicle in arducopter px4; do
    for part in ${parts:-first copies stations burst progress modes reasons flying last good bad bad2 slow}; do
        case $part in
            first) one first measure.py early arm fresh list idle;;
            copies) one copies measure.py copies;;
            stations) one stations measure.py stations fields;;
            last) one last measure.py cutoff nan;;
            bad2) for policy in rules ack; do one bad2-$policy rules.py bad-link $policy --seed 3; done;;      # other seeds
            good|bad|slow) for policy in rules ack; do one $part-$policy rules.py $part-link $policy; done;;
            *) one $part measure.py $part;;
        esac
    done
done
