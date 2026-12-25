# Contributing

Thank you for your interest. You can write in English or Georgian. / შეგიძლია ქართულად მოგვწერო.

## Ways to help

- **Fly and report.** Say which aircraft, autopilot and firmware version, what you did, what you expected and what happened.
  A telemetry log or a screenshot helps. Logs contain the places where you flew: remove or shorten them if that is private.
- **Test on Windows, Linux and Android.** These get the least testing.
- **Translate.** `translations/qgc_ka.ts` holds the Georgian texts. Names of flight modes and acronyms such as GPS and EKF stay English.
- **Write code.** Small fixes: open a pull request. For larger changes, open an issue first so we can agree on the approach.

## Rules for code

1. Do not edit `qgroundcontrol/`. It is a clone and not part of this repository. Changes go to `custom/src`, a QML file in
   `custom/res/Custom`, or, when small, a patch in `custom/patches`.
2. Look first whether QGroundControl does it already.
3. Commands that move the aircraft or change it (arming, flight mode, mission upload, parameters) need a confirmation by the
   pilot and must handle a missing or negative answer from the vehicle.
4. Say in the pull request what you tested: the PX4 or ArduPilot simulator, or a real vehicle. ArduPilot and PX4 differ, so name which one.
5. New texts in the interface need a Georgian translation. Without one, say so and we will add it.

[Building from source](docs/BUILDING.md) explains the build and the checks. Contributions are published under the [GPLv3](LICENSE).
