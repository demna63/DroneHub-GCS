# Scenarios against real autopilots

What the app must achieve in the vehicle, written without a word about QGroundControl. The same scenarios are meant to
judge another engine later: it only has to answer the commands below.

```
run.py ── commands on stdin ──> app <── UDP ──> proxy.py (loses, repeats, delays messages) <── UDP ──> ArduCopter or PX4 (SITL)
   └──────────── reads the vehicle on a link of its own, before and after ─────────────────────────────────────┘
```

```bash
cmake ... -DDRONEHUB_TEST_DRIVER=ON      # see .github/workflows/sitl.yml
tools/sitl/run.py qgroundcontrol/build/Release/DroneHubGCS [--vehicle px4] [params-loss ...]
```

| `--vehicle` | Version | What runs |
|---|---|---|
| `arducopter` (default) | ArduCopter 4.7.3 | the published SITL binary |
| `px4` | PX4 v1.18.0 | `px4_sitl_sih`, model `sihsim_quadx`: PX4 simulates the vehicle itself (SIH), without Gazebo. On Linux the files come from the official image `px4io/px4-sitl:v1.18.0`, pinned by its digest; a checksum over all of them is compared before each run |

The versions are pinned in `vehicles.py`. A new one can bring other parameters and another behaviour: change it on purpose.

ArduPilot publishes ArduCopter for Linux x86_64 only. On a Mac build the same version, and the app in a folder of its
own, so that the usual build stays without the driver:

```bash
git clone --depth 1 --branch Copter-4.7.3 --recurse-submodules --shallow-submodules https://github.com/ArduPilot/ardupilot.git
cd ardupilot
perl -pi -e 's/^class PACKED AP_FWVersion/class AP_FWVersion/' libraries/AP_Common/AP_FWVersion.h     # see below
./waf configure --board sitl && ./waf copter      # python with empy==3.3.4, pexpect, pymavlink
cd ..
cmake -S qgroundcontrol -B qgroundcontrol/build-sitl ... -DDRONEHUB_TEST_DRIVER=ON -DQGC_ENABLE_GST_VIDEOSTREAMING=OFF
tools/sitl/run.py qgroundcontrol/build-sitl/Release/DroneHubGCS.app/Contents/MacOS/DroneHubGCS \
  --arducopter ardupilot/build/sitl/bin/arducopter --work /tmp/sitl-work
```

Without the change in `AP_FWVersion.h` the link fails on macOS: `ld: pointer not aligned in '__ZN12AP_FWVersion5fwverE'`.
`PACKED` is only about the layout of the version record in a firmware file; parameters and MAVLink do not depend on it.

PX4 on a Mac:

```bash
git clone --depth 1 --branch v1.18.0 --recurse-submodules --shallow-submodules https://github.com/PX4/PX4-Autopilot.git
cd PX4-Autopilot && make px4_sitl_sih && cd ..      # python 3.12 with Tools/setup/requirements.txt
tools/sitl/run.py <app> --vehicle px4 --px4 PX4-Autopilot/build/px4_sitl_sih --work /tmp/sitl-work
```

On a Mac the clock of this simulator can run slower than the one on the wall: 19 % on an M-series MacBook Air, 2027-01-02. What the vehicle says
of its start then moves forward, and the app takes a vehicle that was away for a while for one that has started again. A scenario
that writes in flight after a cut (`params-in-flight`) fails there with PX4 and says so. Run it on Linux; ArduCopter keeps the time.

With AddressSanitizer on a Mac: `ASAN_OPTIONS=detect_container_overflow=0`. Qt is not built with it, and the first list that
crosses over ends the app.

PX4 keeps its lock and its socket in `/tmp/px4_lock-<instance>` and `/tmp/px4-sock-<instance>`: a sandbox has to allow that.

A scenario asks for a result, not for the packets of QGroundControl: other timeouts and another number of retries are fine.
Checked are

- what the app reports as written is in the vehicle, exactly; what never arrived is reported as not written;
- nothing else has changed, except what the autopilot changes itself or what follows from connecting. `may_change`: names
  that may get any value (the gyro calibration at start); `may_become`: one change and no other (`MIS_TOTAL` from 0 to 1,
  when home becomes mission item 0). The comparison waits until the vehicle has a home, not for a fixed time;
- the app sends no other parameter, in no step, also not while it connects;
- no parameter and no item of a plan is sent more than 10 times (PX4: an item 21 times, because PX4 itself asks again
  every 250 ms for 5 s);
- a plan that is reported as uploaded is in the vehicle, item by item: mission with its DO commands, geofence, rally
  points. It is read back with the mission protocol on the link of `run.py` (`plan.py`), so how the app has sent it does
  not matter. Positions may differ by 1 cm, altitudes by 1 cm. Of each part that is reported as not uploaded, the vehicle
  must not have all of it, and the app must give a reason, for each part that the scenario expects to fail;
- the app sends no plan in a step that does not ask for an upload, and no command to arm, fly or land in a step that does
  not ask for an action;
- the engine of DroneHub inside the app (`custom/src/engine`) is off, except in a scenario with `with_engine`. With `--engine` the app starts with it switched on, and
  then the same is expected, except what stands in `engine_on` of a step for this vehicle, with a reason (`why`): the links are those of the engine, and the vehicle gets one heartbeat a second, not two.

## Scenarios (`scenarios/*.json`)

`steps` run in order. `loss` holds for one step: `rate` is the part of the `messages` whose **first** transmission is
lost; `seed` chooses which. The choice depends on the content and not on time, so every run loses the same ones
(`lost.json`). `always` lists messages that never arrive, as `PARAM_SET:<name>` or `MISSION_ITEM_INT:<part>:<seq>`; `part`
is `mission`, `fence` or `rally`. The names stand for both forms of a message (`MISSION_ITEM` and `MISSION_ITEM_INT`).
`once` lists messages whose first transmission is lost, whatever the seed. A command is `COMMAND_LONG:MAV_CMD_NAV_TAKEOFF`, the
answer to it `COMMAND_ACK:MAV_CMD_NAV_TAKEOFF` (only in `always` and `once`). A step fails when a command or an answer that it
names there never came: it would prove nothing.

`progress` holds for one step: `{"command": "MAV_CMD_COMPONENT_ARM_DISARM", "ms": 1000}`. The app gets `MAV_RESULT_IN_PROGRESS`
at once, and what the vehicle has really answered so much later. The proxy makes this up: neither autopilot does it with the
commands of a flight.

`link` holds for one step, or for the whole scenario. `to_app` and `to_vehicle` each have their own `seed` and

| | |
|---|---|
| `dup` | The part of the messages that comes twice |
| `delay`, `jitter` | Milliseconds that every message takes, and up to how many more. The order stays |
| `reorder` | Up to how many later messages overtake a message. Without later ones it goes on after 0.1 s |
| `late` | `{"MISSION_REQUEST_INT:mission:3": 2}`: a further copy of this message comes behind the next 2 of the same name, whatever the timing |
| `proves` | `twice` and `overtaken`: messages to which this must have happened (`A|B`: to one of them), or the step fails, because it would prove nothing. `answers`: lines of `link.log` (regular expressions) that must be there |

Loss comes first. The choice depends on the seed, the content and how often the content has come, not on time. What was
repeated, delayed and overtaken is in the output for each direction and by name in `lost.json`. `link.log` has the
messages of the plan, of written parameters and of commands in the order in which they went on.

`narrow` holds for one step, or for the whole scenario: `{"to_app": {"bytes_per_second": 590, "queue": 16}, "to_vehicle": …}`, as the radio link
of a transmitter. Messages go one after the other, whole, each there when its last byte is. What comes when `queue` messages wait is lost; or `buffer`:
so many bytes. With `"tells": true` the radio says to the vehicle every 10 ms how much of the buffer is free (`RADIO_STATUS`), as the receiver of
ExpressLRS does; without it ArduPilot sends on as if the link had no end, and nothing else gets through. It comes
after `loss` and `link`; `link.log` has the time at which a message was there. Bytes, losses and the longest way are in the output and in `lost.json`.

| Step | |
|---|---|
| `compare_params` | The app has every parameter of the vehicle once, with the same value |
| `download_mission` | The app reads the plan from the vehicle. It must be the one of the `upload_mission` before, item by item, numbered without a gap |

In a mission `command` and `frame` are names of MAVLink. Item 1 is the first one after the home position, also as the
target of `DO_JUMP`. Use only values that ArduPilot keeps: it stores no yaw of a waypoint, for example.

Each scenario runs on both autopilots with the same steps. Where one behaves in another way, `on` gives it its own
expectation, next to the common one and with the reason. It is possible for the whole scenario, a step and a mission item:

```json
{"do": "arm_dialog", "expected": true, "on": {"px4": {"why": "PX4 keeps the circle", "expected": false}}}
```

`with` does the same for another engine than the app, by the name in its `ready`. It may only be about the way to the result; what
must be written and compared is the same for all (`test_run.py`). `connect_params` is a step of `dh-engine` alone: the vehicle is
found and its parameters are read, but no plan.

`app_killed` begins to upload the plan of the step, kills the app when the item that must never arrive (`loss.always`) is lost, and starts
it again with the same home folder. `keeps` says whether the vehicle must still have the mission of the last upload then. `resume_mission` names the mission that must be there afterwards, and the geofence and the rally points
that must stay. `plan_warning` says whether the Fly view warns about the plan (`expected`).

`other_station_sets_params` cuts the link, changes `values` (real numbers only) on the link of `run.py` and restores the link. The app has `old_within` seconds
to say that its parameters may be old, and after the link is back `right_within` seconds to have the new ones. In between it may never say that the old
values are right. Only the engine reads them again by itself, so the scenario has `with_engine`.

`other_station_clears_fence` is done by `run.py` itself on its own link. The app gets 45 s to notice.

### Known failures

A scenario asks for what is right, also when the app does something else. A fault that is known has `known_failure`, for the whole
scenario or for one autopilot (`on`): `issue` (null until it is open), `why`, and `problems`, regular expressions. Each problem of
the run must be one of these, and each of these must be there: then the run says `KNOWN FAILURE` with the issue and is as expected.
Anything else is a failure, and so is a fault that is gone: whoever corrects it takes the mark out and puts the scenario into a
group. Until then the scenario is in no group, so the CI does not run it (`test_run.py`).

### Flights

`flight.py` watches the vehicle on the link of `run.py`: HEARTBEAT, GLOBAL_POSITION_INT, EXTENDED_SYS_STATE,
MISSION_ITEM_REACHED and whether the estimator has a position. It sends no heartbeat, so it does not hold back the failsafe.
A flight is the end of a scenario: the parameters are compared after it.

| Step | |
|---|---|
| `act` | The user presses a button of the Fly view and slides to confirm. `action`: `arm`, `takeoff` (`altitude`: the number on the slider, in the units of the user), `goto` (`lat`, `lon`), `start_mission`, `rtl`, `land`, `disarm`, `pause`, `set_mode` (`mode`: `hold`, `mission`, `rtl` or `land`, chosen in the menu of the toolbar). `offered: false`: the app must not offer it. `reason`: the vehicle must refuse, stay disarmed for `steady` seconds, and the user must read this |
| `wait` | Only waits for `vehicle` |
| `break_engine` | An error in the engine of the app (`with_engine`), as a fault in its code would be: from then on the app must write nothing to the vehicle, and say so |
| `cut_link`, `restore_link` | `proxy.py` passes nothing on, in both directions; the app keeps running and keeps its connection open, so it has to find the vehicle again by itself. `only: "to_vehicle"`: the vehicle is still heard, but hears nothing. `way`: 1 or 2, of a scenario with `two_ways`; without it all ways |
| `hang_app` | The thread of the screen stands still for `seconds`. What the vehicle must do has to happen before the app goes on, or the step proves nothing |
| `set_params_in_flight` | the user writes `values` from a tuning page while the vehicle flies. The app must report them as written; what the vehicle has is compared after the flight, since the watcher has the only link |

`vehicle` is what the vehicle must do: `armed`, `landed`, `navigates` (it has a position), `mode`, `altitude: [m, tolerance]`,
`home: m` and `near: [lat, lon, m]` (not farther than), `reached` (exactly these items, in this order, counted from 0). `says`: the vehicle
itself has said this in the step (a STATUSTEXT). It must
hold for `steady` seconds in a row and be reached in `within` seconds; nothing sleeps for a fixed time. `highest`: it was never
higher. `not_before`: the mode did not come earlier than this, so something else would have caused it. (`link-loss` on
ArduCopter: 5 s after the last heartbeat, which can be 1 s old at the cut; 3.8 leaves 0.2 s for a late heartbeat.) `reached_within`: a waypoint was reported no farther than this from it,
`reached_altitude: [m, tolerance]`: and at this height, whatever the mission says, and
`reached_every`: no item took more seconds than this after the one before. Heights and distances here are always in meters.

`changes_mode`: in this step a HEARTBEAT of the vehicle has said that it is in this mode now. `agrees`: the engine in the app asks the user
before it arms, because these parameters have changed. When it shows exactly these lines they are agreed to; anything else, or no question, is a fault.

`sent: {command: [least, most]}` of an `act`: how often the app has sent each command in this step, lost or not, and in which
order they begin. No other command that makes the vehicle fly or stop may come. `told`: the user must be able to read this, in a
message that comes up by itself or in the menu of the main status.

`two_ways` of a scenario: the vehicle has two links to the app, each with a proxy of its own, and the app opens both (`connect`). Loss and disorder are only on
the first one. `link-2.log` has the messages of the second one.

After each step the app has 5 s (`app_within`) to show the same as the vehicle: armed, mode, status, position, and the altitude
of the head-up display with the right unit. `status` asks for one status. `warning`: exactly this (a regular expression) stands in the list of the
links, `""` for nothing. `ways`: the links on which the app hears the vehicle, the one that it uses first. While the link is cut it must show that. A message that
opens in front of the user is a fault, unless the step has it as `message`.

`units` of a scenario: `metric` (default) or `imperial`. The driver always sets them, because the first choice of the app follows
the computer. `takeoff-feet` is for the user of feet.

Several runs can go on at the same time: give each its own `--instance` (0 to 9) and its own `--work`.

CI builds the app once and runs the groups of `groups.json` beside each other, on both autopilots (`--group flights-a`). A new
scenario has to be in one group, else `test_run.py` fails (only one with a known failure may be missing). Put it where it keeps their times about the same.

### With AddressSanitizer

Shows whether the app also ends cleanly. Build it with `-DCMAKE_BUILD_TYPE=Debug -DQGC_BUILD_TESTING=ON -DQGC_ENABLE_ASAN=ON
-DDRONEHUB_TEST_DRIVER=ON` and start `run.py` with

```bash
export ASAN_OPTIONS=detect_container_overflow=0:detect_leaks=0:halt_on_error=1:exitcode=99
```

`detect_container_overflow=0`: QGC compiles only a part of its files with ASan (782 of 1742; `LogModel.cc` not). A
`std::deque` that both parts use is then reported although nothing is wrong, in every run and while connecting:
[known](https://github.com/google/sanitizers/wiki/AddressSanitizerContainerOverflow#false-positives). `detect_leaks=0`: QGC
runs its own tests like that, too. Every other check stays on, and what it reports is a real error.

`exit_two.py` ends the app with two vehicles, in five ways: both connected, the link of one just closed, both selected. It
starts two ArduCopters without the proxy, takes the same `--arducopter`, `--work` and `--instance` (and the instance after it)
and also looks for what ASan has written. CI runs it without ASan, where only a crash or a hang is
seen. With and without ASan the driver ends the app with 98 when the thread of the map cache still runs while the
application is destroyed.

When a program crashes in CI, `crash_stacks.py` reads its core dump with gdb: the thread that crashed is in the output of the
job, all threads are in `crashes/` of its logs. The core itself is not kept. A Release build has the names of the functions
but no lines, and a stack that comes from the JIT code of QML ends there. Each job first lets
the app crash once on purpose, without JIT, to see that this works.

## Commands (`custom/test/driver`)

One JSON object per line on stdin; one answer per line on stdout, after `DRIVER `. The first line comes by itself: `{"ready": ...}`.

| Command | Answer when it is done |
|---|---|
| `{"cmd":"connect","udp_port":14560,"units":"metric"}` | `{"ok":true,"params":1359}`: vehicle found, all parameters and its plan read. The user has chosen these units (or `imperial`). With `"elrs_rate":"250Hz"` the link is set to that packet rate (works only with the engine) |
| `{"cmd":"set_params","values":{"WP_ACC":2.75}}`, with `"in_flight":true` the gains of a flying vehicle | `{"ok":…,"written":[…],"not_written":[…],"not_sent":[…],"message":…}`; values as the vehicle holds them. `not_written`: sent, but not confirmed. `not_sent`: the app has stopped before it |
| `{"cmd":"upload_mission","home":[…],"mission":[…],"fence":{…},"rally":[…]}` | `{"ok":…,"uploaded":["mission",…],"not_uploaded":[…],"message":…,"warning":"…"}`; as in the scenarios, with numbers for `command` and `frame`. `warning`: what the Fly view shows about an incomplete plan |
| `{"cmd":"params"}` | `{"ok":true,"values":{"WP_ACC":2.5,…}}`: all that the app has; `ok` is false when it knows that some are missing |
| `{"cmd":"download_mission"}` | `{"ok":…,"message":…,"mission":[{"seq":0,"command":16,"frame":3,"params":[…]}],"fence":[…],"rally":[…]}`: read from the vehicle now |
| `{"cmd":"fence_warning"}` | `{"ok":true,"warning":"…"}`: what the Fly view shows about the geofence now, empty when all is well |
| `{"cmd":"arm_dialog"}` | `{"ok":true,"warning":"…","can_arm":true}`: the user has asked to arm but not confirmed; the vehicle is never armed |
| `{"cmd":"plan_warning"}` | `{"ok":true,"warning":"…"}`: what the Fly view shows about the plan in the vehicle, empty when all is well |
| `{"cmd":"resume_mission","item":3}` | `{"ok":true}` when the shorter mission is in the vehicle. `item` as the user counts |
| `{"cmd":"act","action":"takeoff","altitude":10}` | `{"ok":true,"offered":true,"message":…,"altitude":10}`: confirmed and sent, not yet done. `offered: false`: the app does not let the user do it, `message` says what it tells them; nothing is sent |
| `{"cmd":"act","action":"set_mode","mode":"rtl"}` | the same: the mode is set as the menu of the toolbar does it. The menu is not opened |
| `{"cmd":"agree","lines":["RTL_ALT: 30 -> 10"],"within":30}` | `{"ok":true,"lines":[…]}`: the button of the card with the changes was pressed. An error when it shows others, or does not come up in `within` seconds |
| `{"cmd":"state"}` | `{"ok":true,"armed":…,"flying":…,"mode":[…],"altitude":"10.0 m","lat":…,"lon":…,"link_lost":…,"ways":[…],"link_warnings":[…],"status":…,"engine":…,"plans_through_engine":[…],"beside_engine":[…],"messages":[…]}`. `beside_engine`: what QGC has sent by itself although only the engine may (parameters, plans, to arm, to disarm, the mode); every scenario ends with the check that it is empty. On the link it cannot be seen, for the engine numbers what it passes on, too. `plans_through_engine`: the parts of the plan (`mission`, `fence`, `rally`) that the engine transfers for this vehicle; all three with the engine on, none without it. `mode`: what it is used for (`takeoff`, `goto`, `hold`, `mission`, `rtl`, `land`). `altitude`, `status` and `messages` as the user reads them |
| `{"cmd":"second_way","udp_port":14565}` | `{"ok":true}` at once: another link to the same vehicle, named `second`; the first one is `test` |
| `{"cmd":"hang","seconds":14}` | `{"ok":true}`, then the thread of the screen stands still, and nothing is answered |
| `{"cmd":"break_engine"}` | `{"ok":true}`: the engine of the app has got an error to stumble over. Refused when it does not run |
| `{"cmd":"status_menu"}` | `{"ok":true,"shown":[…]}`: all texts after the user has opened the main status |
| `{"cmd":"close_messages"}` | `{"ok":true}`: the user has read the messages |
| `{"cmd":"connect_another","udp_port":14570}` | as `connect`, for a second vehicle; the first one stays in use |
| `{"cmd":"use_vehicle","id":2}` | as `connect`: the app shows this vehicle, and the commands are for it |
| `{"cmd":"select_vehicles"}` | `{"ok":true,"selected":2}`: all of them, for commands to several vehicles |
| `{"cmd":"disconnect","id":2}` | `{"ok":true}` at once: the link of this vehicle is closed, the app forgets the vehicle a moment later |
| `{"cmd":"quit"}` | `{"ok":true}`, then the app ends the way it does for the user, with exit code 0. An end that `ExitGuard` had to cut off is a fault, too: it has the same code |

A command that cannot be done: `{"ok":false,"error":…}`. The end of stdin ends the app, and so does a stdin that
cannot be waited for (`/dev/null` on macOS). With `--unittest` the driver does not start.

The driver stops the connections that the app makes by itself (Pixhawk on USB, UDP 14550) and writes only to the vehicle on
the test link: a real vehicle next to the computer is never touched. It also turns the video off, for this run only: the
settings keep the video source.

The driver can command a vehicle, so it is compiled only with `DRONEHUB_TEST_DRIVER=ON`, refused in a stable build, opens no
port, and `tools/check-no-test-driver.sh` looks for it in every package that `build.yml` and `android.yml` make.

## What PX4 1.18.0 does in another way

- Parameters: other names; integers are int32 and travel as their bytes in the float field, so also values that a float
  cannot hold must arrive exactly (`UXRCE_DDS_AG_IP`). They are sent one by one, not as a file. A parameter is listed only
  when some module has asked for it, so the first mission makes three more appear. `CAL_BARO0_OFF` changes by itself.
- Mission: `DO_SET_SERVO`, `CONDITION_YAW` and `NAV_LOITER_TURNS` are refused (scenario `mission-refused`); the other
  scenarios have other commands there.
  Home is not an item, so the items count from 0 and not from 1.
- A geofence of one circle in place of a polygon stays. There is no `FENCE_TOTAL`.
- It asks again for an item every 250 ms, for 5 s.
- Arming: PX4 reports its checks all the time, so the app does not offer to arm, and the status menu has the reason. ArduCopter
  is asked and refuses; the reason comes as a message.
- The link is lost: PX4 waits 10 s (`COM_DL_LOSS_T`), holds for 5 s and returns; ArduCopter returns after 5 s
  (`FS_GCS_TIMEOUT`). Both do nothing by default (`NAV_DLL_ACT`, `FS_GCS_ENABLE`). When the link is back, PX4 sends again the
  events that the app has missed, so the user reads about the loss; ArduCopter does not repeat its message.
- Mission: a waypoint counts as reached 10 m from it, in ArduCopter 2 m; an item can have its own radius only in PX4. ArduCopter
  never reports the landing as reached. On short legs PX4 climbs up to 4.6 m above the height of the mission: in its log the
  mission stays at 10 m and the path that it plans itself does not.
- Messages that come twice or late (`mission-reorder`). ArduCopter answers the second copy of an item with `MISSION_ACK`: during
  the upload `MAV_MISSION_INVALID_SEQUENCE`, after it `MAV_MISSION_ERROR`, although it has the plan. PX4 says nothing
  during the upload, and afterwards accepts the last item again and answers others with `MAV_MISSION_ERROR`. It also ends a **download** when a request comes behind two newer ones or a second `MISSION_REQUEST_LIST` behind a request, with `MAV_MISSION_ERROR` and
  `WPM: REJ. CMD: Req. WP was unexpected` in its log.
- After a flight PX4 keeps what it has learned about its sensors, ArduCopter the throttle for hovering.

## Found with these scenarios

- The app crashed when it was closed while the vehicle had a geofence with a polygon. The vehicle was to be deleted 20 ms
  after its link, but the event loop had ended by then: it outlived the application, which the polygon uses in its
  destructor. Vehicles are now deleted before (`custom/patches/MultiVehicleManager-delete-vehicles-at-exit.patch`).
- ArduCopter 4.7.3 loses a small geofence. When a geofence with a polygon is replaced by one with fewer than 3 points in
  all (one circle, for example), the vehicle accepts it and then erases it: `write_fence()` sets `FENCE_TOTAL` to 0, and
  `AC_PolyFence_loader::update()` takes that for an old ground station that clears the fence. The app said "uploaded".
  Now it reads the geofence back and warns (`custom/patches/GeoFence-read-back-after-upload.patch`); the second upload
  goes through, because the vehicle has nothing left to erase. Scenario `fence-erased` checks both. In the other
  scenarios a circle comes together with a polygon. When a new ArduCopter no longer erases it, `fence-erased` fails at
  "should be reported": then the scenario has to change, not the app.
- A geofence can also go later (another ground station, `fence-lost-later`), and arming with the RC transmitter goes past
  the app. So the app compares by itself when `FENCE_TOTAL` changes and when the vehicle arms, and on the ground it
  asks every 30 s for the number of items (`custom/src/FenceCheck`): one circle goes without a change of
  `FENCE_TOTAL`. A difference stays in the health indicator of the Fly view and in the arming dialog. It only warns:
  arming is neither blocked nor delayed.
- Limits: ArduCopter 4.7.3 sends no `fence_id`, so a change that keeps the number of items is seen only when arming; only the active vehicle is checked.
- PX4 counts from 0, the Plan view from 1: when PX4 refused an item, the app named the one before it
  (`custom/patches/PlanManager-refused-item-number.patch`, scenario `mission-refused`).
- When the parameter metadata of PX4 does not arrive, the app uses its own, where `RCn_REV` are float and not int32. It
  then took no confirmation for the right one: the vehicle had the value, the app said "not confirmed"
  (`custom/patches/ParameterManager-confirm-in-vehicle-type.patch`, scenario `params-loss`).
- `MISSION_ACK` names only the part of the plan, not the transfer. The app took each one for the answer to what it was doing. When
  ArduCopter's error for a repeated item overtook the "accepted", it said that nothing was uploaded, and did not send the geofence
  and the rally points. `link.log` of `mission-reorder`:
  ```
  to vehicle MISSION_ITEM_INT:mission:15 (100 ms)
  to vehicle MISSION_ITEM_INT:mission:15 (100 ms)
  to app     MISSION_ACK:mission result 1 overtaken (79 ms)
  to app     MISSION_ACK:mission result 0 overtaken (87 ms)
  ```
  A late "accepted" of an upload ended the next download with an error, and one request that came late on PX4 did, too. Now
  the app waits after such an error for another answer (without one it is an error as before), ignores an old "accepted", and
  reads again when PX4 breaks off, 0.25 s later so that old requests do not end that, too, at most 10 times. A third error in a row at the same
  item that has never come (two can be an accident of a bad link, #217), or two attempts in a row to begin that only an error has answered, are a refusal: the user hears of it (`custom/patches/PlanManager-repeated-and-late-ack.patch`, test `VehicleAnswerTest`).
- When the last `MISSION_ACK` of an upload was lost the app said that the mission was not uploaded, and did not send the geofence and
  the rally points. The vehicle had the mission. Now the app reads the part back, compares it, and says "uploaded" when it is there.
  When it cannot be read the app says that it does not know (scenario `mission-ack-lost`, test `VehicleAnswerTest`). Compared is
  every item with its command, frame and all values. ArduPilot does not keep some values (the yaw of a waypoint): such a plan is
  not the one that was sent, so without the answer it is an error.
- Upload twice, and a late "accepted" of the first upload could arrive after the last item of the second: the app said "uploaded" when
  the vehicle had refused that item. The message does not say which upload it is about. Now, from the second upload on, the app asks
  the vehicle for its number of items after an "accepted" and says "uploaded" only when it is the right one (test `VehicleAnswerTest`).
  An old plan with the same number of items cannot be told apart this way.
- After the first part of a plan that failed the app did not send the others, and no check said so. Now it sends all three, tells the
  errors in one message, and the Plan view, the Fly view and the arm dialog say that the plan in the vehicle is incomplete, and what is
  missing, until an upload brings all of it (`PlanUploadTest`, scenarios `mission-refused`, `mission-never-arrives`, `fence-erased`).
- The head-up display wrote "m" and "m/s" behind every number, also when the user has feet and miles: at 10 m it said "32.9 m"
  (`FlyViewCustomLayer.qml`, test `HudUnitsUITest`, scenario `takeoff-feet`).
