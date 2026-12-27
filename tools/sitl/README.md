# Scenarios against a real autopilot

What the app must achieve in the vehicle, written without a word about QGroundControl. The same scenarios are meant to
judge another engine later: it only has to answer the commands below.

```
run.py ── commands on stdin ──> app <── UDP ──> proxy.py (loses messages) <── UDP ──> ArduCopter (SITL)
   └──────────── reads the vehicle on a link of its own, before and after ────────────────────┘
```

```bash
cmake ... -DDRONEHUB_TEST_DRIVER=ON      # see .github/workflows/sitl.yml
tools/sitl/run.py qgroundcontrol/build/Release/DroneHubGCS [params-loss ...]
```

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

A scenario asks for a result, not for the packets of QGroundControl: other timeouts and another number of retries are fine.
Checked are

- what the app reports as written is in the vehicle, exactly; what never arrived is reported as not written;
- nothing else has changed, except what the autopilot changes itself or what follows from connecting. `may_change`: names
  that may get any value (the gyro calibration at start); `may_become`: one change and no other (`MIS_TOTAL` from 0 to 1,
  when home becomes mission item 0). The comparison waits until the vehicle has a home, not for a fixed time;
- the app sends no other parameter, in no step, also not while it connects;
- no parameter is sent more than 10 times.

## Scenarios (`scenarios/*.json`)

`steps` run in order. `loss` holds for one step: `rate` is the part of the `messages` whose **first** transmission is
lost; `seed` chooses which. The choice depends on the content and not on time, so every run loses the same ones
(`lost.json`). `always` lists messages that never arrive, as `PARAM_SET:<name>`.

## Commands (`custom/test/driver`)

One JSON object per line on stdin; one answer per line on stdout, after `DRIVER `. The first line comes by itself: `{"ready": ...}`.

| Command | Answer when it is done |
|---|---|
| `{"cmd":"connect","udp_port":14560}` | `{"ok":true,"params":1359}`: vehicle found, all parameters read |
| `{"cmd":"set_params","values":{"WP_ACC":2.75}}` | `{"ok":…,"written":[…],"not_written":[…],"message":…}`; values as the vehicle holds them |
| `{"cmd":"quit"}` | `{"ok":true}`, then the app ends |

A command that cannot be done: `{"ok":false,"error":…}`. The end of stdin ends the app.

The driver stops the connections that the app makes by itself (Pixhawk on USB, UDP 14550) and writes only to the vehicle on
the test link: a real vehicle next to the computer is never touched.

The driver can command a vehicle, so it is compiled only with `DRONEHUB_TEST_DRIVER=ON`, refused in a stable build, opens no
port, and `tools/check-no-test-driver.sh` looks for it in every package that `build.yml` and `android.yml` make.
