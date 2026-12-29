# Measurements for one vehicle on two ways (#155)

What ArduCopter 4.7.3 and PX4 1.18.0 do when a ground station hears them on two ways, and what `dh-engine` does with that. The numbers of
`docs/B11_DUAL_LINK_PLAN_ka.md` come from here. The script measures and prints; it expects nothing, is not a test and is not part of the CI.

```bash
python tools/sitl/dual_link_measure/measure.py --vehicle arducopter --arducopter FILE --instance 1 --engine engine/build/dh-engine --work DIR
python tools/sitl/dual_link_measure/measure.py --vehicle px4 --px4 DIR --instance 4 --engine engine/build/dh-engine --work DIR2 numbers echo
```

Without names it does all of them, about nine minutes. Two at the same time need an instance and a `--work` of their own; `two` and
`engine-two-vehicles` also use the next instance. Python needs `pymavlink==2.4.50`. How to build the autopilots: `tools/sitl/README.md`.

The ways are called `a` and `b`. `channels`: the autopilot has a MAVLink channel for each. `copied`: it has one, and something in between
sends every message on both ways, as a router does.

| Name | What is measured |
|---|---|
| `numbers` | has the same message the same sequence number on both ways |
| `identity` | is the serial number the same on both ways, do the clocks agree, which answers come on the other way; equal and slow ways |
| `two` | the same with two vehicles that have one id |
| `echo` | does what we send on one way come back to us on the other |
| `answers` | on which way the answer comes |
| `twice` | one command on both ways; a late copy on the other way after the next command |
| `switch` | an upload that begins on `a` and goes on on `b`, and one that begins again there |
| `failsafe` | on which way our heartbeat has to come |
| `engine-one-port` | `dh-engine` now, both ways on one port |
| `engine-two-ports` | `dh-engine` now, a port for each way |
| `engine-two-vehicles` | `dh-engine` now, two vehicles with one id, each on a port of its own |

A result begins with the date, the version of the autopilot and the commit of the script, and ends with `complete`. Without that line do not
use it. `results/` has what was printed for the plan. For `failsafe` the files with `-3`
count: before them the wait was 14 s, too short for PX4. In simulation ArduPilot takes its serial number from the computer and PX4 from its id,
so the script says only whether it is the same.
