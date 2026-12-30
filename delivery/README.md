# delivery

Scripts for the delivery flights (mountains, bad weather, no link for long stretches). What keeps the vehicle safe runs on the
vehicle and needs no ground station.

Rules for every script here:

- It never arms, never takes off and never goes on past a limit. It only turns back or lands.
- When the pilot takes another mode after the script has acted, the script says so and does nothing more in that flight.
- Every decision is said with `gcs:send_text`, with the numbers it was made from, so that it is in the app and in the log.
- Limits are parameters, not numbers in the code. A script is switched off until its `_ENABLE` is 1.
- The failsafes of ArduPilot stay as they are. A script acts earlier than they do, and they act when it is wrong or not running.

| script | what it does | state |
|---|---|---|
| `lua/dh_energy_guard.lua` | RTL when the battery no longer covers the way back and the reserve | unit tests and ArduCopter 4.7 in the simulator (below): **not for a real vehicle yet** |

Planned: the delivery itself (descend, release by servo, check, climb), what to do when the link is lost by where the vehicle
is, and a guard for wind and icing.

## Tests

`test/` runs each script in Lua 5.4 against a small imitation of what ArduPilot gives a script (`pip install lupa`). That checks
what the script decides. That ArduPilot loads it and does what it orders is for the simulator, and after that for a vehicle
without propellers.

    python3 delivery/test/test_energy_guard.py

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

What this says:

- **Without a wind estimate the script is no protection against a headwind.** A copter has one only with the drag parameters
  set. Until they are set for an airframe, the reserve has to cover the wind, or the script must not be what the flight relies on.
- Against 8 m/s the simulated quad came back at 4.6 m/s over ground, not at the 10 m/s that were set: the time doubled. The
  script counts that as more current at the set speed (`DHEG_WIND_K`), which was enough here and is a guess for any real airframe.
- The seconds that the script says are those without wind.
- Before the first of these runs the script counted 94 s where the way back took 116 s, and 10 % were left. Since then it counts
  stopping and turning, the wait above home, 15 % for what is not counted (`DHEG_MORE`), and what it flies on while it waits for
  three checks.
- A simulator has no icing, no cold battery and no gusts. Limits for a real vehicle come from its own flight log.
