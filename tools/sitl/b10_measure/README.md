# Measurements for B10 (commands in the engine)

What ArduCopter 4.7.3 and PX4 1.18.0 really do with commands: arming, modes, `COMMAND_ACK`, refusals, a bad link. The numbers of
`docs/B10_VEHICLE_PLAN_ka.md` come from here. These scripts measure and print; they expect nothing, are not a test and are not part of the CI.

All of it, one simulator at a time:

```bash
PYTHON=venv/bin/python tools/sitl/b10_measure/all.sh OUT ardupilot/build/sitl/bin/arducopter PX4-Autopilot/build/px4_sitl_sih 8
```

Only some parts of it: their names after the instance (`all.sh OUT ARDUCOPTER PX4 8 copies bad`). One experiment (`V` below stands for
`--vehicle arducopter --arducopter FILE` or `--vehicle px4 --px4 DIR`, with `--instance N`, 8 if not given):

```bash
tools/sitl/b10_measure/measure.py V --work DIR arm reasons
```

Python needs `pymavlink==2.4.50`. How to build the autopilots: `tools/sitl/README.md`. The station, the start of the simulator and the
options come from `tools/sitl/b9_measure/measure.py`.

| Command | What is measured |
|---|---|
| `measure.py V early` | arming right after the start (only as the first experiment), and when it can be armed |
| `measure.py V arm` | arming and disarming six times: until the answer, until our heartbeat shows it, until one of ten a second shows it; already armed; `param1` that is neither 0 nor 1 |
| `measure.py V idle` | when it disarms itself without a takeoff |
| `measure.py V reasons` | a refused arming: answer, texts, their order and delay; `RUN_PREARM_CHECKS`; arming by force; arming in modes that do not allow it |
| `measure.py V modes` | every mode, disarmed and armed on the ground; a mode that does not exist; `SET_MODE` |
| `measure.py V list` | `AVAILABLE_MODES`, `CURRENT_MODE` |
| `measure.py V fresh` | a heartbeat when it is asked for, and more of them a second |
| `measure.py V fields` | target system and component, `confirmation`, `COMMAND_INT`, a command that does not exist |
| `measure.py V copies` | the same command three times; a late copy of arm after a disarm, and of a mode after another |
| `measure.py V stations` | two stations: whose answer comes where |
| `measure.py V burst` | many commands without waiting: how many answers come |
| `measure.py V progress` | commands that take long: `IN_PROGRESS`, a copy, another command and `COMMAND_CANCEL` meanwhile |
| `measure.py V flying` | takeoff, disarm in the air, modes in the air, a copy of takeoff, landing |
| `measure.py V cutoff` | disarming in the air by force: the vehicle falls |
| `measure.py V nan` | arming with `param1` NaN (only as the last experiment: the simulator may end) |
| `rules.py V bad-link rules` | the rules of the plan with 25% loss, 40% copies, disorder and 50 to 150 ms each way; is what they say true |
| `rules.py V bad-link ack` | the same commands, but the first `COMMAND_ACK` is believed and each is sent up to three times |
| `rules.py V slow-link ...`, `good-link ...` | the same two with 2 s there and back, and without a proxy in the way |

The truth comes from a second station on a link of its own. ArduCopter sends it ten heartbeats a second; PX4 refuses that, so it is asked
for one ten times a second.

Every result begins with the date, the version of the autopilot and the commit of the scripts, and ends with a line `complete`. Without
that line the run was cut off: do not use it. Next to it are `gcs.log` and `other.log`: every command, answer, text and change of state
of the two stations, with its time.

`results/` has what the scripts printed for the numbers of the plan (2026-12-29): one file for each autopilot and part of `all.sh`. The first
line of each names the commit of the scripts.

In the results of `rules.py`, `FALSE` stands where the answer was not the truth: `done` while the vehicle was not in that state, or refused
although the command is one that this vehicle accepts (`good-link` shows that it does).
