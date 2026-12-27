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

A scenario asks for a result, not for the packets of QGroundControl: other timeouts and another number of retries are fine.
Checked are

- what the app reports as written is in the vehicle, exactly; what never arrived is reported as not written;
- nothing else has changed (`may_change`: what the autopilot itself changes, or what follows from connecting);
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

The driver can command a vehicle, so it is compiled only with `DRONEHUB_TEST_DRIVER=ON`, refused in a stable build, opens no
port, and `tools/check-no-test-driver.sh` looks for it in every package that `build.yml` and `android.yml` make.
