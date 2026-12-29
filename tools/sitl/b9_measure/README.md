# Measurements for B9 (missions in the engine)

What ArduCopter 4.7.3 and PX4 1.18.0 really do with the mission protocol. The numbers of `docs/B9_MISSION_PLAN_ka.md` come
from here. These scripts measure and print; they expect nothing, are not a test and are not part of the CI.

All of it, one simulator at a time:

```bash
PYTHON=venv/bin/python tools/sitl/b9_measure/all.sh OUT ardupilot/build/sitl/bin/arducopter PX4-Autopilot/build/px4_sitl_sih 8
```

One of them (`V` below stands for `--vehicle arducopter --arducopter FILE` or `--vehicle px4 --px4 DIR`, with `--instance N`, 8 if not given):

```bash
tools/sitl/b9_measure/measure.py V --work DIR silent refused
```

Python needs `pymavlink==2.4.50`. How to build the autopilots: `tools/sitl/README.md`.

| Command | What is measured |
|---|---|
| `measure.py V empty` | an empty plan (only as the first experiment); a request with nothing open |
| `measure.py V clean` | upload and download of 15, 100 and 500 items; 1, 5 and 20 requests at once; `opaque_id` against our CRC32 |
| `measure.py V current` | `MISSION_CURRENT`: how often, ids, a change by another station, setting the current item |
| `measure.py V interval` | `MISSION_CURRENT` on request; what tells of a change by another station (`MIS_TOTAL` ...) |
| `measure.py V setcurrent` | the current item after `MISSION_SET_CURRENT` and after an upload |
| `measure.py V silent` | the station stops in the middle of an upload: when it asks again, when it ends, what is left in the vehicle |
| `measure.py V refused` | an item that is refused, in each part: the answer, what is left in the vehicle |
| `measure.py V busy` | requests of ours and of another station while an upload is open |
| `measure.py V two` | three transfers at once; a download without its last `MISSION_ACK` |
| `measure.py V dup` | copies and wrong numbers, during a transfer and after it |
| `measure.py V limits` | how much fits; `COUNT 0`, `CLEAR_ALL` |
| `measure.py V values` | what comes back of each value |
| `measure.py V autocontinue` | an item with `autocontinue` 0, in each part: what comes back, and what PX4 counts into `opaque_id` |
| `measure.py V timesync` | whether `TIMESYNC` is answered and how fast: alone, 20 at once, while 500 items go there and back, with loss and copies |
| `measure.py V erase` | one circle in the place of a polygon, five times |
| `measure.py V slow` | a round trip of 0.2, 0.8 and 2 s, without loss. The first `MISSION_ACK` counts as the end, so for ArduCopter at 2 s see `round-trip` |
| `rules.py V round-trip` | the rules of the plan at a round trip of 2 s |
| `rules.py V bad-link` | the rules of the plan with loss, copies, disorder and delay; is what they say true. Compared: command, frame (`_INT` or not), all four parameters, position, altitude |
| `flying.py V begins` | where a new mission begins: after the current item was set on the ground, and after a mission that was flown partly; ArduPilot with `MIS_RESTART` 0 and 1 |
| `flying.py V uploads` | an upload to a vehicle that flies its mission: whole, and stopped after 5 items; in the mode of the mission and in another one |
| `flying.py V arms` | the vehicle is armed after 5 items of an upload: it goes on, or it stops |

Every result begins with the date, the version of the autopilot and the commit of the scripts, and ends with a line
`complete`. Without that line the run was cut off: do not use it. Next to it are `gcs.log` and `other.log`: every mission
message of the two stations, with its time, written line by line.

`results/` has what the scripts printed for the numbers of the plan (2026-12-29). The first line of each file names the commit of the
scripts; `-dirty` means that the change was not committed yet: it is the one that came with the file.

| File | Of |
|---|---|
| `*-measure.txt` | all experiments of `measure.py` |
| `*-again.txt` | `empty`, `values` and `erase` after a correction of the scripts; they count instead of the ones in `*-measure.txt` |
| `*-before-reading.txt` | `autocontinue` and `timesync`, measured before the code of the reading |
| `*-flying-*.txt` | `flying.py`, measured before the uploading. `all.sh` does not run it: 13 minutes for ArduCopter, 9 for PX4 |
| `*-bad-link.txt`, `*-round-trip.txt` | `rules.py`, with the full comparison |
