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
| `lua/dh_energy_guard.lua` | RTL when the battery no longer covers the way back and the reserve | unit tests only: **not run in ArduPilot yet, not for a real vehicle** |

Planned: the delivery itself (descend, release by servo, check, climb), what to do when the link is lost by where the vehicle
is, and a guard for wind and icing.

## Tests

`test/` runs each script in Lua 5.4 against a small imitation of what ArduPilot gives a script (`pip install lupa`). That checks
what the script decides. That ArduPilot loads it and does what it orders is for the simulator, and after that for a vehicle
without propellers.

    python3 delivery/test/test_energy_guard.py
