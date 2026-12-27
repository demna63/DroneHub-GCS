# Releasing DroneHub GCS

The release pipeline builds installers for macOS, Windows, Linux and Android and
publishes them to a GitHub Release.

## Cut a release

1. Update `CHANGELOG.md`: move items from `## [Unreleased]` into a new
   `## [X.Y.Z] - YYYY-MM-DD` section (this exact heading is what the workflow reads).
2. Bump `DRONEHUB_VERSION_MAJOR/MINOR/PATCH` in `custom/CMakeLists.txt` to `X.Y.Z` — it is the
   version shown in About and used for installer/package names; the tag does not set it.
3. Commit on `master`.
4. Tag and push:

   ```bash
   git tag vX.Y.Z
   git push origin vX.Y.Z
   ```

5. If `translations/qgc_ka.ts` changed since the last upload: merge or close an open Crowdin PR,
   then send the repo translations to Crowdin (they replace different ones there):

   ```bash
   gh workflow run "DroneHub Crowdin Sync" --ref master -f ref=master -f push_translations=true
   ```

   Without this the next weekly download brings the older texts back as a red Crowdin PR.

`.github/workflows/release.yml` then:
- calls `build.yml` (reusable) with `include_macos: true` and `sign: true`,
- builds `.dmg` (macOS), NSIS `.exe` (Windows), `.deb` (Linux) via CPack,
- signs/notarizes if the signing secrets exist,
- creates the GitHub Release using the matching `CHANGELOG.md` section as notes,
- attaches the installers.

Pre-release tags (containing `-`, e.g. `v1.0.0-rc1`) are marked as prereleases.

> ⚠️ Release builds run macOS (10× Actions-minute cost). This is intentional and
> infrequent. Day-to-day `build.yml` runs stay Linux + Windows only.

## Versioning

Semantic Versioning (`vMAJOR.MINOR.PATCH`). The tag is the source of truth for the
release name and the CHANGELOG lookup.

## Signing secrets (optional but required for distributable installers)

Without these, the pipeline still publishes **unsigned** installers (macOS shows
"unidentified developer"; Windows shows SmartScreen). Add them under
**Settings → Secrets and variables → Actions** to activate signing automatically.

### macOS (Developer ID Application + notarization)

| Secret | What it is |
|---|---|
| `MACOS_CERT_P12` | base64 of your Developer ID `.p12` (`base64 -i cert.p12`) |
| `MACOS_CERT_PASSWORD` | password for the `.p12` |
| `MACOS_SIGN_IDENTITY` | e.g. `Developer ID Application: Name (TEAMID)` |
| `MACOS_NOTARY_APPLE_ID` | Apple ID email used for notarization |
| `MACOS_NOTARY_TEAM_ID` | 10-char Apple Team ID |
| `MACOS_NOTARY_PASSWORD` | app-specific password for that Apple ID |

### Windows (Authenticode)

| Secret | What it is |
|---|---|
| `WINDOWS_CERT_PFX` | base64 of your code-signing `.pfx` |
| `WINDOWS_CERT_PASSWORD` | password for the `.pfx` |

### Android (APK signing)

| Secret | What it is |
|---|---|
| `ANDROID_KEYSTORE_BASE64` | base64 of your keystore (`base64 -i my.keystore`) |
| `ANDROID_KEYSTORE_ALIAS` | key alias inside the keystore |
| `ANDROID_KEYSTORE_STORE_PASS` | keystore password |
| `ANDROID_KEYSTORE_KEY_PASS` | key password (PKCS12: same as store pass) |

> ⚠️ **Keep the Android keystore forever.** Play Store rejects updates signed with a
> different key — losing it means you can never update the app. Generate it once and
> back it up. A PKCS12 keystore works with `keytool` or `openssl pkcs12 -export`.

The signing steps are gated on both `sign: true` **and** the relevant secret being
present, so the workflow stays green before certificates are provisioned.

## What the release includes

- **Desktop** installers (`.dmg` / `.exe` / `.deb`) — signed if secrets present.
- **Android** APK — signed when the `ANDROID_KEYSTORE_*` secrets are present (else unsigned).
- **WASM** experimental bundle — **opt-in only** via the `include_wasm` dispatch input
  (never built on a plain tag push); attached as `DroneHubGCS-WASM-experimental.zip`.

## Follow-ups not yet wired into the release

- Hardware field test sign-off before a public (non-prerelease) tag.
