# CLAUDE.md — DroneHub GCS

## რა არის ეს პროექტი
Desktop **Ground Control Station** (DroneHubGCS) — **QGroundControl-ის fork**.
დანიშნულება: PX4 (და სავარაუდოდ ArduPilot) დრონების მართვა, mission planning, telemetry, parameter tuning.

## სტეკი
- **MAVLink** — QGC-ის ნაგულისხმევი dialect (common + ardupilotmega + PX4/development; ცალკე `MAVLINK_DIALECT` არ ვაყენებთ)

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
   `custom/src/engine/` — ჩვენი ძრავა (`engine/`) აპის შიგნით, ნაგულისხმევად გამორთული. CI-ში `engine/` `custom/`-ის გვერდით კოპირდება.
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
პარამეტრების ძრავის ტესტი: `custom/test/qgc` (MockLink; `-DQGC_BUILD_TESTING=ON`, `DroneHubGCS --unittest:StagedParametersTest`);
ნამდვილ ავტოპილოტზე (SITL): იგივე ტესტი `DRONEHUB_TEST_UDP=<port>`-ით + დამოუკიდებელი შედარება `tools/check-params-sitl.py`.
⚠️ პარამეტრის მნიშვნელობას `fact.valueString`-ით არ ვაჩვენებთ და არ ვწერთ (ამრგვალებს) — `stagedParameters.numberText(fact, value)`.
QGC-ის საკუთარი UI ტესტები ჩვენს ნავიგაციას მიჰყვება `custom/patches/Tests-dronehub-navigation.patch`-ით: ყველა უნდა გადიოდეს. ახალი ჩავარდნა ჯერ აპის ხარვეზად განიხილე; ტესტი მხოლოდ მაშინ შეცვალე, როცა DroneHub განზრახ სხვანაირად იქცევა.
`apply-qgc-patches.sh` CONFLICT-ზე configure-ს აჩერებს → `git -C qgroundcontrol checkout -- src test tools`. ეს patch-ის შექმნილ ფაილს არ შლის: თუ დარჩა, სკრიპტი თვითონ წერს, რომელი უნდა წაიშალოს.

⚠️ upstream rebase-ის ტვირთი: რაც მეტი QML სრულად vendor-დება, მით მეტი merge-ი — patch უმჯობესია სადაც შესაძლებელია.

## კონვენციები
- C++: QGC-ის არსებულ სტილს მიჰყევი (Qt naming, `m_` prefix member-ებზე)
- QML: არსებული component-ების reuse, არა ნულიდან წერა
- ცვლილებამდე შეამოწმე ხომ არ აკეთებს QGC-ი იმავეს უკვე

## დომენური კონტექსტი
- PX4 + ArduPilot ორივე მუშაობს (APM plugin compiled-in); PX4 = offline-plan default.
- PX4 parameter conventions, flight modes, MAVLink command set ცნობილია — ბაზისური ახსნა არ მჭირდება.

## რა შეიცვალა upstream-თან შედარებით (DroneHub mods)
დეტალები (branding, ლოკალიზაცია/TTS, Fly/Plan view, defaults, DHGM, Cloud, MAVLink actions, 5.1 API): `custom/CLAUDE.md` — წაიკითხე `custom/`-ში ან `translations/`-ში მუშაობამდე.

MockLink Release-ში გამორთულია (upstream-ის ქცევა). ⚠️ core-ში პირდაპირ არაფერი ისწორება — ყოველი ცვლილება patch-ად.

CI/release build-ებში GStreamer ON ყველა platform-ზე (Linux = apt, ubuntu-24.04; Win/macOS/Android = QGC CMake auto-download + `actions/cache`); `CustomOverrides.cmake` CI-ში აღარ აიძულებს OFF-ს. build ვარდება, თუ package-ში GStreamer არ არის. Viewer3D 5.1-ში ყოველთვის იწყობა (`QGC_VIEWER3D` option არ არსებობს).

## სამუშაო წესი
- სად ვართ და რა დარჩა (ეტაპები, ღია PR-ები, რიგი): `docs/WORK_PLAN_ka.md`. ყოველი შერწყმის შემდეგ ახლდება
- კოდი ჯერ, ახსნა მერე; ახსნა მოკლე
- დიდი ცვლილებამდე გეგმა დამიდასტურე
- დაშვებებს ხმამაღლა ვაცხადებ
- build-ისა და ტესტის გამოსავალი ფაილში ჩაწერე; ჩატში მხოლოდ შეჯამება და შეცდომის ხაზები ამოიტანე (`grep` / `tail -50`)
- გრძელი ლოგის წასაკითხად subagent გამოიყენე
- ფონური ამოცანის სტატუსი მოკლედ შეამოწმე, მთელი output არ წაიკითხო

## SITL ტესტები და მდგომარეობა (2026-12-29)

### სად რა დევს
- `tools/sitl/` — სცენარები ნამდვილ ავტოპილოტებზე (ArduCopter 4.7.3, PX4 v1.18.0 SIH): `run.py`, MAVLink proxy, `scenarios/*.json`,
  `groups.json` (CI-ის ჯგუფები), `test_*.py` (`python -m unittest discover tools/sitl`). აღწერა: `tools/sitl/README.md`.
- `custom/test/driver/` — აპის მართვა stdin-იდან; მხოლოდ `-DDRONEHUB_TEST_DRIVER=ON`-ით, ნაგულისხმევად გამორთულია.
- `custom/test/qgc/` — Qt ტესტები MockLink-ით; მხოლოდ Debug build-ში `-DQGC_BUILD_TESTING=ON`-ით (`DroneHubGCS --unittest:<სახელი>`).
- პარამეტრების ვადა (`ParameterManager-initial-load.patch`, `InitialConnect-parameters-that-stall.patch`): 30 წმ ახალი პარამეტრის გარეშე → შეტყობინება და დაკარგულების ხელახლა მოთხოვნა; კიდევ 30 წმ → გეგმაზე გადასვლა მათ გარეშე. გაფრთხილება toolbar-ში რჩება, სანამ სია სრული არ გახდება, და მოთხოვნა ყოველ 30 წმ-ში გრძელდება. დაკარგული კავშირის დრო არ ითვლება. High-latency ხაზზე მოთხოვნა ჩერდება; მის შემდეგ სია თავიდან მოითხოვება, `noInitialDownloadWhenFlying`-ის დროს კი მხოლოდ disarm-ის შემდეგ. სია, რომელსაც პასუხი არ მოჰყვა, armed-ზე ასევე disarm-ს ელოდება.
- გეგმის გადაცემა: `custom/patches/PlanManager-repeated-and-late-ack.patch`, `custom/patches/GeoFence-read-back-after-upload.patch`.
- ⚠️ Mac-ზე `CustomOverrides.cmake` GStreamer-ს ძალით რთავს. CI-ის მსგავს build-ს მის გარეშე `CI=1` სჭირდება configure-ისა და build-ის დროს.

### წესები
- მოლოდინი, ზღვარი და timeout არ სუსტდება თანხმობის გარეშე: არც `may_change`-ის გაფართოება, არც retry, არც სცენარის ამოღება. გაფრთხილება არ იმალება.
- firmware-ების განსხვავება ცალკე მოლოდინია სცენარში (`on.<vehicle>`), მიზეზით (`why`).
- აპის ხარვეზი: ჯერ ტესტი, რომელიც ძველზე ვარდება, მერე გასწორება ცალკე commit-ად.
- შემოწმება PR-ზე: შეცვლილი სცენარი 5-ჯერ ორივე firmware-ზე, ძველი ერთხელ, ASan ერთხელ.
- push, draft PR, merge და issue-ის დახურვა მხოლოდ თანხმობით. ატვირთულ ბრენჩს rebase და force-push არ უკეთდება.
- issue, რომელიც ტესტის სიმართლეს ან ფრენის უსაფრთხოებას ეხება, იმავე ან მომდევნო PR-ში სწორდება; დანარჩენი ეტაპის ბოლოს, ან უფრო ადრე, თუ ღია issue 10-ზე მეტია.

### ეტაპები (ყველა master-შია)
| | რა | PR |
|---|---|---|
| A1 | პარამეტრები, დაკარგული შეტყობინებებით | #131 |
| A2 | მისია, geofence, rally; geofence-ის უკან წაკითხვა | #135 |
| A3 | იგივე PX4-ზე; SITL ყოველ PR-ში | #140, #144 |
| A4 | ფრენები; შემდეგ `sitl.yml`-ის დაყოფა job-ებად | #146, #147 |
| A5 | დუბლი, დაყოვნება, არეული რიგი; შემდეგ `PlanManager`-ის 4 შესწორება და Qt ტესტები CI-ში | #149, #150 |

### CI (`.github/workflows/sitl.yml`)
- `changes` → `build` (Release + driver) → `run`: 8 job (2 firmware × `plans`, `flights-a`, `flights-b`, `link`), სულ 40 გაშვება (20 სცენარი ორივე firmware-ზე).
- `unit` (`build`-ის პარალელურად): Debug GStreamer-ის გარეშე, `MissionManagerTest`, `VehicleAnswerTest`, `PlanUploadTest`, `MapTileReplyTest`, `VideoStopTest`, `EarlyParametersTest`, `ParametersStallTest`, `Px4TakeoffTest` და `FlyActionsUITest`.
- `scenarios` აჯამებს ყველას. თუ PR სცენარებს არ ეხება, დანარჩენი job-ები გამოტოვებულია და ის მაშინვე მწვანეა.
- კომპილაციისა და moc-ის ქეში (ccache, შეკუმშული; moccache) მხოლოდ master-ზე ინახება; თითო სახის ორი ბოლო ჩანაწერი რჩება (`old-caches`). PX4 და ArduCopter ქეშიდან აღდგება; key-ში ფაილების checksum არის.
- #150-ის ბოლო გაშვება: ლოდინი 22:24, სცენარების build 5:18, `unit` 22:10 (ქეშის გარეშე), სცენარები 11:24-ზე დასრულდა.

### ღია issue-ები
- **#167** (ბრენჩი `fix/after-165-166`): PX4-ზე დამალული ღილაკების label-ები JSON-ს ედარება, `FlyActionsUITest` CI-შია, PX4-ის cache key-ში ფაილების checksum არის, `RequestParameters`-ს ვადა აქვს. draft PR #176.
- **#163:** ძრავა, `Params`: #161-ის review-ის ოთხი პუნქტი.
- **#155:** ძრავა: ერთი დრონი ორი გზით ერთ UDP პორტზე; ნამდვილ დრონზე გამოყენებამდე.
- **label `later-own-engine`:**
  - #137 arm-ზე geofence-ის მხოლოდ რაოდენობა: გადაადგილებულ წერტილს arm-ისას ვეღარ დავინახავდით.
  - #139 `ParameterManagerTest`, 1 წმ: QGC-ის ტესტია, ჩვენს ცვლილებამდეც ვარდებოდა ASan-ით. ASan-ის გარეშე ერთი გაშვება: 21-ვე გავიდა.
  - #141 დახურვა 20 წმ-მდე GStreamer-ის გარეშე: release-ში GStreamer ყოველთვის არის.
- **#133 (გადაწყვეტილია):** ერთი ნაწილის ჩავარდნის შემდეგ დანარჩენი მაინც იგზავნება. ნაწილობრივი ატვირთვა არასდროს ჩანს წარმატებად; ეკრანზე რჩება, რომ გეგმა დრონში არასრულია.
- **`FailWriteFinalAckNoResponse`** (QGC-ის `MissionManagerTest`): მოლოდინი თანხმობით შეიცვალა (`Tests-lost-final-ack.patch`). წარმატებაა მხოლოდ მაშინ, როცა უკან წაკითხული გეგმა ყველა ელემენტით ემთხვევა.

### ღია საკითხები
- **A6, ruleset (დასრულებულია 2026-12-28):** სავალდებულოა 4 შემოწმება: `HUD tokens + translations`, `QGC patches apply (pristine QGC)`, `custom/test (QtTest)` და `scenarios`. `engine.yml`-ის job-ები არ ემატება: `paths` ფილტრის გამო სხვა PR-ები მოლოდინში გაიჭედებოდა.
- **Qt job-ის ქეში:** #150-ის merge-ის შემდეგ master-ზე შეინახა (881 MiB). გასაზომია `unit`-ის დრო შემდეგ PR-ში.
- **მეხუთე ჯგუფი არ ემატება**, სანამ ქეშით `build` არ გაიზომება PR-ზე, რომელიც `PlanManager.h`-ს არ ცვლის. თუ 5 წუთს გადააჭარბებს, მაშინ განიხილება.

### შემდეგი ნაბიჯი
#176-ის review. აპის დახურვის crash (-11) გასწორდა: #185 (`QGCCacheWorker`-ის ნაკადი) და #191 (`~LogManager` → `QNetworkAccessManager::finished`: რუკის ფილის მოთხოვნა თავის მენეჯერს გადარჩებოდა). #186-ის შემდეგ CI ჩავარდნილი პროგრამის stack-ს ინახავს (`crashes/`, `sitl-logs-*`-ში).
