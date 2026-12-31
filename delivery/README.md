# delivery

Scripts for the delivery flights (mountains, bad weather, no link for long stretches). What keeps the vehicle safe runs on the
vehicle and needs no ground station.

Rules for every script here:

- It never arms, never takes off and never goes on past a limit. It only turns back or lands. The one that delivers is the
  exception that the mission asks for: it descends at the place that the mission names, by not more than its limit, and climbs
  back.
- When the pilot takes another mode after the script has acted, the script says so and does nothing more in that flight.
- Every decision is said with `gcs:send_text`, with the numbers it was made from, so that it is in the app and in the log.
- Limits are parameters, not numbers in the code. A script is switched off until its `_ENABLE` is 1.
- The failsafes of ArduPilot stay as they are. A script acts earlier than they do, and they act when it is wrong or not running.

| script | what it does | state |
|---|---|---|
| `lua/dh_energy_guard.lua` | RTL when the battery no longer covers the way back and the reserve | unit tests and ArduCopter 4.7 in the simulator (below): **not for a real vehicle yet** |
| `lua/dh_delivery.lua` | at a `NAV_SCRIPT_TIME` of the mission: down to a height above the ground, the servo opens and shuts, back up; refuses and climbs back with the load when it cannot do that well | unit tests and ArduCopter 4.7 in the simulator (below): **not for a real vehicle yet** |

Planned: what to do when the link is lost by where the vehicle is, and a guard for wind and icing.

## Tests

`test/` runs each script in Lua 5.4 against a small imitation of what ArduPilot gives a script (`pip install lupa`). That checks
what the script decides. That ArduPilot loads it and does what it orders is for the simulator, and after that for a vehicle
without propellers.

    python3 delivery/test/test_energy_guard.py
    python3 delivery/test/test_delivery.py

### In the simulator

`test/sitl_energy_guard.py` starts ArduCopter (SITL) with the script, flies away in Guided until the script orders RTL, and
measures what is left after landing. It needs `pymavlink` and an `arducopter` built for this computer; it is not run in CI.

    python3 delivery/test/sitl_energy_guard.py --arducopter FILE --defaults copter.parm [--wind 8] [--drag 17.209]

Measured on 2026-12-31 (simulated quad, 2000 mAh, reserve 25 %, one run each; the failsafes of the battery were off so that only
the script acts):

| wind against on the way back | EKF estimates the wind | counted for the way back | it took | left after landing |
|---|---|---|---|---|
| 0 | no | 928 mAh, 92 s | 912 mAh, 102 s | 26.8 % |
| 8 m/s | yes (`EK3_DRAG_BCOEF_X/Y`, `EK3_DRAG_MCOEF`): 5.3 m/s | 1111 mAh | 1015 mAh, 113 s | 31.6 % |
| 8 m/s | **no** | 943 mAh, 95 s | **1440 mAh, 148 s** | **0.3 %** |

With one rally point 1000 m from home on the way out (4000 mAh, no wind, one run each):

| `RALLY_LIMIT_KM` | the script | landed | the way back took | left after landing |
|---|---|---|---|---|
| 0.3 (a copter's default), before the fix | counted 720 m to the point (review of #281) | **at home, 1727 m** | 2265 mAh | **0.6 %** |
| 0.3, counting where RTL goes, but not looking ahead | RTL 1328 m from home, when the point no longer counted | at home | 1786 mAh | **21.9 %** |
| 0.3, now | RTL 277 m from the point, before its circle ends: "beyond this rally point home is too far" | at the rally point | 717 mAh | 49.8 % |
| 0 (no limit) | RTL 717 m from the point | at the rally point | 1187 mAh | 27.7 % |
| 0.3, `RALLY_INCL_HOME 0` (before: at home, 22.3 %) | RTL 278 m from the point | at the rally point | 718 mAh | 49.7 % |
| 0.3, `RTL_SPEED_MS 5` with the flight at 10 m/s (before: at home, 0.4 %) | RTL 278 m from the point | at the rally point | 921 mAh | 44.8 % |

What this says:

- **A rally point counts for RTL only within `RALLY_LIMIT_KM` of it.** One step beyond that RTL goes home, and the way back is
  suddenly the whole way home. The script counts where RTL really goes, and before the vehicle leaves the circle of a rally point
  it turns back to it unless the way home is covered. A route with rally points farther apart than the limit has stretches
  where only home counts: plan them with that, or set the limit for the route.
- Where the circle of the next rally point begins before this one ends, the script flies on: it looks where the vehicle will
  be in 5 s, in the direction that it flies in, and whether RTL still goes to a rally point from there. Where there is a gap
  between the circles, it turns back to the point at its edge when the way home is not covered: such a route ends there,
  and that is meant. Rally points on a route have to be less than twice `RALLY_LIMIT_KM` apart, with room for the turns.
  Near the edge the checks are counted whatever the direction, so a turn out of the circle is answered at the first check
  after it (1 s). A turn closer to the edge than the vehicle flies in that second still passes it: keep the turns of a route
  at least 5 s of flight inside the circle.
- The ground at a rally point may be lower than home. The vehicle does not know by how much: `DHEG_RALLY_DN`.

- **Without a wind estimate the script is no protection against a headwind.** A copter has one only with the drag parameters
  set. Until they are set for an airframe, the reserve has to cover the wind, or the script must not be what the flight relies on.
- Against 8 m/s the simulated quad came back at 4.6 m/s over ground, not at the 10 m/s that were set: the time doubled. The
  script counts that as more current at the set speed (`DHEG_WIND_K`), which was enough here and is a guess for any real airframe.
- The seconds that the script says are those without wind.
- Before the first of these runs the script counted 94 s where the way back took 116 s, and 10 % were left. Since then it counts
  stopping and turning, the wait above home, 15 % for what is not counted (`DHEG_MORE`), and what it flies on while it waits for
  three checks.
- A simulator has no icing, no cold battery and no gusts. Limits for a real vehicle come from its own flight log.

## The delivery (`dh_delivery.lua`)

In the mission, after the waypoint above the place: `NAV_SCRIPT_TIME` with `command` = `DHDL_CMD` (1), `arg1` = the height of
the release above the ground in metres (0: `DHDL_ALT`), and a timeout of 0 or more than `DHDL_TIME_S`. The parameters and what
each stage waits for stand at the top of the script.

What has to be known before it is used:

- **It needs a rangefinder that looks down, and it descends only while that sees the ground.** In the mountains the height
  above home says nothing about the ground at the place. Put the waypoint above the place within the range of the
  rangefinder, and not more than `DHDL_MAX_DN` (20 m) plus the height of the release above the ground: otherwise it refuses
  without descending. When the rangefinder loses the ground on the way down, the vehicle stops where it is, and after 3 s it
  climbs back. Some rangefinders say "too far" when they have no signal (water, a dark surface, dust): that counts as lost.
- **"released" means that the servo has opened**, not that the load has left: no sensor tells the script.
- When it refuses, it climbs back and the mission goes on **with the load on board**. Plan the mission so that this is safe: the
  way back has to be flown with the weight too.
- When the pilot or a failsafe takes another mode, it shuts the servo and does nothing more. That includes the RTL of the
  energy guard: the delivery does not look at the battery itself.
- The servo is put to `DHDL_PWM_SHUT` when the script is switched on. Set `DHDL_PWM_OPEN` and `DHDL_PWM_SHUT` for the latch on
  the vehicle before the first flight, on the ground, without a load.
- **The place is the waypoint before the command**, which has to be a waypoint with nothing between them. The vehicle goes
  down above it. When the command begins more than `DHDL_ARRIVE` (5 m) from it, the script refuses: after another mode
  ArduPilot begins the item anew when Auto is taken again, wherever the vehicle is then. An item at which the servo has opened
  is not done again in that flight.
- **It climbs back to the height of the waypoint**, or to where the command began when that was higher. A command that is
  refused at once low down (begun anew after another mode) first climbs there too, straight up where the vehicle is, and only
  then the mission goes on. That needs the height of the waypoint above home or above the sea: with a height above the terrain
  the script climbs back only to where the command began. And when the script is switched off while it works, it shuts the
  servo and orders nothing more: the mission goes on from where the vehicle is, however low. Take height first.

### In the simulator

`test/sitl_energy_guard.py` starts ArduCopter (SITL) with the script, flies away in Guided until the script orders RTL, and
measures what is left after landing. It needs `pymavlink` and an `arducopter` built for this computer; it is not run in CI.

    python3 delivery/test/sitl_energy_guard.py --arducopter FILE --defaults copter.parm [--wind 8] [--drag 17.209]

Measured on 2026-12-31 (simulated quad, 2000 mAh, reserve 25 %, one run each; the failsafes of the battery were off so that only
the script acts):

| wind against on the way back | EKF estimates the wind | counted for the way back | it took | left after landing |
|---|---|---|---|---|
| 0 | no | 928 mAh, 92 s | 912 mAh, 102 s | 26.8 % |
| 8 m/s | yes (`EK3_DRAG_BCOEF_X/Y`, `EK3_DRAG_MCOEF`): 5.3 m/s | 1111 mAh | 1015 mAh, 113 s | 31.6 % |
| 8 m/s | **no** | 943 mAh, 95 s | **1440 mAh, 148 s** | **0.3 %** |

With one rally point 1000 m from home on the way out (4000 mAh, no wind, one run each):

| `RALLY_LIMIT_KM` | the script | landed | the way back took | left after landing |
|---|---|---|---|---|
| 0.3 (a copter's default), before the fix | counted 720 m to the point (review of #281) | **at home, 1727 m** | 2265 mAh | **0.6 %** |
| 0.3, counting where RTL goes, but not looking ahead | RTL 1328 m from home, when the point no longer counted | at home | 1786 mAh | **21.9 %** |
| 0.3, now | RTL 277 m from the point, before its circle ends: "beyond this rally point home is too far" | at the rally point | 717 mAh | 49.8 % |
| 0 (no limit) | RTL 717 m from the point | at the rally point | 1187 mAh | 27.7 % |
| 0.3, `RALLY_INCL_HOME 0` (before: at home, 22.3 %) | RTL 278 m from the point | at the rally point | 718 mAh | 49.7 % |
| 0.3, `RTL_SPEED_MS 5` with the flight at 10 m/s (before: at home, 0.4 %) | RTL 278 m from the point | at the rally point | 921 mAh | 44.8 % |

What this says:

- **A rally point counts for RTL only within `RALLY_LIMIT_KM` of it.** One step beyond that RTL goes home, and the way back is
  suddenly the whole way home. The script counts where RTL really goes, and before the vehicle leaves the circle of a rally point
  it turns back to it unless the way home is covered. A route with rally points farther apart than the limit has stretches
  where only home counts: plan them with that, or set the limit for the route.
- Where the circle of the next rally point begins before this one ends, the script flies on: it looks where the vehicle will
  be in 5 s, in the direction that it flies in, and whether RTL still goes to a rally point from there. Where there is a gap
  between the circles, it turns back to the point at its edge when the way home is not covered: such a route ends there,
  and that is meant. Rally points on a route have to be less than twice `RALLY_LIMIT_KM` apart, with room for the turns.
  Near the edge the checks are counted whatever the direction, so a turn out of the circle is answered at the first check
  after it (1 s). A turn closer to the edge than the vehicle flies in that second still passes it: keep the turns of a route
  at least 5 s of flight inside the circle.
- The ground at a rally point may be lower than home. The vehicle does not know by how much: `DHEG_RALLY_DN`.

- **Without a wind estimate the script is no protection against a headwind.** A copter has one only with the drag parameters
  set. Until they are set for an airframe, the reserve has to cover the wind, or the script must not be what the flight relies on.
- Against 8 m/s the simulated quad came back at 4.6 m/s over ground, not at the 10 m/s that were set: the time doubled. The
  script counts that as more current at the set speed (`DHEG_WIND_K`), which was enough here and is a guess for any real airframe.
- The seconds that the script says are those without wind.
- Before the first of these runs the script counted 94 s where the way back took 116 s, and 10 % were left. Since then it counts
  stopping and turning, the wait above home, 15 % for what is not counted (`DHEG_MORE`), and what it flies on while it waits for
  three checks.
- A simulator has no icing, no cold battery and no gusts. Limits for a real vehicle come from its own flight log.

## The delivery (`dh_delivery.lua`)

In the mission, after the waypoint above the place: `NAV_SCRIPT_TIME` with `command` = `DHDL_CMD` (1), `arg1` = the height of
the release above the ground in metres (0: `DHDL_ALT`), and a timeout of 0 or more than `DHDL_TIME_S`. The parameters and what
each stage waits for stand at the top of the script.

What has to be known before it is used:

- **It needs a rangefinder that looks down, and it descends only while that sees the ground.** In the mountains the height
  above home says nothing about the ground at the place. Put the waypoint above the place within the range of the
  rangefinder, and not more than `DHDL_MAX_DN` (20 m) plus the height of the release above the ground: otherwise it refuses
  without descending. When the rangefinder loses the ground on the way down, the vehicle stops where it is, and after 3 s it
  climbs back. Some rangefinders say "too far" when they have no signal (water, a dark surface, dust): that counts as lost.
- **"released" means that the servo has opened**, not that the load has left: no sensor tells the script.
- When it refuses, it climbs back and the mission goes on **with the load on board**. Plan the mission so that this is safe: the
  way back has to be flown with the weight too.
- When the pilot or a failsafe takes another mode, it shuts the servo and does nothing more. That includes the RTL of the
  energy guard: the delivery does not look at the battery itself.
- The servo is put to `DHDL_PWM_SHUT` when the script is switched on. Set `DHDL_PWM_OPEN` and `DHDL_PWM_SHUT` for the latch on
  the vehicle before the first flight, on the ground, without a load.
- "The place" is where the vehicle is when the command begins, not the waypoint before it: in the simulator that was 0.5 to
  0.6 m from the waypoint. `DHDL_RADIUS` is measured from there, so it limits the drift on the way down, not the error of the
  waypoint.

### In the simulator

`test/sitl_delivery.py`: ArduCopter 4.7.3 SITL with a simulated rangefinder, a mission (takeoff, a waypoint 60 m north, the
command with `arg1` 4, a waypoint, RTL), and the output of the servo as the vehicle reports it. One flight each:

| flight | the script said | the servo | lowest above the ground | then |
|---|---|---|---|---|
| waypoint at 15 m, no wind | released 4.1 m above the ground | opened at 4.08 m, 0.03 m from the waypoint; shut | 3.96 m | back at 14.2 m, the mission went on |
| the same, wind 8 m/s | released 3.9 m above the ground | opened at 3.94 m, 0.09 m from the waypoint; shut | 3.80 m | back at 14.7 m, the mission went on |
| no rangefinder | refused: no rangefinder that looks down | stayed shut | did not descend | the mission went on |
| waypoint at 30 m (26 m to descend, `DHDL_MAX_DN` 20) | refused: no ground 20 m below | stayed shut | 9.97 m, 20 m below the start | back at 29.3 m with the load, the mission went on |
| wind 8 m/s, `DHDL_TILT` 1 | refused: tilted 4 deg | stayed shut | 3.80 m | back with the load, the mission went on |
| RTL from the ground station halfway down | interrupted, the servo has not opened | stayed shut | | RTL |
| the rangefinder says "too far" from 8.8 m on (`RNGFND1_MAX` 0.1) | refused: the rangefinder has lost the ground | stayed shut | 7.23 m: it stopped within 1.6 m | back at 14.5 m with the load, the mission went on |
| RTL halfway down, Auto again 31 m from the place (RTL had climbed to 15 m by then) | interrupted, the servo has not opened; refused: 32 m from its waypoint | stayed shut | 7.32 m, before the RTL; none after it | the mission went on from 15 m |
| RTL halfway down, Auto again at once, at the place, 8.2 m up | interrupted; down to 4.0 m; released 4.0 m above the ground | opened at 4.02 m, 0.03 m from the waypoint; shut | | back at **15.0 m, the height of the waypoint**, and not at the 8.2 m where it began anew |
| RTL with the servo open, Auto again at once, 4.0 m up (`DHDL_OPEN_S` 30) | interrupted after the servo had opened; refused: the servo has opened here before; back up | opened once; shut | 4.0 m | **climbed to 14.8 m first**, then the mission went on |
| `DHDL_ENABLE` 0 while the servo is open (`DHDL_OPEN_S` 30) | switched off after the servo had opened | shut at once | 3.96 m | the mission went on **from there, 4 m above the ground**: the script does not climb back when it is switched off |

Not flown there: ground that is not flat, a gust at the moment of the release, the limit of the wind (`DHDL_WIND` needs the
wind estimate of the EKF), a waypoint with its height above the terrain, a command refused low down and far from its waypoint
(RTL climbs before the vehicle is far), and on this version of the script a rangefinder that stops altogether and two
deliveries in one mission (the review of #300 flew both on the one before). No real servo and no latch.
