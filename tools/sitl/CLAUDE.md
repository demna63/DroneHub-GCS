# tools/sitl

სცენარების აღწერა: `README.md`. ზოგადი წესები: root `CLAUDE.md`.

## CI (`.github/workflows/sitl.yml`)
- `changes` → `build` (Release + driver) → `run`: 8 job (2 firmware × `plans`, `flights-a`, `flights-b`, `link`), სულ 40 გაშვება (20 სცენარი ორივე firmware-ზე).
- `unit` (`build`-ის პარალელურად): Debug GStreamer-ის გარეშე, `MissionManagerTest`, `VehicleAnswerTest`, `PlanUploadTest`, `MapTileReplyTest`, `VideoStopTest`, `EarlyParametersTest`, `ParametersStallTest`, `Px4TakeoffTest`, `FlyActionsUITest` და `ConfigSwitchesUITest`.
- `scenarios` აჯამებს ყველას. თუ PR სცენარებს არ ეხება, დანარჩენი job-ები გამოტოვებულია და ის მაშინვე მწვანეა.
- კომპილაციისა და moc-ის ქეში (ccache, შეკუმშული; moccache) მხოლოდ master-ზე ინახება; თითო სახის ორი ბოლო ჩანაწერი რჩება (`old-caches`). PX4 და ArduCopter ქეშიდან აღდგება; key-ში ფაილების checksum არის.
