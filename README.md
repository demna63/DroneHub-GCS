<p align="center">
  <img src="docs/images/social-preview.jpg" alt="DroneHub GCS: a survey mission in flight" width="860">
</p>

<p align="center">
  <a href="https://github.com/demna63/DroneHub-GCS/releases/latest"><img src="https://img.shields.io/github/v/release/demna63/DroneHub-GCS?label=download&color=0F7F79" alt="Latest release"></a>
  <a href="https://github.com/demna63/DroneHub-GCS/actions/workflows/checks.yml"><img src="https://github.com/demna63/DroneHub-GCS/actions/workflows/checks.yml/badge.svg?branch=master" alt="Checks"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPLv3-blue.svg" alt="License: GPLv3"></a>
</p>

<p align="center"><b>English</b> · <a href="README.ka.md">ქართული</a></p>

# DroneHub GCS

A ground control station for **PX4** and **ArduPilot** drones, on macOS, Windows, Linux and Android.
It is built on [QGroundControl](https://github.com/mavlink/qgroundcontrol) 5.1 and made by
[DroneHub Georgia](https://dronehub.ge). The interface is available in Georgian and English.

**[Download the latest version](https://github.com/demna63/DroneHub-GCS/releases/latest)** · [What changed](CHANGELOG.md) · [Report a problem](https://github.com/demna63/DroneHub-GCS/issues/new/choose)

## What it adds to QGroundControl

**Flying**
- A compact flight display with the functions around it. A dimmed function says why it is not available.
- Battery warnings from the app itself at 25, 10, 5 and 1 %, even when the failsafe of the vehicle is off.
  Arming, takeoff and mission start are blocked on an empty battery.
- Start and Continue Mission never appear by themselves, and Pause sends no altitude unless you choose one.
- A panel for engineers: motor outputs, power, EKF, vibration and link.

**Planning**
- Checks before the upload: waypoints, home and rally points outside the geofence, rally points that are too low.
- A height chart with the terrain, also for the South Caucasus, where QGroundControl's elevation server has gaps.
- The mission and its waypoints in the 3D view.

**Setting up**
- Changes wait in a list until you press "Write to vehicle", and the vehicle confirms every one. Calibration, motor tests
  and the full parameter list still act at once.
- Voltage limits on a scale beside the present voltage, a motor test with a picture of the frame, one search for everything.

**Connecting**
- Telemetry as Cursor on Target (ATAK) or JSON.
- An optional [Claude](https://claude.ai) connection that can read the vehicle's state and suggest parameters or a mission
  draft. It is off by default and cannot arm, fly or write to the vehicle.

## Screenshots

| Planning a survey that follows the terrain | Battery limits |
|---|---|
| ![Plan view with a survey and its height chart](docs/images/plan.jpg) | ![Power page with a voltage scale](docs/images/setup.jpg) |

| In flight | The same view in Georgian |
|---|---|
| ![Fly view during a mission](docs/images/fly.jpg) | ![Fly view in Georgian](docs/images/fly-ka.jpg) |

<sub>Simulated flights (ArduCopter SITL) near Stepantsminda, Georgia. Map imagery: Esri, Maxar, Earthstar Geographics and the GIS User Community.</sub>

## Install

Get the file for your system from the [latest release](https://github.com/demna63/DroneHub-GCS/releases/latest).

| System | File | How |
|---|---|---|
| macOS 13 or later | `DroneHubGCS.dmg` | Drag the app to Applications. At the first start: System Settings → Privacy & Security → **Open Anyway** |
| Windows | `DroneHubGCS-installer-AMD64.exe` | Run it. In the SmartScreen window: **More info → Run anyway** |
| Linux (built on Ubuntu 24.04) | `DroneHubGCS_*_amd64.deb` | `sudo apt install ./DroneHubGCS_*_amd64.deb` |
| Android 9 or later, arm64 | `DroneHubGCS-arm64-v8a.apk` | Allow installs from this source, then open the file |

The installers are not signed with a developer certificate yet, which is why macOS and Windows ask. Download them only from this page.

The app starts in Georgian. To change it: the gear in the left strip (**ოფციები**), then **ენა / Language**, and restart.

## Status

The app is under active development. New versions are tested mainly in the ArduCopter and PX4 simulators, less on real
aircraft. Before you fly with it, check your vehicle on the ground without propellers, keep a radio transmitter as a
backup and know your failsafe settings. You use the app at your own risk.

## Build and contribute

- [Building from source](docs/BUILDING.md)
- [How to contribute](CONTRIBUTING.md): code, translations, flight tests, bug reports
- [Reporting a security problem](SECURITY.md)
- [Operator guide (Georgian)](docs/OPERATOR_GUIDE_ka.md)

The QGroundControl sources stay outside this repository. Everything of ours is in `custom/`, `translations/` and `tools/`,
so new QGroundControl versions can be taken over.

## License

[GPLv3](LICENSE). QGroundControl is available under Apache 2.0 and GPLv3. This is an independent project, not affiliated
with or endorsed by the QGroundControl project, PX4, ArduPilot or the Dronecode Foundation.
