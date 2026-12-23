# macOS desktop build path

The Qt Widgets `app_desktop` and Qt Quick `app_mobile` binaries are wired
to package as macOS `.app` bundles. CMake `if(APPLE AND NOT IOS)` blocks
in `client/src/CMakeLists.txt` set the bundle properties + point at
`deploy/macos/Info.plist.in` for the plist template.

> **Heads-up — not yet built locally.** This project's main development
> environment is Windows + WSL Linux; no macOS host is currently available
> to author and verify the build at the time these files landed. The
> CMake config is **structured to compile on macOS as soon as a CI runner
> or developer machine picks it up** (see `.github/workflows/ci.yml`
> `macos-build` job). Treat this README as a developer hand-off, not a
> walkthrough that's been verified end-to-end.

## What CI verifies automatically

`.github/workflows/ci.yml` includes a `macos-build` matrix using the standard
`macos-15-intel` (`x86_64`) and `macos-latest` (`arm64`) runners. The two jobs
run independently with `fail-fast: false`, so one runner's availability or
build failure does not cancel the other. Each installs the official Qt 6.11.3
desktop SDK, verifies
`qmake -query QT_VERSION`, configures CMake with
`-DCMAKE_PREFIX_PATH="$QT_ROOT_DIR"`, and builds:

  * `client_core` (Qt-free portable library — same source the
    Windows / Linux / Android builds compile)
  * `app_chat`, `telegram_like_client`, `app_desktop_store_test`,
    `json_parser_test`, `remote_session_smoke` (also Qt-free)
  * `app_desktop` (Qt Widgets) — packaged as `app_desktop.app`
  * `app_mobile` (Qt Quick) — packaged as `app_mobile.app`

It runs the portable C++ tests and selected service integrations, then checks
the native GUI smoke path with offscreen rendering. Both compiled and loaded
Qt versions must be 6.11.3. Build/runtime logs and smoke artifacts are retained
even when a step fails. CI results must be inspected before claiming macOS
build/runtime acceptance; this does not establish physical system integration,
installer, signing or notarization acceptance.

The Intel job selects preinstalled Xcode 26.3 before recording its environment.
The runner's default Xcode 16.4 failed to compile the existing C++20
`std::stop_token` interface. Build and runtime results still determine acceptance.

Each job records its actual host architecture, macOS, Xcode and SDK versions,
then checks both `.app` executable slices with `lipo` before running them.
Evidence is uploaded as `macos-qt6113-build-runtime-<architecture>`; results
must be assessed separately for Intel and ARM. A queued or canceled job is
unverified. These native builds do not establish a universal package or iOS
acceptance; `app_mobile` here is the existing macOS preview bundle.

The native renderer and prepared archives share one compression dependency.
SDKs exporting `Qt6::ZlibPrivate` use it; otherwise CMake requires the system
`ZLIB::ZLIB` supplied by the macOS SDK. Existing gzip and independent ZIP
interoperability checks run in CI as well.

## One-shot manual build

```bash
brew install cmake ninja
python3 -m pip install aqtinstall
python3 -m aqt install-qt mac desktop 6.11.3 clang_64 --outputdir "$PWD/Qt" \
    --modules qtmultimedia qtshadertools qtimageformats
export QT_ROOT_DIR="$PWD/Qt/6.11.3/macos"
export PATH="$QT_ROOT_DIR/bin:$PATH"
test "$(qmake -query QT_VERSION)" = "6.11.3"
cmake -S . -B build-macos -GNinja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_ROOT_DIR"
cmake --build build-macos --target \
    client_core app_desktop app_mobile \
    app_chat telegram_like_client \
    app_desktop_store_test json_parser_test remote_session_smoke

# .app bundles are at:
ls build-macos/client/src/app_desktop.app
ls build-macos/client/src/app_mobile.app

# Run the C++ tests:
./build-macos/client/src/json_parser_test
./build-macos/client/src/app_desktop_store_test
```

## Bundle properties controlled by CMake

The `if(APPLE AND NOT IOS)` block sets, on each Apple-bundled target:

| Property | Value |
|---|---|
| `MACOSX_BUNDLE` | `TRUE` (Qt's qt_add_executable already enables this) |
| `MACOSX_BUNDLE_BUNDLE_NAME` | "Telegram-like" / "Telegram-like Mobile" |
| `MACOSX_BUNDLE_GUI_IDENTIFIER` | `com.example.telegramlike.<target>` |
| `MACOSX_BUNDLE_BUNDLE_VERSION` | `0.1.0-dev` |
| `MACOSX_BUNDLE_SHORT_VERSION_STRING` | `0.1.0` |
| `MACOSX_BUNDLE_COPYRIGHT` | `Telegram-like Project` |
| `MACOSX_BUNDLE_INFO_PLIST` | path to `deploy/macos/Info.plist.in` |

`Info.plist.in` is a `configure_file()`-style template; CMake substitutes
the `@VARIABLE@` tokens at configure time. `NSAllowsArbitraryLoads` is
true so the dev self-signed TLS cert path works; production builds must
toggle that off and ship ATS-compliant pinned roots.

## Pending

- ~~**Qt framework embedding via `macdeployqt`**~~ — wired POST_BUILD in
  `client/src/CMakeLists.txt` as of M113 (2026-04-29). On macOS, when
  `macdeployqt` is on PATH the build automatically embeds Qt frameworks
  and (for `app_mobile`) the QML modules into the `.app` bundle. Disable
  with `-DTELEGRAM_LIKE_SKIP_MACDEPLOYQT=ON` for CI builds where Qt is
  guaranteed to stay on PATH and you want to keep build-link parity.
- Code signing (`-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY=...`) — gated on
  PA-005 (developer cert procurement).
- `.dmg` packaging — `macdeployqt -dmg` produces it once Qt is embedded.
- Notarization via `xcrun notarytool` — requires an Apple Developer
  account, also PA-005.
- Universal binary (`-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`) — acceptance
  must record the actual runner architecture and produced binary slices.
