# Changelog

All notable changes to DroneHub GCS are documented here.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

The release workflow (`.github/workflows/release.yml`) publishes the section that
matches the pushed tag (`v1.2.3` → the `## [1.2.3]` block) as the GitHub Release notes.

## [Unreleased]

## [1.4.4] - 2026-12-27

### Added
- When the connection closes while a vehicle is armed (cable, radio or TCP server gone), its last position, height and time stay on the map,
  with a card to copy the coordinates. Until now the vehicle vanished from the map at once.
- Settings > Video: the source of the video (UDP, RTSP, TCP, USB camera, off) can be chosen, and whether the video stops when the vehicle is disarmed.
  Both were hidden, and the source was always UDP h.264 on port 5600.

### Changed
- The value slider for heights and speeds has no inertia: the number stops with the finger. A short quick drag could run on from 3 m to 128 m.
- 3D View: buildings are downloaded when the view is opened, not at every connection. The request tells the map server where the vehicle is.

### Fixed
- 3D View: a camera that the pilot has moved stays where it is when the buildings arrive a few seconds later. It jumped back.
- "Comms Lost" is red. While the vehicle was in the air it had the calm color of "Flying".
- Connection to Claude: the message loss is that of the last seconds, as in the toolbar, not of the whole connection.
- Settings: no page scrolls sideways any more. In Georgian the PX4 log page was almost twice as wide as the window, with its switches out of sight;
  the same for Telemetry and NTRIP/RTK. Long texts wrap, and buttons go to the next line.
- PX4 log page: Georgian texts corrected; "Start Logging" read as signing in.
- Parameters in a narrow window: the Tools button was outside the window. The list of pages on the left also takes less of a narrow window.
- Settings search: a section that is switched off while it is open gives way to its whole page instead of an empty one.
- ArduPlane and ArduRover: errors in the log when the Flight Safety page opened.
- macOS builds: the shortcut in the repository opens the bundle that was built last, and the Desktop shortcut opens the installed release.

## [1.4.3] - 2026-12-26

### Added
- Video that stops for more than 2.5 seconds: a short message, the map returns to the main view, and a spoken warning while armed.
  The picture that comes back is reported, but does not take the main view by itself.

### Fixed
- The small video window opens when a stream starts, unless it was folded away by hand since the app was started.
- GeoTag preview says that nothing was written, and no longer warns about replaced files. The warning itself said "removed", files of the same name are replaced.
- After an interrupted mission the dialog explains why it resumes one waypoint before the one that the vehicle was flying to.
- The HUD shows the time of the last data beside the numbers while the link is lost.
- Screen readers say "Options", as on the screen, not "Settings"; the same for the other short names in the tool strip.
- GeoTag: the reason for a skipped picture is shown in full, and the output folder without a double slash.

## [1.4.2] - 2026-12-26

### Added
- Motor test: the page says whether the vehicle accepted the command, refused it or did not answer, and that nothing turns at 0 %.
- Radio page: live PWM numbers beside visible bars, the full width of the page, and the stick picture shows the real sticks
  between calibrations.
- Setup search finds Summary, Parameters and Firmware too, and says so when nothing has that name.

### Changed
- Upload and Download are off while the link is lost, and the plan view says why; Clear then empties the editor only. An upload that fails halfway stops there with one message
  instead of three. The result of an upload is shown larger and longer.
- Without a link the flight mode, the indicators and the numbers of the HUD are dimmed, with the time of the last data.
- Mission in the air: "Start Mission" until the mission has begun, "Continue Mission" after that.
- A flight that a return or the pilot ended early is no longer called a complete flight plan; the dialog names the waypoint it got to.
- More menu: ready-made commands for a gimbal, camera, gripper, parachute or relay are hidden when the vehicle says it has none.
- Changing a unit says what changes at once and what needs a restart.
- Lists scroll faster with a mouse wheel.
- 3D View: the buildings of the last place stay after the computer restarts.

### Fixed
- Screen readers (VoiceOver) and automation tools found an empty window; they now see the buttons and texts of the app.
- "Update return to home position based on device location" sends only a position with an altitude and an error of at most 10 m. A computer without GPS
  could move the home of the vehicle to a guess from the network.
- PID tuning chart: a new chart starts at zero instead of showing empty time before it, and in a narrow window the
  chart gets half of the page; its newest seconds were cut off on the right.

## [1.4.1] - 2026-12-25

### Changed
- PID tuning (PX4 and ArduPilot): a gain no longer goes to the vehicle while its slider moves. Changes wait in the
  list until "Write to vehicle", like on every other setup page, also airmode, thrust curve, position control mode and
  "Restore From Clipboard".
- PX4 and ArduCopter: gains can be tried in flight. While the vehicle is armed the button must be held for a second, takes only
  controller gains, and at most double or half of the present value at a time; the value from before the flight can
  always be brought back in one step. Suggestions of Claude are never written while armed.
- ArduCopter: the "Tuning - Advanced" page opens in flight. Until now it was locked there, and its live chart with it.
- PID tuning page: compact rows, all gains of an axis in view; response and setpoint differ in brightness and pattern;
  the chart fits its scale to what is on the screen; airmode and thrust curve in one line.
- "Written and confirmed" goes away by itself after four seconds. A failure or a needed restart stays until closed.
- **DHGM plugin port is 8790 (was 14550, the number of the MAVLink UDP port).** A plugin that connects to 14550 needs the new
  number, or set 14550 again in Settings > Telemetry > DHGM. A taken port is now reported there in words.
- Plan: the mission list shows the numbers of the map; deleting an item asks first and its button is on the right.
- Plan: height chart starts with the climb at home and has the unit on the distance axis; survey area in hectares;
  a new survey starts with a small area.
- Plan to Fly: a reminder and a dot on the Plan button while the plan is neither saved nor uploaded; Fly opens on the map, not in 3D.
- Motor test: throttle from 0 to 100 %, a picture of the frame with the letters of the test and the motor numbers.
- Help page: DroneHub operator guide, problem reports and site first, then QGroundControl, PX4 and ArduPilot.
- Settings: on the ground the status shows "Disarmed" instead of the last mode with 0.0 m; shorter decimals.

### Added
- Plan: messages for the upload (progress, "The plan is in the vehicle", refused) and for an empty plan that still needs
  its takeoff. A plan that the vehicle refused stays marked for upload.
- Plan: an empty plan starts at the home position of the connected vehicle, and its flight time uses the vehicle's own
  mission speed (ArduCopter WP_SPD / WPNAV_SPEED, PX4 MPC_XY_CRUISE).
- Vibration page: wide scales with numbers, the limits 30 and 60 m/s² named, and what the clip count means.
- Vehicle health names what the warning is about.
- Functions around the HUD: Arm and Disarm, with the same slide to confirm. "Armed" in the toolbar is orange.
- Terrain heights where QGroundControl's server has none: Tbilisi, Rustavi, Armenia, Azerbaijan. The app then takes the
  height file of that square degree (about 10 MB) from terrain.ardupilot.org and keeps it, so it works offline later.
  The home altitude, the height profile and terrain following in surveys work there now.

### Fixed
- **Start Mission no longer comes up by itself.** It appeared after a landing, where holding the space bar would have
  sent the vehicle up again. It is among the functions around the HUD.
- The altitude slider of Takeoff was a narrow strip cut off at the window's edge.
- Mission progress ("WP 2 / 4") never showed. It does now, and says "Mission complete" when the vehicle reports it.
- The arc of functions folds away after takeoff and landing. Arm and Disarm are there, only the possible one, and no
  longer in the More panel.
- 3D View: the waypoints and the path of a mission were missing when it was loaded before the view was opened.
- Plan: a plan that is in no file is no longer dropped when the vehicle disconnects. It stays, counts as unsaved, and the
  app asks before another vehicle's plan replaces it.
- Search: BATT_MONITOR comes before BATT2_MONITOR and the other settings of the group.
- Plan: the template buttons no longer move when the home position is set.
- Flight Modes: "Active now" was the position of the switch, not the mode of the vehicle. It says "Switch position".
- Vehicle summary: Radio says that its signal is unknown when no signal strength comes; Flight Modes no longer shows the
  current mode as if it were part of the setup.
- Plan: the offline firmware and vehicle type always started as PX4 multirotor. They now follow Preferred Firmware and
  Preferred Vehicle.
- Plan: when the ground height is unknown the app says so instead of leaving 0.0 without a word. The hint for a new
  plan mentions Takeoff, and buttons that cannot be used yet look so.
- Settings: the chip that resets a value says "Default:" and is no longer cut off.
- ArduCopter "Tuning - Advanced": the chart never showed the setpoint, because the app did not ask for it.
- PID tuning with automatic flight mode switching: Start and Stop changed the flight mode of an armed vehicle at a
  touch. The button now names the mode and must be held for a second.
- The app could crash on exit when a link was still open at that moment, for example a UDP port without a vehicle.
- PX4 VTOL: the PID tuning page is a setup page like the others.
- Georgian: wrong words on the PID tuning pages ("gain" was "profit", "attitude" was "attitude towards someone").
- ArduPilot sensors page: button texts are not cut, the progress bar shows only during a calibration, calibrated sensors say so.
- Remote ID: a warning when Basic ID or Operator ID is broadcast but empty.
- 3D view: buildings come from two more OpenStreetMap servers when the first one fails.
- Warnings that filled the app log: NMEA port held by another copy of the app, pinch area, font sizes.
- Plan: the height chart marks the end of the takeoff with its altitude.
- Plan: a mission read before the vehicle had GPS takes its real home position instead of a made-up one near waypoint 2.
- Plan: Waypoint and Pattern work right after a plan is read from the vehicle or a file; new items go to the end of the flight,
  before a landing or return. Until now every tool was disabled there without a word.
- ArduCopter frame page: pictures for the classes that only had a question mark; long names are not cut.
- Vehicle health: the panel closes by itself after 20 seconds without the pointer.
- Plan: a survey without an area no longer breaks or hides the route around it, also when its settings change.
- Plan: the altitude slider ends at 120 m (was 121.92 m, 400 ft); stored defaults such as 100.23346 m are rounded once.
- 3D view: opens on the vehicle and its whole mission, tilted and clear of the panels, with a stem from every waypoint to the ground.
  Without a mission it opens over the vehicle, not over the middle of the building file; an arrow shows the vehicle where its model is too
  small to see; the white spot that looked like a vehicle was the reflection of a light and is gone.
- 3D view: the mission is drawn with lines and marks of a constant size on screen, also for ArduCopter. The takeoff has no coordinate there, and one such point hid the whole mission.
- 3D view: zoom works with a trackpad and is faster with a wheel.
- Fly: the line from home to the first waypoint also appears when the vehicle reports its home after the mission.
- Battery: the app warns by itself at 25, 10, 5 and 1 % while armed (voice and a card over every view with "Return…"), also when the failsafe of the vehicle is off. The card says so.
- Battery: arming, takeoff and mission start are blocked at 5 % and less, with the checklist in use below 40 % as it says, with the reason; Force Arm stays. Up to 25 % the confirmation warns.
- Checklist: "Radio Control" says "receiving" only with a known signal strength, and reports a missing receiver.
- Plan: after "Resume mission" it says that the vehicle has another mission, and offers Upload.
- GeoFence: Plan names the waypoints, the home and the rally points outside of it, and asks before the upload. A new fence fits around the route with 30 m to spare, the radius of a circle is a round number.
- Rally points start at the return altitude of the vehicle (upstream: 0 m), without a known one at the default altitude; one below 5 m is reported. The coordinate fields show all digits.
- Plan: the route of a survey or corridor stays on the map when another item is selected (upstream hides it). A new survey, corridor or structure scan starts beside home, the vehicle and the other areas; areas from 0.1 ha are in hectares.
- Plan: with a landing or return selected it says why nothing can be added.
- "Continue mission" is never offered by itself, like "Start mission": after a plain takeoff the space bar would have started the mission. It stays in the functions.
- Functions: a dimmed function says why it is not possible, on hover or on a tap.
- Log Viewer: the time axis covers the flight only (ArduPilot goes on writing single parameters afterwards), the start is that of the log and not of the autopilot, with the duration; the first flight mode has its name; the map has pictures for a flight on the spot.
- Onboard Logs: a single log can get a name; the date of ArduPilot logs says what it is, "Last written".
- Parameters: the description takes the rest of the window, two lines at most.
- Structure Scan says why the top layer is lower than the structure.
- Pause: no altitude is sent unless the pilot moves the altitude slider (it held the altitude from the moment when the slide opened and sent a climbing vehicle back down).
- Functions: every button keeps its place on the ground and in the air.
- Battery: a percentage that contradicts the voltage is reported in the card, the battery popup and the status light.
- Plan templates: the takeoff of a multirotor climbs to 20 m, not to the height of the scan.
- 3D view: the ground reaches 500 m around the home position, also when the building file covers less.
- Plan: the height chart waits for the altitude of home instead of starting with an axis from 0 m; no numbers for an empty plan.
- Terrain: a region that the elevation server lacks is asked for once, not at every start.
- Settings: App Log Viewer takes the whole width, a cut cell shows its text under the pointer; a baud rate in the NMEA UDP
  port field is pointed out.

## [1.4.0] - 2026-12-24

### Added
- Connection to Claude (Application Settings > Claude, off by default): an extension for the Claude desktop app
  lets Claude read the vehicle's state, parameters, telemetry, messages, mission and list of logs, for example to
  say why the vehicle does not arm. It works only on the same computer and under the same user account, through a
  local socket, not a network port. Claude cannot arm or fly. Every question is listed on the page and in a log file.
- Claude can suggest parameter values. They join the list of changes, marked "Claude" and with its reason, and only
  "Write to vehicle" sends them. A suggestion never replaces a change that you prepared, and the button waits a
  moment after the list has changed.
- Claude can draft a multirotor mission: takeoff, waypoints, end. The draft waits until you open it in Plan View, where
  you check it and upload it as usual. The geofence and rally points of the open plan stay.
- Safety, Failsafes, Logging and Tuning pages of the vehicle setup (PX4 and ArduPilot): the rows of the Power page,
  full names of the choices, and one way to change a value: it waits in the list until "Write to vehicle".
- Plan View: a toolbar like the one of the Fly View, with the D mark and the search, and a line on the map that says
  what to do while the tools are dimmed.
- Log Viewer: says what to open instead of showing empty panels.
- Vehicle setup: Flight Modes, ESC, Servo Outputs, Gimbal and the AutoTune switch (ArduPilot), Flight Modes, Flight
  Behavior and Actuators (PX4), the AUX channels of Radio and the switch of Scripting: changes wait in the list until
  "Write to vehicle" there too. Calibrations, motor tests, sensor orientation, PID tuning, the full parameter list and
  the Airspeed, Follow, Lights, helicopter and submarine pages still act at once.
- Flight Modes: the mode of the switch position in use and the switches that are on are marked.

### Fixed
- Parameters: a small change could be dropped without a word: one flag of a large bitmask (LOG_BITMASK), one count of a
  large number, a small step of a small gain. Values are now compared as the vehicle stores them.
- Parameters: values are shown with all their digits. 0.0036 looked like 0.004, and "Save" in the parameter editor,
  "Restore From Clipboard" on the PID page or only leaving a number field wrote the rounded value to the vehicle.
- PID Tuning: a gain outside the range of its slider is shown as it is, not cut to the end of the slider, and a value
  can be typed with more digits than the slider has.
- Parameter editor: saving a list of flags no longer clears the bits that have no name in the metadata.
- Engineer panel and setup map: motors are placed and numbered by the frame type of the vehicle (Betaflight X, DJI X,
  clockwise X, H, V, reversed types) or by the PX4 rotor geometry. Before, the engineer panel assumed the usual X or +.
- ArduPilot Power page: a warning that a delay of 0 turns the reaction to the voltage thresholds off.
- Fly View: the clock and the numbers of the toolbar no longer push their neighbours when a digit changes; the vehicle
  status window opens beside the tool strip instead of over it; its links are readable.
- Flight mode list and other hold-to-confirm buttons: the name no longer runs over the arrows.
- Parameters page: a search field wide enough for a full parameter name, and wider group names.
- ArduPilot ESC page: the DShot settings no longer show for the PWM range and PWM angle output types.
- PX4 Flight Behavior: the switches of the horizontal and vertical velocity did nothing.
- Georgian: the camera list of a survey was empty, and choosing "Manual" there gave a custom camera.
- Georgian: latitude and longitude had the same name in the position dialog; many texts of the survey, corridor,
  structure scan and geofence editors were wrong or cut.
- Plan View: a wider editor panel, buttons of the polygon tools with room around their names.
- ArduPilot: names of the arming checks, log groups, failsafe options and fence types are translated.
- Setup map: a long page name gets smaller instead of being cut.
- The toolbar warns about lost messages from the vehicle ("Loss 12%"); it could say OK next to a bad link. The
  percentage is now of the last five seconds, also in the engineer panel, not of the whole connection.
- Toolbar: larger satellite count and video status; the camera button no longer touches the window edge.
- "Action" in the tool strip is now "More": Land, Return and Start Mission are only in the functions around the lens.
- Setup map: says what the check marks mean. Small text is larger everywhere, hints in fields and dimmed buttons
  are easier to read.
- Tool strip: its width follows the longest name, so short names no longer leave wide empty sides.
- Fly View: the D mark stands above the middle of the tool strip, no longer against the window edge.
- The D mark on the Application Settings page closes the page, as the button next to it does.
- Application Settings: a long description under a heading no longer widens the page beyond its panel.

## [1.3.0] - 2026-12-23

### Added
- Vehicle Configuration opens on a map of the vehicle: a top view inside a ring with one arc and one card
  per setup page. Pages that still need setup are amber, the header counts them and a button opens the
  next one. Motor numbers and rotation come from the parameters (PX4 `CA_ROTORn_*`, ArduPilot quad X and
  quad +); other ArduPilot frames show motors without numbers. The battery, GPS, motors and frame on the
  drawing open their pages. The previous summary is under "Details"; phones get the cards in columns.
- Vehicle Configuration > Power (PX4 and ArduPilot): battery thresholds on a voltage scale with the
  measured voltage; drag them or type them. ArduPilot: critical, low and arming voltage with their
  actions and delay; PX4: empty and full voltage, and the charge thresholds in percent. The page warns
  about thresholds that are off or in the wrong order. A voltmeter or ammeter reading corrects the scale
  factors, and ArduPilot power modules can be picked from a list.
- One search for everything (Cmd+K / Ctrl+K, or the magnifier in the toolbar and in the tool pages): vehicle
  parameters, setup, analysis and settings pages, single app settings and views, in Georgian and English.
  A parameter opens in place and its change is staged like on the Power page. Flight commands (takeoff, land,
  return, pause, start mission) only open their usual slide to confirm. Changes that are staged and left show
  a reminder in the Fly and Plan views.
- Flight functions around the HUD lens: tap the lens, the "Functions" tab above it, or press F. In the air there
  are eight fixed places (return, land, pause, mission, go to, orbit, altitude, speed); what is not possible
  right now is dimmed, not moved. On the ground: takeoff, mission, checklist. "Go to" and "Orbit" ask for a
  point on the map first. Every command still waits for its slide.
- The slide to confirm has its own glass plate under the toolbar, with the action and its explanation; the flight
  mode stays visible meanwhile.
- Changes on the Power page wait on the ground. A bar lists each one, old value and new, and "Write to
  vehicle" sends them one by one; every parameter must be confirmed by the vehicle. The first one that is
  not confirmed stops the run and stays in the list with the rest. Nothing is written to an armed vehicle.

### Changed
- Takeoff, Land, Return, Pause and the checklist moved from the left tool strip to the ring around the lens.
- Engineer panel: the same glass as the HUD (lighter at the top, the map's colour shows through) instead
  of a flat grey plate; Latin text and digits in Barlow, Georgian in Noto Sans Georgian; quieter labels;
  smoothed charts with a dot on the newest value.
- The logo in the Fly View toolbar and on the video placeholder is the "D" mark of the app icon, in glass,
  instead of the DHG lettering. The same mark replaces the old logos in Application Settings and at the
  ground station's position on the map; with a heading that position is an arrow in the mark's colours.
- Application Settings: a new page layout on glass. In a wide window the map, the vehicle and the
  instruments stay visible and live next to the page. Pages are grouped into App, Flight, Connection and
  Records; each shows how many of its values differ from the defaults, "Only changed" lists just those, and
  every changed value has a button that restores its default. On phones the control moves under its name.
- "Color Scheme" is no longer offered: the app is always dark and the choice had no effect.
- Fly View and Plan View: the left tool strip is a glass rail with a name under each icon, in groups (views,
  flight commands, tools). Short windows and phones keep the icons alone.
- Vehicle Configuration, Analyze Tools and the Plan View panel sit on the same glass, and buttons, fields,
  lists, switches, check boxes and sliders share one style in the whole app.

### Fixed
- Slide to confirm: a space bar that is still held from one confirmation no longer confirms the next one. After
  "Pause" the app offers "Continue Mission" by itself, and a long hold would have started the mission again.
- Vehicle error messages appear below the slide to confirm, not on top of it.
- The one-letter shortcuts of the Fly View (E, C, I, V, H) also work with the Georgian keyboard layout.

## [1.2.0] - 2026-12-23

### Added
- Fly View: an engineer panel on the right edge, opened from the toolbar ("Engineer", key E). It shows
  the output of each motor in percent (amber near saturation), voltage, current and power with the last
  two minutes, EKF test ratios, vibration with clipping counts, and RC, radio and MAVLink loss. It is
  read-only. Motors are found through the output functions (ArduPilot `SERVOn_FUNCTION`, PX4
  `PWM_MAIN_FUNCn`); a quad is drawn as a frame, other frames as a row of rings.
- ArduPilot: EKF health from `EKF_STATUS_REPORT` reaches the estimator status (it was read only from
  PX4's `ESTIMATOR_STATUS`), so the EKF rows work on ArduPilot too.
- Fly View: a new instrument cluster. Compass, attitude and the four main values share one glass outline
  with a round lens in the middle. The attitude ball is see-through, a marker on the compass shows the way
  home, and the detail lines give battery voltage and time, throttle, climb rate and the bearing home.
- A glass version of the DHG logo in the Fly View toolbar and on the video placeholder.

### Changed
- The camera panel and the engineer panel share the right edge: opening one closes the other. The HUD
  moves left when the panel would cover it; in a window too narrow for both, the panel ends above the HUD.
- Fly View colours have one meaning each: white is a measured value, teal is a target or a selection,
  amber and red are warnings. Normal values are no longer green or blue. The accent colour is DHG teal.
- Fly View toolbar: the solid bar is a gradient over the map, and the flight mode is a pill in the middle
  with the waypoint counter during a mission. It steps aside for the confirmation slider.
- Digits use the Barlow typeface (OFL). The glass is darker over light street maps so the text stays readable.
- The compact row starts from its new default set (battery, speed, altitude, distance home); an earlier
  custom selection has to be made again with the pencil button.

### Fixed
- The C key now opens and closes the camera panel; it changed a separate copy of the setting.
- Georgian: "Current" in the telemetry panel means electric current ("დენი"), and "Copied" is translated.
- Fly View HUD: opening and collapsing is one motion. Width, position, height and fade ran on separate
  animations, so the panel drifted sideways and jumped in the last frame; the phone layout now folds the
  dials away in step with the card.
- Fly View: the tool strip and the camera panel fade out when closed instead of vanishing at once.
- HUD metrics without a reading (`--:--:--`, `–°C`) are grey; they were shown in the "OK" green.

## [1.1.6] - 2026-12-23

### Fixed
- Battery: with no pack connected (reported voltage practically zero, e.g. an ArduPilot board on USB power)
  the app no longer shows "99 %" in green. The percentage and the "OK" state are treated as unknown;
  the toolbar shows the voltage in red, the HUD value turns red and the health indicator warns.
  The pre-flight battery check fails in this state, and forwarded telemetry no longer carries the
  stale percentage.
- Parameter editor: the value field is wide enough for the number and its units (typing `100` could
  be displayed as `0 deg/s/s`).
- Parameters that list presets but accept any value in a range (e.g. `ATC_ACC_Y_MAX`) show the value
  with units instead of "Unknown: 162".
- Fly View: the pre-arm / no-GPS warning moved from the map centre, where it covered the vehicle, to
  the top edge.
- macOS: Finder shows the full version (1.1.6) instead of "1.1".

## [1.1.5] - 2026-12-22

### Added
- Settings → Telemetry → **dronehub.ge Cloud**: enable switch, server URL (https only),
  API token (masked field, "Show token" toggle), upload rate and a live status line (off /
  bad URL / no token / waiting for a vehicle / last upload OK / HTTP error / token rejected /
  server unreachable). Off by default. The token stays in the app settings file and never
  appears in the log or the status line; nothing is sent without a token.

### Changed
- The ground-station marker on the map (with and without heading), the Application
  Settings icon and the remaining QGroundControl logo spots (view selector, ArduPilot
  Follow Me) now show the DroneHub mark. The QGC logo files are redirected to DroneHub
  artwork through the existing QML URL interceptor (no core patch).
- Fly View HUD: the GPS "copy" hint is an icon instead of an emoji.
- Fly View → Actions: the bundled actions file is now written in English and translated in
  the app ("MavlinkActionLabel"), so button labels, categories and the slide-confirm text
  follow the selected language (previously always Georgian). The installed file upgrades
  automatically (`bundleVersion` 6). Joystick action names are unchanged, because joystick
  button assignments are stored by name.
- Viewer3D OSM building requests identify themselves with the real app version and a
  contact URL (`DroneHubGCS/<version> (Viewer3D; +https://dronehub.ge)`).

### Fixed
- **Voice alerts were silent on macOS.** The app forced the Georgian locale, and the macOS
  speech engine fails to start when the locale has no installed voice ("AudioOutput not
  initialized"), so low-battery, failsafe, mode-change and link-loss announcements were never
  spoken. The engine now starts under en_US (`AudioOutput-tts-locale-filter.patch`).
- With the Georgian UI, translated alerts were handed to the English voice. They are now
  mapped back to their English text (from `qgc_ka.ts`, loaded only when Georgian text is
  first spoken), so alerts are spoken in English in both languages.
- English UI showed Georgian text in places: Qt's own error messages (e.g. TCP "remote host
  closed the connection"), settings choices (Color Scheme, Stream GCS Position, Preferred
  Vehicle/Firmware), the DHGM settings group and the advanced-mode warning. The Georgian
  locale and value names now apply only when Georgian is the selected language.
- Fly View HUD: GPS copy rows no longer position a MouseArea with anchors inside a Layout
  (runtime "undefined behavior" warning).
- "UDP Link Error — MAVLink Forwarding Link: Unable to send a message" on every start: a
  forwarding host entered as a bare port (`14445`) is normalized to `localhost:14445`
  (host without port → `host:14445`); errors of a forwarding link show one popup per
  session instead of one per packet.

## [1.1.4] - 2026-12-20

### Changed
- Release builds are now **stable** builds (`QGC_STABLE_BUILD=ON`, passed only by
  `release.yml`): the app is "DroneHubGCS", no longer "DroneHubGCS Daily", in titles and
  dialogs. Push/PR CI and local builds stay daily builds with their own settings space.
- First start of a stable build migrates the daily settings once
  (`DailySettingsMigration`, before any setting is read): `DroneHubGCS Daily.ini` →
  `DroneHubGCS.ini` (copied; comm links, language, DHGM/Cloud, HUD layout kept), the
  parameter cache is copied and the map/component cache directory is moved. The data
  folder does not move: the migrated `savePath` still points at
  `~/Documents/DroneHubGCS Daily`; fresh installs use `~/Documents/DroneHubGCS`.
  `tools/export-field-logs.sh` follows `savePath`.

### Fixed
- CI and release builds now include the **GStreamer video backend** on every platform.
  `custom/cmake/CustomOverrides.cmake` forced it OFF whenever `$CI` was set, so the
  1.1.x release builds had no live video. GStreamer 1.28.4: apt packages on Linux (job
  pinned to ubuntu-24.04 like upstream), SDK auto-downloaded by QGC's CMake on Windows /
  macOS / Android and cached. Each build now fails if GStreamer is not configured or the
  package (dmg / exe / deb / apk) lacks it. (Viewer3D was never off: QGC 5.1 always builds
  it, and the CI's `-DQGC_VIEWER3D=OFF` was an ignored, non-existent option — removed.)
- Flight mode labels follow the app language: the Georgian mode names were applied
  regardless of language, so an English UI showed PX4 modes in Georgian and ArduPilot's
  "Land" as "დაშვება". Labels now come from `qgc_ka.ts` (context `FlightModeName`).

### Verified
- ArduPilot SITL (ArduCopter, master `8ab6afd`) with the 1.1.3 release build: toolbar mode
  menu (Loiter / Guided / RTL, press-and-hold confirm), arm + guided takeoff, RTL landing and
  disarm (dataflash log: GUIDED → RTL, reason GCS); actions panel without "PX4 —" items;
  "Home — აქ" refused while armed, sent while disarmed.
- Settings migration on a real 1.1.3 install (local macOS stable build): `DroneHubGCS.ini`
  identical to the daily file, ParamCache copied, map cache moved (tiles shown offline at
  once), daily ini unchanged, migrated "ArduCopter SITL" TCP link connects.
- Live video: H.264 RTP/UDP test stream (`videotestsrc` → `x264enc` → port 5600) plays in
  the Fly View PiP on macOS (local build: moving picture, toolbar "Live"); the CI macOS DMG
  (GStreamer 1.28.4 bundled in the app) decodes the same stream to the display path.
  Windows / Linux / Android: GStreamer verified in the packages by CI, not played on device.

## [1.1.3] - 2026-12-19

### Safety
- Fly View MAVLink actions sent wrong parameters (bundled actions `bundleVersion` 4 replaces
  installed copies on first start):
  - "PX4 — ლოიტერი" switched to **ACRO** and "PX4 — RTL" to **OFFBOARD** on PX4 (`DO_SET_MODE`
    main_mode 5/6). The three "PX4 —" mode actions are **removed**: `DO_SET_MODE` custom_mode is
    firmware-specific — the PX4-correct values meant GUIDED / AUTO (starts the mission) on
    ArduCopter. Change modes from the toolbar flight mode indicator (works on PX4 and ArduPilot).
    Bundled actions `bundleVersion` 5 replaces installed copies; the lint now rejects `DO_SET_MODE`.
  - "გრიპერი — დაჭერა" **released** the payload (`DO_GRIPPER` action missing → 0); now grabs.
  - "ფოტო" started unlimited capture every 1 s; "ფოტო — სერია" sent interval 0. Fixed.
  - "გიმბალი — ქვემოთ / Nadir" tilted **roll** instead of pitch. Fixed.
  - "აფრენა" (`NAV_TAKEOFF` param7 = 10, AMSL on PX4) removed; use guided takeoff.
- "რებუთი FC" (`PREFLIGHT_REBOOT_SHUTDOWN`) and "Home — აქ" (`DO_SET_HOME`) are refused while
  armed (new `disarmedOnly`, also enforced for joystick buttons).
- DHGM TCP server: at most 8 plugin clients; inbound data is capped and discarded (a LAN client
  could grow memory without bound).
- dronehub.ge Cloud forwarder: only `https://` endpoints (the bearer token was sent over any
  scheme); 5 s transfer timeout (a hung request stopped uploads for good); pending request is
  aborted on disable.

### Changed
- DHGM CoT: network interfaces are enumerated once per tick, not once per vehicle; invalid
  multicast `host:port` is rejected (previous value kept); rate 0.1–10 Hz, stale 1–3600 s.
- `tools/apply-qgc-patches.sh` fails configure when a patch neither applies nor is already
  applied (was a silent "Skipped (not applicable)" → half-patched core).
- `bootstrap.sh` no longer symlinks QML into QGC 5.0 paths (it aborted on 5.1); overrides are
  synced by CMake.

### Added
- `DroneHub Checks`: MAVLink action semantic lint (`tools/check-mavlink-actions.py`),
  iCloud/Finder conflict-copy check, patch-apply + idempotency check on pristine QGC
  (`tools/check-patches.sh`), and QtTest unit tests (`custom/test`).
- Plan View toolbar: "Exit Plan" pill; tool-strip toggle tooltips show the `I` shortcut.

### Fixed
- Fly View toolbar: the current flight mode never showed — the mode chip had zero width in the
  indicator row. Now shows the (Georgian) mode name between health and GPS.
- Tool-strip "(I)" tooltips are translated; Plan/back pill borders use valid `Qt.rgba` values.
- CI: Android build pinned to `ubuntu-24.04` (on 26.04 the NDK build picked up the host
  libstdc++ `import std` module and failed).

### Verified
- PX4 SITL (v1.17.0, `sihsim_quadx`): arm, guided takeoff, "Home — აქ" refused while armed /
  sent while disarmed, toolbar shows the flight mode. Gripper, camera and gimbal actions need
  hardware and were not tested in SITL. ArduPilot SITL not yet run for this release.

## [1.1.2] - 2026-10-22

Reconstructed from the `v1.1.2` tag (single commit `7a780ce`); the release shipped without
a changelog section.

### Added
- Fly View UX improvements and copy-to-clipboard for telemetry values in the HUD.
- First version of the dronehub.ge Cloud forwarder (`DroneHubCloudForwarder`,
  `DroneHubCloud` settings group), off by default.
- Georgian names for settings values (`GeorgianMetadataMap.h`).

## [1.1.1] - 2026-10-18

### Added
- Tool strip: item names show on press-and-hold on touch screens (hover on desktop). Toolbar
  brand and camera-panel buttons have tooltips and screen-reader names.
- HUD: Escape closes the telemetry card / leaves edit mode; HUD controls and metric cells expose
  screen-reader names; the telemetry card fades in and out.
- CI: `DroneHub Checks` runs on every PR and on `master` (HUD tokens, translation stats, Georgian
  terminology). A Crowdin sync that machine-translates protected strings or brings back wrong
  drone terms now fails.

### Changed
- Toolbar shows the DHG mark and "DroneHub GCS" (name hidden on phones) instead of the DGGCS artwork.
- Setup uses a wrench icon, so it no longer looks like a second Settings cog.
- Plan view on narrow (phone) screens: the editor panel takes the full width and its open/close
  tab slides it away to reveal the map; the tab is touch-sized.
- Full-screen tool titles read "გასვლა: …" (one translatable string) instead of a concatenation.
- HUD caption and compass labels never drop below 13 px.

### Fixed
- Georgian terminology: "vehicle" was translated as a car (მანქანა / ავტომობილი) in 129 strings —
  now "აპარატი"; "props" as supports, including the remove-props safety warnings — now
  "პროპელერები"; motor, throttle and bench-test strings corrected; "add metric" no longer reads
  "ლიანდაგის დამატება".
- 47 strings that stay English on purpose (Pitch/Yaw, flight modes, compass letters, …) were
  machine-translated by a Crowdin sync; restored, and the Crowdin push now keeps them.
- Guided-action confirm: the cancel ✕ has a toolbar-height touch area (was a ~0.7 em icon).
- MAVLink action confirm and slide-to-confirm hint used point sizes as pixel sizes (tiny text);
  fixed.
- "+ add metric" in the telemetry card fits its Georgian label, is touch-height and keyboard
  reachable; HUD metric pickers keep a 44 px height on phones.
- Video status "Backend" always read "Not compiled" (API removed in QGC 5.1); it now reports the
  configured video source.
- Plan item "?" badge contrast (orange on white ≈ 2.1:1 → ≈ 7.5:1).
- `tools/check-hud-tokens.py` accepts the HUD's mobile scaling, so `tools/rebuild-dhgcs.sh` no
  longer stops before building.

## [1.1.0] - 2026-10-17

### Added
- Fly View HUD keyboard navigation: the Edit button, the edit-mode "+" slot and the metric cells
  that open the telemetry card are reachable with Tab; Return/Space activates them; focused
  controls show a 2 px accent ring.
- Critical battery/GPS metrics show a red "!" badge, so the alarm no longer relies on colour alone.

### Changed
- HUD glass plates are more opaque: secondary text stays ≥ 4.5:1 contrast over a light OSM map
  (was 1.7:1); section labels get the same text outline as values.
- HUD design tokens resynced with `Custom/Theme.qml` — on desktop the large HUD values are 24 px
  (were 28 px).
- The video placeholder logo pulses three times and then rests instead of looping forever.

### Fixed
- Phones and short windows: the HUD scales with the available height, the PiP is capped, the
  telemetry card scrolls instead of running off-screen, and the ✎/✕ glyphs (missing from Android
  fonts) are SVG icons.
- Collapsed PiP no longer leaves an empty frame; the HUD re-centres.
- HUD touch targets (Edit, remove, "+") are at least 44 px; captions never drop below 12 px.
- With the telemetry card open, a tap on the map closes the card and also reaches the map.
- The app reports its real version — 1.0.1 builds still identified themselves as 1.0.0.
- Georgian: `qgc_ka.ts` realigned with the QGC 5.1 catalogue; "Logging" → "ლოგირება",
  "Heading" → "კურსი".

## [1.0.1] - 2026-10-09

### Added
- Georgian translation of JSON-sourced strings (`translations/qgc_json_ka.ts`, 1821 messages):
  Settings labels/descriptions, Fact metadata, mission-command parameter fields, camera/survey settings.

### Fixed
- Release workflow: build/android/wasm no longer cancel each other (unique concurrency groups).
- macOS DMG built via `cmake --install` and uploaded with the release.

## [1.0.0] - 2026-10-08

QGroundControl **v5.1.5** / Qt **6.11.1** migration (Stage 1).

### Changed
- Engine base QGC `Stable_V5.0` / Qt 6.8.3 → **v5.1.5 / Qt 6.11.1**; QML overrides retargeted to
  the 5.1 module layout (`FlyView`, `Toolbar`, `MainWindow`, `AppSettings`), patches rebased.
- Settings → Telemetry: DHGM group is now a generated settings component (`AppSettings-dhgm-telemetry.patch`).
- Fresh installs start in Georgian regardless of the OS locale (an explicit "System" choice is kept).
- App version pinned to 1.0.0 everywhere (About, `qgc_version.h`, installer/package names).

### Fixed
- Shutdown crash (URL interceptor now removed in `destroyQmlApplicationEngine`).
- `‹ Exit <tool>` navigation back to the map from Settings/Setup.
- Slide-to-confirm track invisible in the 5.1 toolbar; Space hold-to-confirm focus.
- MAVLink action confirm dialog (custom override registered; `SliderSwitch.reset()`).
- macOS app icon, Android launcher icons.

### CI
- Windows NSIS installer, Linux `.deb`, installable Android APK (test-key signed until a release
  keystore is configured).
- Qt 6.11.1 via aqtinstall pinned to a master commit (PyPI 3.3.0 can't read the Qt 6.11 Windows repo);
  Android Qt host `all_os`; Georgian catalog (`qgc_source_ka`) shipped on every platform.
- Desktop installer artifacts (.dmg / .exe / .deb) uploaded by the build workflow; tag-triggered
  release pipeline; opt-in code signing / notarization (see `docs/RELEASE.md`).

## [0.1.0] - 2026-06-28

First internal milestone — DroneHub GCS custom build of QGroundControl (Qt 6.8.3).

### Added
- DroneHub branding/theme (`QGCCorePlugin` subclass, palette override, Georgian font + locale).
- Fly View HUD overlay (altitude / speed / vertical / distance / satellites / battery).
- Plan View defaults (offline plan = PX4 / MultiRotor) via sanctioned custom levers.
- Setup/Params Georgian translation pipeline (lupdate + Crowdin sync; ~2990 UI strings).
- CI: desktop (Linux/Windows/macOS), Android, WASM, translation extraction, weekly Crowdin sync.
- Developer tooling: GCS-first SITL session, MAVLink simulator, rebuild/run helpers.

### Notes
- Flight-mode names and attitude axes intentionally remain English.
- macOS desktop CI is opt-in (10× Actions-minute cost).
