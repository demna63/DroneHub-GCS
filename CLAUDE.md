# CLAUDE.md — DroneHub GCS

## რა არის ეს პროექტი
Desktop **Ground Control Station** (DroneHubGCS) — **QGroundControl-ის fork**.
Bundle ID: `org.dronehub.GCS`. macOS build output:
`DroneHub-GCS/qgroundcontrol/build/Release/DroneHubGCS.app`.
დანიშნულება: PX4 (და სავარაუდოდ ArduPilot) დრონების მართვა, mission planning, telemetry, parameter tuning.

## სტეკი
- **Qt 6.11.1** (QML + C++) — QGC v5.1.x-ის სტეკი (minimum 6.11.0; canonical pin = 6.11.1, იხ. CI `QT_VERSION` / upstream `.github/build-config.json`)
- **QGC base:** upstream tag `v5.1.5` (CI `QGC_TAG`)
- **CMake ≥ 3.25** + **Ninja**; Python ≥ 3.10 (QGC ქმნის `qgroundcontrol/.venv`-ს); GStreamer **1.28.4** (macOS framework)
- **MAVLink** — QGC-ის ნაგულისხმევი dialect (common + ardupilotmega + PX4/development; ცალკე `MAVLINK_DIALECT` არ ვაყენებთ)
- QML — UI ფენა; C++ — backend/business logic

## Build & Run
> ⚠️ **`qgroundcontrol/` (ძრავა) gitignore-შია ამ repo-ში** — ცალკე იკლონება (`v5.1.5`).
> ამ repo-დან ერთვის `custom/` + `translations/`; QGC core ავტომატურად პოულობს `custom/`-ს
> (`add_subdirectory(custom)`). Configure-ზე patch-ები ავტომატურად ისმება
> (`tools/apply-qgc-patches.sh`) და custom QML ისინქრონდება core-ის წყაროებში.

```bash
# Configure (macOS, Qt 6.11.1; arm64-only — universal build -Werror-ზე ჩავარდება)
cmake -S qgroundcontrol -B qgroundcontrol/build -G Ninja \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.11.1/macos" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64

# Build
cmake --build qgroundcontrol/build -j$(sysctl -n hw.ncpu)

# Output (macOS — Finder-ში ჩანს build/DroneHubGCS.app → Release symlink)
open qgroundcontrol/build/Release/DroneHubGCS.app

# ლოკალური build/run loop (trigger-ფაილით მართვადი): ./tools/dh-build-loop.sh
```
`custom/res/fonts/NotoSansGeorgian.ttf` gitignore-შია — ახალ checkout-ში ხელით ჩადე (ან `tools/fetch-georgian-font.sh`).
⚠️ repo **iCloud-სინქრონიზებულ ფოლდერში არ ჩადო** (Desktop/Documents) — `.git` ობიექტები იკარგებოდა და `"* 2.*"` ასლები ჩნდებოდა. მიმდინარე ადგილი: `~/dev/DroneHub-GCS`.
configure-ზე `.venv ... has no pip` → `qgroundcontrol/.venv/bin/python -m ensurepip --upgrade`.
რეალური multi-platform build (Linux/Windows/Android/WASM): `.github/workflows/`
(`build.yml`, `android.yml`, `wasm.yml`) — კლონავს QGC-ს + wire-ავს `custom/`-ს. ⚠️ WASM: QGC 5.1 upstream-ს აღარ აქვს — ექსპერიმენტული, opt-in.

## არქიტექტურა — "no hard-fork" (სად რა დევს)
**ყველა ჩვენი ცვლილება `custom/`-შია** (tracked); `qgroundcontrol/` (engine) gitignore-შია და უცვლელია.
core QGC ფაილს პირდაპირ **არ** ვცვლით — სამი მექანიზმით ვმუშაობთ:

1. **`custom/src/`** — `CustomPlugin` (QGCCorePlugin subclass) + `CustomOptions` + DHGM ინტეგრაცია
   (`CotForwarder`, `DhgmSettings`) + `CustomOsmAutoLoader`. აქ ხდება defaults,
   settings-enum თარგმანი (`adjustSettingMetaData`), palette, locale, font, brand.
2. **custom QML override** (`custom/res/Custom/qml/...`) — ცვლის core QML-ს file-sync-ით
   (`custom/CMakeLists.txt`: `DRONEHUB_*_SRC|DST` → core წყაროებში კოპირდება build-/configure-დროს).
   configure-time sync ავტომატურია (ყველა `DRONEHUB_*_SRC/_DST` წყვილი; `custom/` `src/`-მდე კონფიგურირდება).
   ⚠️ override-ს `CustomOverrideInterceptor` `qrc:/Custom/qml/...`-დან ემსახურება → same-directory
   ტიპები implicit-ად არ ჩანს: ფაილში **საკუთარი მოდულის import** აუცილებელია
   (`import QGroundControl.FlyView` / `.Toolbar` / `.AppSettings`).
   5.1 layout: FlyView → `src/FlyView` (`QGroundControl.FlyView`), toolbar/indicator-ები → `src/Toolbar`
   (`QGroundControl.Toolbar`), Plan editor-ები → `src/PlanView`, MainWindow → `src/MainWindow`.
3. **patch** (`custom/patches/*.patch`) — surgical C++/CMake ცვლილებები core-ში; იდემპოტენტურად
   ისმება `tools/apply-qgc-patches.sh`-ით (glob, configure-დროს). დიდ ცვლილებას = QML override,
   პატარა/ქირურგიულს = patch.

ხარისხის კონტროლი: `tools/check-qml-override-drift.py` — ადევნებს თვალს override↔upstream drift-ს (ლოკალური, configured tree).
PR-ზე (`checks.yml`): HUD tokens, თარგმანი/ტერმინოლოგია, `tools/check-mavlink-actions.py` (action პარამეტრების lint),
`tools/check-conflict-copies.sh` (iCloud `"name 2.ext"`), `tools/check-patches.sh` (სუფთა QGC-ზე apply + idempotency),
`custom/test` (QtTest — `ForwarderUtils`; QGC build-ის ნაწილი არ არის).
`apply-qgc-patches.sh` CONFLICT-ზე configure-ს აჩერებს → `git -C qgroundcontrol checkout -- src`.

**Engine code (qgroundcontrol/, reference-only):** `src/Vehicle`, `src/Comms` (MAVLink),
`src/MissionManager`, `src/FactSystem` (params), `src/FirmwarePlugin/{PX4,APM}`, `*.qml` UI.

⚠️ upstream rebase-ის ტვირთი: რაც მეტი QML სრულად vendor-დება, მით მეტი merge-ი — patch უმჯობესია სადაც შესაძლებელია.

## კონვენციები
- C++: QGC-ის არსებულ სტილს მიჰყევი (Qt naming, `m_` prefix member-ებზე)
- QML: არსებული component-ების reuse, არა ნულიდან წერა
- ცვლილებამდე შეამოწმე ხომ არ აკეთებს QGC-ი იმავეს უკვე

## დომენური კონტექსტი
- PX4 + ArduPilot ორივე მუშაობს (APM plugin compiled-in); PX4 = offline-plan default.
- PX4 parameter conventions, flight modes, MAVLink command set ცნობილია — ბაზისური ახსნა არ მჭირდება.

## რა შეიცვალა upstream-თან შედარებით (DroneHub mods)
**Branding (5.1: `QGC_MACOS_ICON_PATH` = .icns ფაილი; Android launcher = `@mipmap/ic_launcher` → custom/CMakeLists ავსებს mipmap-ებს):** app name `DroneHubGCS`, bundle id `org.dronehub.GCS` (macOS) / `org.dronehub.gcs`
(Android applicationId), org `DroneHub Georgia` / `dronehub.ge`, copyright; macOS `.icns`,
Windows `.ico`, Android launcher icons (ყველა density); DroneHub logo/splash/video-placeholder; QGC-ის ლოგოები (`/res/QGCLogoFull|Arrow|White`) → DroneHub SVG interceptor-ით (`custom.qrc` prefix `/Custom/res`) — რუკის GCS მარკერიც;
pinned version **1.1.4** (`custom/CMakeLists.txt` — PARENT_SCOPE + `qgc_version.h` ხელახლა გენერირდება, რადგან 5.1 მას `include(Git)`-ში წერს).

**ქართული ლოკალიზაცია (სრული):** `translations/qgc_ka.ts` (~5000 string, 5.1-ზე 0 unfinished; ახალი batch: `tools/apply-ka-batch-json.py`); Noto Sans Georgian + `ka` locale;
settings enums → `CustomPlugin::adjustSettingMetaData`; **ყველა** fact/param enum →
`FactMetaData-enum-tr.patch` (`setEnumInfo`/`setBitmaskInfo` → "FactEnum" ts-context, PX4 param
metadata-საც ფარავს); mission command names → `MissionCommand-friendlyName-tr.patch` ("MissionCommands"
context, 87 სახელი); flight-mode menu → custom `FlightModeIndicator.qml` (Georgian display-map,
დინამიური PX4 v1.14+ რეჟიმებიც).
ka locale/enum map-ები მხოლოდ მაშინ, როცა არჩეული ენა ქართულია (`CustomPlugin::_isGeorgianUi`; `QLocale::setDefault` custom-ში აღარ ხდება).
**TTS:** ხმა en_US-ზეა pin-ული; engine en_US default-ით იქმნება (`AudioOutput-tts-locale-filter.patch` — macOS-ზე ka locale-ით engine არ ირთვებოდა),
ქართული ტექსტი ინგლისურად ბრუნდება `SpeechEnglishFallback`-ით (`qgc_ka.ts` → `:/custom/i18n`, lazy-load; test: `tst_SpeechEnglishFallback`).

**Fly view UI:** DroneHub `Theme` (მუქი palette); `FlyViewCustomLayer` — კონფიგურირებადი HUD
(compact + expanded metrics); custom toolbar (logo, indicators, mission clock, video-status);
video PiP ყოველთვის-ჩართული + GStreamer (`disableWhenDisarmed=false`, UDP h264 default);
tool strip — ლოგო toggle-ავს; ნავიგაცია (Plan/Setup/Analyze/Settings) tool strip-შია (`FlyViewToolStripActionList.qml`); Viewer3D default-on (5.1 = Metal RHI, macOS+GStreamer-ზეც).

**Plan view restyle (HUD-style):** ფართო editor panel + glass chrome (`PlanView-panel-*.patch`); Plan toolbar = upstream 5.1 (override-ის გარეშე);
custom `MissionItemEditor`/`SimpleItemEditor`/`MissionSettingsEditor` (დიდი ფონტი, spacing).

**ქცევა/defaults:** PX4 multirotor offline default; Brand Image settings დამალული; multi-vehicle
list = base default. **DHGM ინტეგრაცია:** `CotForwarder` — ტელემეტრია → CoT (multicast 239.2.3.1:6969 + unicast ATAK SA) და JSON (TCP :14550, newline-delimited, heartbeat + backpressure); ჩართვა Settings → Telemetry → DHGM (5.1-ში გვერდი JSON-იდან გენერირდება — DHGM ჯგუფი = `DhgmSettingsGroup.qml` + `AppSettings-dhgm-telemetry.patch`; TelemetrySettings override არ გვაქვს). TCP კლიენტები მხოლოდ ლოკალური ქსელიდან (loopback/RFC1918/169.254) — სხვა IP ეგრევე წყდება; მაქს. 8 კლიენტი, inbound buffer 4 KiB (იყრება).
**dronehub.ge Cloud:** `DroneHubCloudForwarder` + `DroneHubCloudSettings` (HTTPS POST, Bearer token, მხოლოდ `https://`, 5 წმ timeout, token-ის გარეშე არ აგზავნის), default გამორთული. UI = Settings → Telemetry → "dronehub.ge Cloud" (`DroneHubCloudSettingsGroup.qml` + `AppSettings-telemetry-cloud.patch`; token დაფარული ველი, სტატუსის ხაზი = `corePlugin.droneHubCloudStatus`). token QSettings ini-შია (გადაწყვეტილება: keychain არა), log-ში/სტატუსში არ ჩანს. backend (`api.dronehub.ge`) ჯერ არ არსებობს.
**MAVLink actions** (`custom/res/mavlink-actions/*.json`, `bundleVersion` + `kBundledMavlinkActionsVersion` ერთად ზრდება): `requiresConfirm` / `disarmedOnly` (`MavlinkAction-confirm.patch`; default-ები `MavlinkActionManager.cc`-ში — reboot/set-home = disarmedOnly).

**Core patch-ები (ყველა `custom/patches/`-შია):** ქართული ენა (`AppSettings-georgian-language`), HUD ვიჯეტების ფერები/ლოგო (`HUD-dark-theme-widgets`), იძულებითი Dark თემა (`QGCPalette-force-dark`) + ძველი patch-ები. MockLink Release-ში გამორთულია (upstream-ის ქცევა). ⚠️ core-ში პირდაპირ არაფერი ისწორება — ყოველი ცვლილება patch-ად.

**პლატფორმები/CI:** macOS · Windows (MSVC) · Linux · Android (arm64, SDK 36 / NDK r27c / Java 21) — GitHub Actions-ით; WASM ექსპერიმენტული.
CI/release build-ებში GStreamer ON ყველა platform-ზე (Linux = apt, ubuntu-24.04; Win/macOS/Android = QGC CMake auto-download + `actions/cache`); `CustomOverrides.cmake` CI-ში აღარ აიძულებს OFF-ს. build ვარდება, თუ package-ში GStreamer არ არის. Viewer3D 5.1-ში ყოველთვის იწყობა (`QGC_VIEWER3D` option არ არსებობს).

**5.1 API:** `adjustSettingMetaData(..., bool& userVisible)` (void; false = დამალული + default-ზე pinned); URL interceptor იხსნება `destroyQmlApplicationEngine`-ში (არა `cleanup()`-ში — engine უკვე წაშლილია); RSSI = `radioStatus` FactGroup / `rcRSSI` Fact; დრო — `QDateTime(..., QTimeZone::UTC)`; settings — `QtCore` (არა `Qt.labs.settings`). არ არსებობს: `VideoManager.gstreamerEnabled`, BrandImageSettings, `wifiReliableForCalibration`, `Vehicle::telemetryLRSSI`.

## სამუშაო წესი
- კოდი ჯერ, ახსნა მერე; ახსნა მოკლე
- დიდი ცვლილებამდე გეგმა დამიდასტურე
- დაშვებებს ხმამაღლა ვაცხადებ
