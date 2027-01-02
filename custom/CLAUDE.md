# custom/ — DroneHub mods

ზოგადი წესები და არქიტექტურა: root `CLAUDE.md`.

**Branding (5.1: `QGC_MACOS_ICON_PATH` = .icns ფაილი; Android launcher = `@mipmap/ic_launcher` → custom/CMakeLists ავსებს mipmap-ებს):** app name `DroneHubGCS`, bundle id `org.dronehub.GCS` (macOS) / `org.dronehub.gcs`
(Android applicationId), org `DroneHub Georgia` / `dronehub.ge`, copyright; macOS `.icns`,
Windows `.ico`, Android launcher icons (ყველა density); DroneHub logo/splash/video-placeholder; QGC-ის ლოგოები (`/res/QGCLogoFull|Arrow|White`) → DroneHub SVG interceptor-ით (`custom.qrc` prefix `/Custom/res`) — რუკის GCS მარკერიც.

**ქართული ლოკალიზაცია (სრული):** `translations/qgc_ka.ts` (~5000 string, 5.1-ზე 0 unfinished; ახალი batch: `tools/apply-ka-batch-json.py`); Noto Sans Georgian + `ka` locale;
settings enums → `CustomPlugin::adjustSettingMetaData`; **ყველა** fact/param enum →
`FactMetaData-enum-tr.patch` (`setEnumInfo`/`setBitmaskInfo` → "FactEnum" ts-context, PX4 param
metadata-საც ფარავს); mission command names → `MissionCommand-friendlyName-tr.patch` ("MissionCommands"
context, 87 სახელი); flight-mode menu → custom `FlightModeIndicator.qml` (Georgian display-map,
დინამიური PX4 v1.14+ რეჟიმებიც).
ka locale/enum map-ები მხოლოდ მაშინ, როცა არჩეული ენა ქართულია (`CustomPlugin::_isGeorgianUi`; `QLocale::setDefault` custom-ში აღარ ხდება).
**TTS:** ხმა en_US-ზეა pin-ული; engine en_US default-ით იქმნება (`AudioOutput-tts-locale-filter.patch` — macOS-ზე ka locale-ით engine არ ირთვებოდა),
ქართული ტექსტი ინგლისურად ბრუნდება `SpeechEnglishFallback`-ით (`qgc_ka.ts` → `:/custom/i18n`, lazy-load; test: `tst_SpeechEnglishFallback`).

**Fly view UI:** DroneHub `Theme` (მუქი palette); `FlyViewCustomLayer` — კონფიგურირებადი HUD:
`clusterBox` (ერთი მინის კონტური + `FlightLens` = კომპასი და ავიაჰორიზონტი; ზომები `_c`-ში) და `expandedCard`.
მთელი გეომეტრია `_openProgress`/`_editProgress`-ის ფუნქციაა — ცალკე animation არ დაამატო.
ფერების წესი: თეთრი = გაზომილი, teal `#58D8CE` = სამიზნე/არჩეული, ქარვისფერი და წითელი = გაფრთხილება.
ციფრები = Barlow (`custom/res/fonts/Barlow-*.ttf`, tracked), წარწერები = Noto Sans Georgian;
custom toolbar (gradient, მინის "D" ნიშანი = `dronehub-mark-glass*.svg`, რეჟიმის pill შუაში, indicators, mission clock, video-status);
საინჟინრო პანელი = `res/Custom/EngineerPanel.qml` (Custom მოდული, `FlyViewWidgetLayer`-ში; მინა = `GlassPanel.qml`): მხოლოდ კითხულობს — ძრავები `servoOutputsChanged` + output-function პარამეტრები (`FactPanelController`), EKF = `estimatorStatus` (ArduPilot `EKF_STATUS_REPORT` → `VehicleEstimatorStatus-ekf-status-report.patch`). კამერის პანელთან ერთმანეთს გამორიცხავს (`Theme.toggleEngineerPanel/toggleCameraPanel`, ღილაკები E/C).
video PiP ყოველთვის-ჩართული + GStreamer (`disableWhenDisarmed=false`, UDP h264 default);
tool strip — ლოგო toggle-ავს; ნავიგაცია (Plan/Setup/Analyze/Settings) tool strip-შია (`FlyViewToolStripActionList.qml`); Viewer3D default-on (5.1 = Metal RHI, macOS+GStreamer-ზეც).

**აპარატის რუკა:** `VehicleSetup/VehicleSummary.qml` (override; "Map" / "Details") + `res/Custom/VehicleTopView.qml` (ნახაზი ზემოდან, მხოლოდ კითხულობს). გვერდის ტიპი განისაზღვრება `setupSource`-ის ფაილის სახელით (`_kinds`), რადგან `name` ნათარგმნია; ახალი გვერდი უცნობი სახელით რგოლში მაინც ჩნდება. `setupComplete` იკითხება `requiresSetup`-მდე (ამ უკანასკნელს notify არ აქვს).

**კვების გვერდი + staged ჩაწერა:** `AutoPilotPlugins/{PX4/PowerComponent,APM/APMPowerComponent}.qml` override-ები (upstream-ში ეს ფაილები `VehicleConfig.json`-იდან გენერირდება build-ში, ამიტომ `_SRC/_DST` წყვილი არ აქვთ: მხოლოდ interceptor) → საერთო `res/Custom/PowerPage.qml`. ცვლილება = `corePlugin.stagedParameters.set(fact, value)` (`src/StagedParameters`), **არასდროს** `fact.value = …`: დრონში მხოლოდ `StagedBar`-ის „ჩაწერა დრონში“ წერს, თითო პარამეტრს ack-ით (`ParameterManager::_paramSetSuccess/_paramSetFailure` + 15 წმ დაზღვევა), armed-ზე უარს ამბობს. ახალი გვერდისთვის: `ParamRow` / `ParamNumber` / `ParamChoice` / `ThresholdScale` + `StagedBar`; root-ზე `flatSettingsGroups: true`. ArduPilot-ის უჯრედების რაოდენობა მხოლოდ სკალისთვისაა (ლოკალური Settings).

**საერთო ძებნა:** `res/Custom/SearchPalette.qml` (`MainWindow`-ში, Ctrl/Cmd+K; `SearchButton.qml`) — ინდექსი გახსნისას იწყობა `_collect()`-ში (ფუნქციები, `vehicleComponents` + სექციები, `analyzePages`, `SettingsPagesModel`), პარამეტრებს C++ ეძებს (`CustomPlugin::searchParameters`). შედარება = `src/SearchMatch` (QGC-ის გარეშე, `custom/test/tst_SearchMatch.cc`): ქართული ფუძე → ინგლისური სიტყვები `kSynonyms`-ში. ფრენის ბრძანება მხოლოდ `guidedController.confirmAction()`-ს იძახებს (სლაიდერი რჩება); arm/disarm/emergency ძებნაში განზრახ არ არის. ⚠️ Popup-ში id `palette` არ გამოიყენო (ფარავს `Control.palette`).

**პარამეტრები (glass):** `Controls/AppSettings.qml` = Fly View-ზე დადებული მინის ორი პანელი (`GlassPanel sheet: true`, წყარო `globals.settingsGlassSource`); `sideInset` → `FlyView.settingsInset` ტოვებს რუკას/HUD-ს მარჯვნივ. გვერდის რიგები = Custom მოდულის `Setting*.qml` (`SettingRow` = სახელი/აღწერა/reset chip/კონტროლი); გენერატორი მათ `SettingsGenerator-dronehub-rows.patch`-ით იყენებს. საერთო კონტროლების სტილი = `Controls-dronehub-style.patch` (`Theme.inSettingsPage()` → 40 px ვარიანტი); VehicleConfig/Analyze = `Tools-glass-plates.patch`. ახალი გვერდი → `_groups` სიაში `AppSettings.qml`-ში.
tool strip: `stripText` (მოკლე სახელი) და `stripGroup` (ჯგუფის ხაზი) `FlyViewToolStripActionList.qml`-ში.

**Plan view restyle (HUD-style):** ფართო editor panel + glass chrome (`PlanView-panel-*.patch`); Plan toolbar = upstream 5.1 (override-ის გარეშე);
custom `MissionItemEditor`/`SimpleItemEditor`/`MissionSettingsEditor` (დიდი ფონტი, spacing).

**ქცევა/defaults:** PX4 multirotor offline default; Brand Image settings დამალული; multi-vehicle
list = base default. **DHGM ინტეგრაცია:** `CotForwarder` — ტელემეტრია → CoT (multicast 239.2.3.1:6969 + unicast ATAK SA) და JSON (TCP :14550, newline-delimited, heartbeat + backpressure); ჩართვა Settings → Telemetry → DHGM (5.1-ში გვერდი JSON-იდან გენერირდება — DHGM ჯგუფი = `DhgmSettingsGroup.qml` + `AppSettings-dhgm-telemetry.patch`; TelemetrySettings override არ გვაქვს). TCP კლიენტები მხოლოდ ლოკალური ქსელიდან (loopback/RFC1918/169.254) — სხვა IP ეგრევე წყდება; მაქს. 8 კლიენტი, inbound buffer 4 KiB (იყრება).
**dronehub.ge Cloud:** `DroneHubCloudForwarder` + `DroneHubCloudSettings` (HTTPS POST, Bearer token, მხოლოდ `https://`, 5 წმ timeout, token-ის გარეშე არ აგზავნის), default გამორთული. UI = Settings → Telemetry → "dronehub.ge Cloud" (`DroneHubCloudSettingsGroup.qml` + `AppSettings-telemetry-cloud.patch`; token დაფარული ველი, სტატუსის ხაზი = `corePlugin.droneHubCloudStatus`). token QSettings ini-შია (გადაწყვეტილება: keychain არა), log-ში/სტატუსში არ ჩანს. backend (`api.dronehub.ge`) ჯერ არ არსებობს.
**MAVLink actions** (`custom/res/mavlink-actions/*.json`, `bundleVersion` + `kBundledMavlinkActionsVersion` ერთად ზრდება): `requiresConfirm` / `disarmedOnly` (`MavlinkAction-confirm.patch`; default-ები `MavlinkActionManager.cc`-ში — reboot/set-home = disarmedOnly). Fly View JSON ინგლისურადაა; label/description/კატეგორია ითარგმნება QML-ში (`qsTranslate("MavlinkActionLabel")`, NOOP სია `FlyViewAdditionalActionsPanel.qml`-ში; სინქრონს `check-mavlink-actions.py` ამოწმებს). Joystick JSON-ის label-ები **არ** იცვლება — ღილაკების მიბმა label-ით ინახება.

**მისიისა და rally-ის ატვირთვა** (`PlanManager-repeated-and-late-ack.patch`): თუ ბოლო `MISSION_ACK` დაიკარგა, აპი ნაწილს უკან კითხულობს და ადარებს (ყველა ელემენტი: ბრძანება, frame და ყველა მნიშვნელობა; განსხვავება შეცდომაა). მეორე ატვირთვიდან "accepted"-ის შემდეგ მხოლოდ რაოდენობას ეკითხება: პასუხი შეიძლება წინა ატვირთვის იყოს. ⚠️ `GeoFence-read-back-after-upload.patch` ადრე ისმება იმავე ფაილზე: მის ხაზებს ეს patch არ ცვლის, თორემ მეორე configure CONFLICT-ზე გაჩერდება.

**ნაწილობრივი ატვირთვა:** `PlanMasterController` სამივე ნაწილს აგზავნის, თუნდაც ერთი ჩავარდეს (კავშირის დაკარგვაზე ჩერდება), და შეცდომებს ერთ შეტყობინებაში აჩვენებს. რაც ვერ აიტვირთა (ან დრონს არ აქვს მხარდაჭერილი, მაგრამ გეგმაშია), რჩება `Vehicle::planWarning`-ში (`Vehicle-plan-warning.patch`): ჩანს Plan view-ში, Fly view-ის ინდიკატორში და arm-ის დიალოგში, სანამ სრული ატვირთვა ან წაშლა არ მოხდება. მხოლოდ აფრთხილებს, arm-ს არ ბლოკავს. ტესტი: `PlanUploadTest`.

**Geofence-ის ატვირთვა:** დადასტურების შემდეგ აპი geofence-ს დრონიდან უკან კითხულობს და ადარებს (`GeoFence-read-back-after-upload.patch`): ArduCopter 4.7.3 პოლიგონის ადგილას ატვირთულ ერთ წრეს იღებს და მერე შლის. არ ემთხვევა → გაფრთხილება, "ატვირთულია" არ იწერება. მერე `src/FenceCheck` თვითონ ამოწმებს (`FENCE_TOTAL`-ის ცვლილებაზე და arm-ის მომენტში სრულად; მიწაზე 30 წმ-ში ერთხელ მხოლოდ `MISSION_COUNT`, სუსტი რადიოს გამო): შეუსაბამობა ჩანს `VehicleHealthIndicator`-სა და arm-ის ფანჯარაში. arm-ს არასდროს ბლოკავს და არ აყოვნებს.

**5.1 API:** `adjustSettingMetaData(..., bool& userVisible)` (void; false = დამალული + default-ზე pinned); URL interceptor იხსნება `destroyQmlApplicationEngine`-ში (არა `cleanup()`-ში — engine უკვე წაშლილია); RSSI = `radioStatus` FactGroup / `rcRSSI` Fact; დრო — `QDateTime(..., QTimeZone::UTC)`; settings — `QtCore` (არა `Qt.labs.settings`). არ არსებობს: `VideoManager.gstreamerEnabled`, BrandImageSettings, `wifiReliableForCalibration`, `Vehicle::telemetryLRSSI`.

## Flight functions (HUD lens)
- `FlyViewCustomLayer.qml`: `_functionState(key)` maps a place in the ring to a `GuidedActionsController` action; the ring only
  calls `confirmAction()`, never `executeAction()`. Places in the air are fixed; do not hide or reorder them.
- "Go to" / "Orbit": `globals.mapPickAction` (MainWindow override) waits for the next map tap (`FlyViewMap-pick-point.patch`).
  It is dropped when the vehicle, the view or the availability changes.
- `GuidedActionConfirm.qml` is a plate under the toolbar. Its text column is plain items: wrapped text in nested layouts
  gave a polish loop that blanked the whole window.
- One-letter shortcuts need `sequences: ["X", "ქართული ასო"]`: with the Georgian layout the Latin one never fires.

## Claude link (MCP)
- `McpServer` (QLocalServer: `~/.dronehub-gcs/claude.sock`, a named pipe on Windows; never TCP) → `McpProtocol` (JSON-RPC, no QGC, unit
  tests) → `McpTools` (reads what the app already holds). Off by default (`ClaudeSettings.enabled`).
- One tool list for both sides: `custom/res/claude/tools.json`. The extension (`res/claude/server/index.js`, no dependencies) answers
  `initialize` and `tools/list` itself, so it works while the app is closed; only `tools/call` goes to the socket.
- CMake packs `res/claude` into `dronehub-gcs.mcpb` at configure time and puts it into the app's resources.
- Never add a tool that arms, flies, changes the mode, starts a mission or writes to the vehicle without the user's own confirmation in the app.
- Settings page: `Claude-settings-page.patch` + `ClaudeSettingsGroup.qml`.
- Tests: no raw string literals with quotes in files that moc reads (it loses the class: "undefined vtable").
- Suggestions: `suggest_parameters` → `StagedParameters::suggest()`. Only the StagedBar button writes. Keep the mark, the reason and the
  1.5 s pause (`canWrite`); a suggestion must not replace what the user staged.
- Mission drafts: `draft_mission` → `MissionDraft` (checks, .plan items, unit-tested) → `PlanDraft` → `PlanDraftCard.qml`. Only the user's
  click loads it into Plan View; never call `sendToVehicle` here. Fence and rally points come from the open plan.

## Engine in the app (`src/engine`)
- `EngineHost`: `engine/` of this repository as libraries inside the app, on a thread of its own, tick every 50 ms. Off by default.
  The switch is the setting `DroneHub/engine` (bool), read once at the start: it never changes while the app runs. No UI for it.
- Switched on, every link to a vehicle is an `EngineLink` (`EngineLinks::create`, asked by `LinkManager`) or none: Bluetooth, USB of
  Android, high latency, signing and serial ports other than 8N1 are refused with a text. The engine has the socket, chooses the way,
  numbers the messages, sends the heartbeat and opens again; QGC gets the same bytes (`EngineTap`). A new kind of link: `EngineTransport`.
- The heartbeat needs the thread of the screen: `EngineHost` posts `pilotIsThere()` every second, and 3 s after the last one it ends.
  Everything of `EngineParts` only inside `EngineHost::post()`, `pilotIsThere()` too.
- `EngineCommands` (E4): switched on, only the engine arms, disarms and changes the mode (`dh::Commands`); QGC asks it first
  (`Vehicle-orders-through-the-engine.patch`: `sendWorker`, `setFlightMode`, takeoff, mission, pause) and sends none of these itself, also not
  after an error. Only the emergency stop goes the way of QGC, while the engine runs. Force arm is refused. New code orders through `Vehicle`, never past it.
- Before arming the parameters and the plan are checked. What has changed is shown in `EngineArmCard.qml`; `confirm()` gives the lines back to the
  engine as they came (`std::string`, never made anew). While the parameters are read the card says how many. Until E2 the engine reads the parameters itself, a second time after the app.
- What changes the mode and goes the way of QGC (go to, orbit, mission start) has to call `Commands::newer()`: the list is in `orderCommand()`.
- A vehicle whose modes the engine does not know (plane, VTOL, rover) is not armed: it could not be brought back. Before a VTOL can be flown with the switch on, its modes have to come into `engine/src/Modes`.
- What the engine does not send, the pilot reads (`EngineUnsent`): each command, by name and with the reason; streams and what the app
  asks by itself once. A new command that the app sends by itself belongs into `isAsked()` in `EngineLink.cc`.
- After an error of the engine nothing goes to the vehicle, no heartbeat and no emergency stop either (decision of the user, 2026-12-30):
  the vehicle starts its own failsafe, if it has one. SITL: `engine-fails`, `with_engine` in the scenario.
- Whether the engine has the links is decided once, when `EngineLinks` is made: also for a link that is opened before `start()`.
- Not for a real vehicle before E1.5.
- After an exception it is `Failed` for good, with `error()`. Whoever uses it shows that and never goes back to the QGC way by itself.
- One copy of MAVLink: the headers that QGC generates. `engine/cmake/Dependencies.cmake` stops the configure when commit or dialect differ.
- New file: `src/engine/<Name>.{cc,h}`, new test: `test/qgc/engine/<Name>Test.{cc,h}`. Both are found by themselves; a test that CI
  should run also goes into the list in `sitl.yml`.
- Only the `.cc` files there may include headers of the engine (`EngineParts.h`), before those of Qt; order: `MAVLinkLib.h`, engine, Qt.
  A header with `Q_OBJECT` names nothing of the engine but `struct EngineParts;`.
- What the vehicle does at once (an order, a parameter, a message of QGC) goes through `EngineHost::postOrder()`, never `post()`: an engine
  that hung would otherwise arm when it goes on. `answers()` is false after 4 s of silence; only `EngineHost` counts it.
- Work for the engine goes through `EngineHost::post()`; what comes back to the UI goes through a queued call.
- `EngineParams` (E2): while it exists, the engine reads the parameters, and `ParameterManager` sends no `PARAM_*` message and takes none, also not after an error
  (`ParameterTransfer`, `custom/patches/ParameterManager-other-transfer.patch`). It has to exist before the first vehicle: a `ParameterManager` decides when it is created.
  **The app does not create it yet**, also not with the switch on: a write is refused with a reason (E2.4). Of the autopilot only, not of other components.
  `parametersReady` only says that there are some; whether they are surely those of the vehicle says `parametersCurrent`, and `loadWarning` says why not.
  A new `dh::Params::Reason` of a list needs a text in `EngineParams::causeText` and in `qgc_ka.ts`. The default values of ArduPilot still come from `param.pck`, and nothing else of it.
- `EnginePlans` (E3): while it exists, the engine reads, uploads and erases mission, geofence and rally points, and `PlanManager` sends no `MISSION_*` message at all, also not after an error
  (`PlanTransfer`, `custom/patches/PlanManager-transfer-through-the-engine.patch`). It has to exist before the first vehicle: a `PlanManager` decides when it is created.
  `CustomPlugin::init()` creates it with the engine, so only with the switch on. What was begun and not finished is written into `plan-marks` (`dh::MarkFiles`,
  `AppLocalDataLocation`): after a crash the Fly view warns until the next upload. `Vehicle::setPlanNote` is that warning.
  Changes come from `dh::Missions::onChange`, never by asking again and again. A new `Cause::Reason` needs a text in `EnginePlans::causeText` and in `qgc_ka.ts`, a new `dh::Commands::Reason` in `EngineCommands::causeText`.
- `tools/sitl/run.py --engine`: the scenarios with the switch on; what may differ then stands in `engine_on` of the step, with its reason.

## Generated setup pages
Safety, APMFailsafes, APMFlightSafety, APMLogging and APMTuningCopter come from `VehicleConfig/*.json` through
`tools/generators/config_qml` (patch `ConfigGenerator-staged-rows`). Rows are `Param*.qml`; expressions read parameters through
`stagedFacts.view("NAME")`, never `controller.getParameterFact`, or the page would ignore a change that waits. A switch (`toggleCheckbox`) goes through
`stagedFacts.toggle()`: switched off and on again it gives back the value that it had, not the one of the page.
Link loss: `LinkMonitor` in QML, `LinkLossMonitor` in C++ (last 5 s), not `vehicle.mavlinkLossPercent` (whole connection).
Last position after the link closed in flight: `LostVehicles` → `customMapItems()` (`LostVehicleMapItem.qml`) + `LostVehicleCard.qml`. QGC deletes the
vehicle with its last link, so nothing that must outlive it may be read from `activeVehicle`.

## Hand-written setup pages
`StagedSetupPage` = SetupPage + `StagedBar`; the content takes `pageWidth` and leaves `bottomSpace`. Rows as on the
generated pages; `ParamAssign` = which channel carries a function (RCn_OPTION, SERVOn_FUNCTION), `ParamCell` = number in
a table, `ParamChip` = flag. A Fact without a name (FactBitset, FactFloatAsBool of the Actuators) cannot be staged:
stage its `sourceFact`. Still direct on purpose: calibration, motor test, sensor orientation (calibration needs it in
the vehicle), PID tuning.
Lua scripts (ArduPilot): `AutoPilotPlugins/Common/ScriptingComponent.qml` is a whole override through the interceptor (no `_SRC/_DST` pair); the hunk for the
same file in `SetupPages-staged.patch` stays, but is not what runs. Files go by MAVFTP (`FTPController`) and act at once, as does "Restart scripts"
(`MAV_CMD_SCRIPTING` 42701, `SCRIPTING_CMD_STOP_AND_RESTART` 3; never while armed). `SCR_*` are staged. The messages are only those that come while the page is open.

## პარამეტრების ვადა და გეგმის გადაცემა
- პარამეტრების ვადა (`ParameterManager-initial-load.patch`, `InitialConnect-parameters-that-stall.patch`): 30 წმ ახალი პარამეტრის გარეშე → შეტყობინება და დაკარგულების ხელახლა მოთხოვნა; კიდევ 30 წმ → გეგმაზე გადასვლა მათ გარეშე. გაფრთხილება toolbar-ში რჩება, სანამ სია სრული არ გახდება, და მოთხოვნა ყოველ 30 წმ-ში გრძელდება. დაკარგული კავშირის დრო არ ითვლება. High-latency ხაზზე მოთხოვნა ჩერდება; მის შემდეგ სია თავიდან მოითხოვება, `noInitialDownloadWhenFlying`-ის დროს კი მხოლოდ disarm-ის შემდეგ. სია, რომელსაც პასუხი არ მოჰყვა, armed-ზე ასევე disarm-ს ელოდება.
- გეგმის გადაცემა: `custom/patches/PlanManager-repeated-and-late-ack.patch`, `custom/patches/GeoFence-read-back-after-upload.patch`.
