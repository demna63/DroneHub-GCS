# The link of the engine with a real autopilot

`run_link.py` drives `dh-engine` as `tools/sitl/run.py` drives the app, with the same simulators, versions and proxy
(`tools/sitl` is imported, not copied).

```bash
engine/test/sitl/run_link.py engine/build/dh-engine --arducopter ardupilot/build/sitl/bin/arducopter [--instance 7] [link-cut ...]
```

| Scenario | What must hold |
|---|---|
| `link-found` | the vehicle is found once, with the type and mode that it says on another link; a request is answered; nothing but the heartbeat and the request is sent |
| `link-connect` | the `connect` of the app: when it answers, the parameters and the plan are read. Until the engine could read a plan, `link-found` expected that it is refused |
| `link-heartbeat` | once a second from 255/190, and nothing else |
| `link-delay` | 300 to 400 ms each way: the vehicle is not lost, a request is answered |
| `link-disorder` | messages that come twice or behind later ones are counted once and none as lost |
| `link-cut` | lost 3.5 s after the last message (the last heartbeat is up to 1.3 s older), back within 5 s as the same vehicle; after 6 s and after 13 s without a link |
| `link-one-way` | only the way from the vehicle breaks, for 31 s: the heartbeat goes on, and the vehicle still answers a command |
| `link-tcp`, `link-serial` | the same vehicle over TCP and over a serial port (a pseudo terminal behind a bridge): nothing lost; unplugged is noticed at once, plugged in again it is back within 5 s |
| `link-forwarded` | PX4 on two MAVLink channels with forwarding, a port of the engine for each: our own heartbeat comes back on the other one and is not taken for another ground station ([#201](https://github.com/demna63/DroneHub-GCS/issues/201)); one that has our id is still found; the vehicle is found once and answers |
| `link-forwarded-one-port` | the same with both channels on one port; that the vehicle counts as two there is not judged ([#155](https://github.com/demna63/DroneHub-GCS/issues/155)) |
| `link-loss-per-way` | PX4 on two channels on one port: nothing lost is 0 % on both; when one way loses 3 of 10, exactly these are counted there, and none on the other one ([#155](https://github.com/demna63/DroneHub-GCS/issues/155)) |
| `link-two-ports` | one vehicle on two ports of the engine: found once and never taken for two, though it is asked on both; when the way that is used dies, the other one takes its place, and stays when the first one is back |
| `link-not-heard` | one vehicle on two ports, and only the way to it dies on the one that is used: within 6 s the other one is used and a request is answered, though the heartbeat goes on on both; not back by itself ([#200](https://github.com/demna63/DroneHub-GCS/issues/200)) |
| `link-not-heard-after-silence` | the same, after both ways were silent for so long that the engine does not know who is there: the number from before is enough to take the other way ([#232](https://github.com/demna63/DroneHub-GCS/issues/232)) |
| `link-two-vehicles` | two vehicles with one id, a port for each: `SameIdOnLink` within 10 s, and every command is refused, also while the first one is gone ([#199](https://github.com/demna63/DroneHub-GCS/issues/199)). In simulation both have the same number of the hardware, so this is about their clocks. The second one takes the next instance |
| `link-two-addresses` | one vehicle that a router sends to one port from two addresses, the second one 100 to 300 ms late and without 3 of 10 messages: found once and never taken for two, each command goes to it once; 6 s after either way is gone commands go over the other one, and no event is said. ArduPilot is asked for telemetry first: with one message a second it still counts as two ([#155](https://github.com/demna63/DroneHub-GCS/issues/155)) |
| `link-two-vehicles-one-port` | the other side of it: two vehicles with one id on one port, each from its own address: `SameIdOnLink` within 10 s, and for 30 s every command is refused and none reaches either of them; the same when both fall silent for 8 s and come back ([#304](https://github.com/demna63/DroneHub-GCS/issues/304)). When only one comes back, it gets commands after 5 s |

Writing is checked by the scenarios of the app, with the same judge: `tools/sitl/run.py engine/build/dh-engine params-clean
params-loss params-dup params-never-arrives params-delay`. What the engine does in another way stands there in `with`.

`run_params.py`, with the same arguments, checks the parameters. Every value is compared with what pymavlink reads on a link of
its own, before and after; one that is another then changes by itself.

| Scenario | What must hold |
|---|---|
| `params-read` | all of them, with one list and one question after it; one is read by its name; one that does not exist is refused |
| `params-list-lost` | the first request for the list is lost: asked for again, and the list is complete |
| `params-lost` | every tenth value and every tenth request for a single one is lost the first time: only what is missing is read again |
| `params-one-missing` | one never comes: the engine says that one is missing and has all others; read again without the loss, it is complete |
| `params-back` | the link is gone for 6 s and a parameter changes meanwhile: the vehicle that comes back says by the number of its hardware that it is the same, and its list is read once more, and right |
| `params-back-same` | PX4: the same, but nothing changes, or only one that its hash does not cover: the list is not read again, only those that the hash does not cover, and all are right ([#182](https://github.com/demna63/DroneHub-GCS/issues/182)) |
| `params-refused` | an unknown name, a fraction or a number too large for a whole parameter, NaN: refused with the reason, and no `PARAM_SET` is sent, also not for what stands beside it and is right |
| `params-unlisted` | PX4: a file has parameters that are not in the list of the vehicle: each is read by its name first, written, confirmed and called `unlisted`. No answer, a value that it cannot hold or another one than shown, or the vehicle is armed: refused with the reason, and no `PARAM_SET` is sent |
| `params-bad-link` | a fifth of the parameters and of the questions is lost, a third comes twice, all 0.3 s late and out of order: every parameter is there, and right |
| `params-cut` | the link is gone in the middle of the list: said, and afterwards only the missing ones are read. Then the whole list once, because what had come before may be old |
| `params-cut-change` | as `params-cut`, and another station changes one that had come already: the old value is never called right ([#183](https://github.com/demna63/DroneHub-GCS/issues/183)) |
| `params-cut-volatile` | PX4: the same with one that its hash does not cover (#183) |
| `params-armed` | the list is being read again by itself after a loss, and the vehicle is armed: nothing more is asked for, the old list stays. After it is disarmed the list is read from the beginning, and is right |
| `params-in-flight` | the vehicle hovers, is lost for 6 s and is back in flight: a gain of its rate controller is read by its name and written, and no list is asked for. Another one that a second station has changed meanwhile is not written: the engine has the new value then, and writes it once that one was shown. The list is read after the landing |
| `params-in-flight-unknown` | the same, but the first five answers to who it is are lost: nothing is written before it has said so, the engine asks on, and then the gain is written |
| `params-cut-write` | the vehicle takes a value and its answer does not come: `unknown`, never written again, and read when the link is back |
| `params-other-station` | another ground station writes: the engine has the value within 2 s, and says `ParamChanged` once |
| `params-count` | ArduCopter: `BTN_ENABLE` is switched on when the list is past it. Not complete before the new ones are there |
| `params-cache` | PX4, with a new process of the engine each time: nothing has changed, or only one that the hash does not cover: the list is not read, and is right. One that the hash covers has changed, or the file is damaged: the whole list |
| `params-cache-restart` | PX4 is switched off and on twice. It changes its list itself after the first start: read whole. After the second time the list is not read again, and is right |
| `params-before-arm` | another station changes a parameter and the engine does not hear of it: `check_params_before_arm` finds it (ArduCopter: by its name; PX4: by the hash, and then the list is read), the list is right, and it has to be confirmed. No answer: not ok, with the name ([#178](https://github.com/demna63/DroneHub-GCS/issues/178)) |
| `params-switched` | the vehicle has more parameters than before (ArduCopter: `BTN_ENABLE`; PX4: after its first mission) and one is written: the list is read again by itself, and is right |

`run_mission.py`, with the same arguments, checks the plan: mission, geofence and rally points.

| Scenario | What must hold |
|---|---|
| `mission-read` | another ground station has uploaded all three parts: `connect` and `download_mission` give exactly what pymavlink reads on a link of its own, with every item asked for once. Nothing that writes is sent, and the vehicle has the same plan afterwards |
| `mission-again` | what was read, with `DO_JUMP`, is uploaded again: the vehicle has the same items as before. ArduPilot gives a command without a position back in frame 0, and it is sent in frame 2 |
| `mission-parts` | the mission alone is uploaded: the geofence and the rally points stay in the vehicle as they were. The rally points alone are read, and nothing is asked about the others. The geofence alone, empty: erased, and the others stay |
| `mission-values` | the vehicle changes values without a word (ArduCopter: yaw, a fraction of the hold, 300 turns; PX4: the pitch of the takeoff): uploaded, every change is said, and `download_mission` has what the vehicle has |
| `mission-wrong-part` | a fence with two points, a NaN: refused with the reason, and nothing at all is sent |
| `mission-while-flying` | the vehicle flies its mission (another station has started it): another one is refused in this mode and in another one, nothing is sent, and the mission goes on |
| `mission-cut` | the link is gone after 5 items: unknown. When it is back the plan is only read: ArduCopter has a mixture (`untrusted` until the next upload), PX4 the old one |
| `mission-mark-kept` | the program is killed after 5 items: the next one with the same `--state` says the same as in `mission-cut`; one with an empty folder says `unverified` |
| `mission-late-count` | a copy of `MISSION_COUNT` comes after the end and opens the upload again: the vehicle gets the same items, and the plan can be read at once |
| `mission-before-arm` | `check_before_arm` is good after an upload. PX4 lists three more names by its check of the first plan: the scenario waits until the vehicle has calibrated its barometer (30 s at most) and until it has them (20 s), and they need not be confirmed. Another station changes a parameter and the engine does not hear of it: it has to be confirmed. Then another station uploads a plan: not good. On PX4 `CAL_BARO0_OFF` may change too, because it calibrates by itself, and then that has to be confirmed |

`run_commands.py`, with the same arguments, checks how the engine arms, disarms and changes the mode. It starts `dh-engine
--allow-commands`. Another ground station on a link of its own reads what has really happened and makes the takeoffs: every answer of
the engine is compared with it, `sent` with what the proxy has seen, and to arm may be sent only once.

| Scenario | What must hold |
|---|---|
| `arm-disarm` | arm, disarm, and disarm once more: done, each sent once |
| `arm-reason` | the battery is under its limit (ArduCopter), there are no satellites (PX4): refused with the reason of the vehicle |
| `arm-lost` | the order to arm is lost: `unknown`, never sent again. The user can arm again only when the first one cannot arrive any more |
| `arm-ack-lost` | only the answers are lost: done, because the heartbeat shows it |
| `arm-in-progress` | the answer comes 1 s and 4 s after an `IN_PROGRESS` (made up by the proxy): sent once. After the first arming PX4 has changed `COM_FLIGHT_UUID` and `EKF2_SENS_EN` by itself: if the engine waits because of that, exactly these are agreed to; any other change is an error |
| `arm-late-copy` | a copy of the order to arm comes after the vehicle is disarmed: `ArmedAgain`, and nothing is sent |
| `mode-all` | every mode, disarmed and armed on the ground: what the engine says is what the other station sees, and a refusal has a reason |
| `mode-refused` | in the air, to a mission that is not there: refused with the reason, and the vehicle stays where it is |
| `mode-newer` | RTL is lost, and the user wants to hold before it is repeated: RTL is not sent any more |
| `rtl-lost-once` | in the air, the first order is lost: done with the second one |
| `land-never-arrives` | in the air, no order arrives: said after 5, and the next one of the user works |
| `disarm-in-air` | refused with a reason, and the vehicle stays in the air |
| `commands-bad-link` | a quarter is lost, two of five come twice, late and out of order, 3 seeds: nothing untrue is said. To arm a PX4 may take up to 65 s here, but more than 30 s only when it was the reading of its parameters |
| `commands-cut` | the link is gone with the order, once after it has arrived and once before: `unknown`, and nothing is sent by itself when it is back |
| `commands-other-station` | another station arms and changes the mode: said, with `by: other`. When it does what our own lost order wants, that one is done |

How much is lost is checked only in the unit tests: the proxy loses the first transmission of a message, not a share of all.

CI runs all of them also with ASan + UBSan. `check_logs.py <work>` then looks for a sanitizer in every `app.log`, where the
stderr of the program goes: it also fails when the scenario itself has passed.

A sandbox may refuse pseudo terminals (`out of pty devices`): then `link-serial` and `tst_serial` must run outside of it.

## Commands of `dh-engine`

`dh-engine --state DIR` keeps there what is known about uploads, a file for each vehicle. The folder belongs to one program at a time.
Without it that ends with the program.

One JSON object per line on stdin, one answer per line on stdout after `DRIVER `. The first line comes by itself.

| Command | Answer |
|---|---|
| `{"cmd":"connect_link","udp_port":14560}` | `{"ok":true,"link":1}`: the port is open. The vehicle comes in `state`. Instead of `udp_port`: `"tcp_port":5760` (and `"host"`), or `"serial":"/dev/cu.usbserial-1"` (and `"baud"`, 57600) |
| `{"cmd":"state"}` | `time`, `vehicles`, and all `events` since the start with their times |
| `{"cmd":"request_message","system":1,"message":148}` | `ok` when the vehicle has sent that message, within 5 s |
| `{"cmd":"connect","udp_port":14560,"units":"metric"}` | as `connect_params`, and then the plan is read too: `{"ok":true,"params":1370}`, or `error` with the parts that are not complete. The units change nothing here |
| `{"cmd":"download_mission"}` | read from the vehicle now, as in `tools/sitl/README.md`, and `autocontinue`. The home position of ArduPilot is item 0. A part that could not be read is empty, and `message` says why. NaN is `null`. With `"system":1`: of this vehicle, otherwise of the first one. With `"parts":["rally"]`: only these are read, and are in the answer |
| `{"cmd":"upload_mission","home":[…],"mission":[…],"fence":{…},"rally":[…]}` | as in `tools/sitl/README.md`: `ok`, `uploaded`, `not_uploaded`, `message` (`part: why`), `warning`; and `has` for each part: what is in the vehicle now (`new`, `old`, `mixed`, `empty`, `unknown`), `causes`: of each part that is not uploaded, as `cause` in `mission_state`, `changed`: the values that the vehicle has changed. `command` and `frame` are numbers, `null` in `params` is NaN. With `"parts":["mission"]`: only these are sent, and the others stay in the vehicle |
| `{"cmd":"check_before_arm","system":1}` | the parameters and then the plan. `ok`: both are good. `message`: what is wrong with either. `confirm`: of the parameters, somebody has to agree before it is armed. `params`: the answer of `check_params_before_arm`. `warnings`: of the plan. ArduPilot's plan is read again, PX4's only when it has not said its ids, when one of them is 0 (it has none for an empty part) or is another one. It does not arm |
| `{"cmd":"confirm_gone","system":1,"part":"fence"}` | the user has read the warning `gone`, and it is right that this part is not in the vehicle any more. `ok` is false, with `error`, when it is not gone |
| `{"cmd":"mission_state","system":1}` | for `mission`, `fence` and `rally`: `state` (`none`, `loading`, `complete`, `incomplete`), `why`, `cause` (`null`, or `reason`, `item` and `result`: the same for a program), `count` (without the home position), `id` (PX4), `requests`, `trusted`, `progress` (0 to 1, of the last transfer). `current`: `item`, `total`. `warnings`: `kind` (`foreign-items`, `slow-link`, `changed`, `changes-unknown`, `untrusted`, `gone`, `unverified`, `recheck-failed`, `starts-in-the-middle`), `part`, `text`; they stay as long as their reason |
| `{"cmd":"connect_params","udp_port":14560}` | as `connect_link`, and then `{"ok":true,"params":1370}`: a vehicle is there and all its parameters are read. `{"ok":false,"error":…,"params":1369,"missing":1}`: some are not. With `warning`: read while the vehicle was still starting, what it changes meanwhile may be missing |
| `{"cmd":"refresh_params","system":1}` | the same answer, for a vehicle that is there |
| both with `"cache":"DIR"` | the parameters of a PX4 are kept in this folder, and taken from there when its hash is the same |
| `{"cmd":"params"}` | `{"ok":true,"values":{"WP_ACC":2.5,…}}`; `ok` is false, with `error`, when they are not complete: `whole` in `params_state` says whether it is a part. `warning` as in `connect_params` |
| `{"cmd":"params_state","system":1}` | `state` (`none`, `loading`, `complete`, `incomplete`, `outdated`), `why`, `whole`, `known`, `count`, `missing` (indexes), `hash` (PX4), `requests`, `from_cache`. `whole`: `params` has all names. With `incomplete` they are from before, with the values that have come since |
| `{"cmd":"set_params","system":1,"values":{"WP_ACC":2.75}}` | written in this order, to this vehicle and to no other. The answer is as in `tools/sitl/README.md`, and `why`: `old_value`, `other_value`, `refused`, `unknown` (the vehicle does not answer: it may have either value), or `not_sent` for the one because of which nothing was sent. With `"shown":{"WP_ACC":2.5}` it is written only when the vehicle has that value, and then also in flight after a loss |
| `{"cmd":"close_messages"}` | `{"ok":true}`: it has no window with messages |
| `{"cmd":"read_param","system":1,"name":"WP_ACC"}` | `{"ok":true,"value":2.5,"type":9,"exact":true}`: asked from the vehicle now. `exact` is false when a float has rounded the number |
| `{"cmd":"check_params_before_arm","system":1}` | has the vehicle the values that the engine has? `ok`: it has answered. `changed` (`name`, `before`, `value`): some were others, or are new (`before` is null). `confirm`: somebody has to agree before it is armed; not when there are only new ones, unless one of them is important (failsafe, battery, fence, return). Not `ok`: `error`, and `not_checked` with the names. `absent`: this vehicle does not have them. Nothing is armed by it |
| `{"cmd":"quit"}` | `ok`; the program ends with 0 |

The end of a load also comes as an event: `ParamsComplete`, `ParamsIncomplete`; `ParamsOutdated` when it may be another vehicle, when
nobody knows whether something was written, when the list was cut while it was read, or when the same one was lost, has started or has another number of parameters now: these
lists are read again by themselves, but not while the vehicle is armed. `ParamChanged` has the name as `text`, `before` and `value`: another ground station or the vehicle
itself has changed it. After a loss `ParamsIncomplete` is not the end: the list goes on when the vehicle is back.

`MissionComplete` and `MissionIncomplete` are the end of a reading of the plan, of all three parts together. `MissionUploaded` is the end of an upload, whatever has
become of it: `text` says what is not uploaded.
