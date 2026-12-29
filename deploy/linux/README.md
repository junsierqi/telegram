# Linux desktop build path

Desktop acceptance uses the official Qt 6.11.3 SDK for the Qt Widgets
`app_desktop` and host Qt Quick `app_mobile` preview. Current hosted build
and runtime results must be inspected; older Qt 6.4 scaffolding evidence
does not establish acceptance of the current source. The configured CI uses:

- Ubuntu hosted Linux with its recorded GCC version
- Qt 6.11.3 (official desktop SDK)
- CMake, Ninja and Rust (CI pins Rust 1.96.0)
- System zlib development headers and library (`zlib1g-dev`)
- Fontconfig and CJK fallback fonts (`fontconfig`, `fonts-noto-cjk`)

The CI workflow (`linux-cpp` job) covers the no-Qt portable targets on
every push; `linux-desktop` builds `app_desktop` + `app_mobile`, runs the
native GUI offscreen and requires compiled/loaded Qt 6.11.3. Configure,
build and runtime logs are retained on failure. This does not establish
physical desktop integration or installer acceptance.

## One-shot install + build

```bash
sudo apt-get install -y \
    build-essential cmake ninja-build python3-venv libgl1-mesa-dev zlib1g-dev \
    fontconfig fonts-noto-cjk xvfb xauth \
    ffmpeg libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 \
    libxcb-xinerama0 libxcb-xkb1 libxcb-render-util0

python3 -m venv .qt-tools
.qt-tools/bin/python -m pip install aqtinstall
.qt-tools/bin/python -m aqt install-qt linux desktop 6.11.3 linux_gcc_64 \
    --outputdir "$PWD/Qt" --modules qtmultimedia qtshadertools qtimageformats
export QT_ROOT_DIR="$PWD/Qt/6.11.3/gcc_64"
export PATH="$QT_ROOT_DIR/bin:$PATH"
test "$(qmake -query QT_VERSION)" = "6.11.3"
cmake -S . -B build-linux -GNinja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_ROOT_DIR"
cmake --build build-linux --target app_desktop app_mobile \
    client_core json_parser_test app_desktop_store_test \
    app_chat telegram_like_client remote_session_smoke

./build-linux/client/src/json_parser_test
./build-linux/client/src/app_desktop_store_test
```

## Runtime fonts

The original Open Sans assets cover the Latin UI; Chinese text also needs a
system fallback font. Keep `fontconfig` and `fonts-noto-cjk` installed when
running the desktop, including offscreen acceptance. CI records the resolved
Chinese family with `fc-match -f '%{family}\n' ':lang=zh-cn'` and retains
`platform-cjk-font.log`. Native language checks inspect actual shaped glyphs
and keep glyph/font diagnostics; text equality alone does not prove readability.
Distribution packages remain pending and must carry these runtime prerequisites.

## Output binaries

| Target | Path | Notes |
|---|---|---|
| `app_desktop` | `build-linux/client/src/app_desktop` | Qt Widgets shell — same source as Windows |
| `app_mobile` | `build-linux/client/src/app_mobile` | Qt Quick shell, also runs as desktop preview |
| `app_chat` | `build-linux/client/src/app_chat` | Console CLI (no Qt) |
| `telegram_like_client` | `build-linux/client/src/telegram_like_client` | Legacy demo |
| `app_desktop_store_test` | … | C++ store regression suite |
| `json_parser_test` | … | C++ JSON parser tests |
| `remote_session_smoke` | … | Negative-path round-trip for remote-control RPCs |

## Source-version notes

The renderer and prepared archives share the same compression dependency.
Qt SDKs exporting `Qt6::ZlibPrivate` use it; system-zlib SDKs use CMake's
`ZLIB::ZLIB`. Existing gzip corruption/bounds and independent ZIP
interoperability tests remain mandatory.

Two retained source compatibility points for older Qt builds are:

- `qt_policy(SET QTP0001 NEW)` is gated behind `if(COMMAND qt_policy)` in
  `client/src/CMakeLists.txt` — Qt 6.4 simply uses the default `:/qt/qml/`
  resource prefix, which is what we want anyway.
- `QQmlApplicationEngine::loadFromModule` is Qt 6.5+. The `app_mobile`
  entrypoint falls back to `engine.load(QUrl("qrc:/qt/qml/TelegramLikeMobile/Main.qml"))`
  when built against older Qt.

## .desktop file

`telegram-like.desktop` ships an XDG-compliant launcher entry. A future
distribution-package milestone would install it under `/usr/share/applications/`
together with an icon at `/usr/share/icons/hicolor/256x256/apps/telegram-like.png`.

## Pending

- Build a `.deb` / `.rpm` / AppImage (currently no package format wired —
  DEB/RPM/AppImage are not wired; the opt-in TGZ runtime below is separate)
- Record current Ubuntu CI build/runtime results and physical desktop
  acceptance; other distributions have no current acceptance evidence
- Assess actual target Qt 6.11.3 runtime deployment and archive results below;
  source/configuration checks alone do not establish package acceptance

## Opt-in Qt 6.11.3 runtime archive

Native Linux builds can enable `TELEGRAM_LIKE_PACKAGE_LINUX_DESKTOP` (default
`OFF`). This requires the exact Qt 6.11.3 SDK and `patchelf`. Qt's native CMake
deployment copies its runtime libraries, plugins, translations and `qt.conf`;
CPack packages the `DesktopRuntime` component. Other platforms and standalone
Qt-free Core builds keep their existing default behavior.

```bash
cmake -S . -B build-linux -GNinja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_ROOT_DIR" -DTELEGRAM_LIKE_PACKAGE_LINUX_DESKTOP=ON
cmake --build build-linux --target app_desktop --parallel 2
# Choose a new owned prefix; do not overwrite an existing installation.
stage="$PWD/artifacts/linux-runtime-stage"
test ! -e "$stage"
cmake --install build-linux --prefix "$stage" --component DesktopRuntime
cpack --config build-linux/CPackConfig.cmake -B artifacts/linux-runtime-package
xvfb-run -a -e platform-package-xvfb.log -s "-screen 0 1280x1024x24 -nolisten tcp" \
    python scripts/check_linux_package_runtime.py --package-dir "$stage" \
    --archive artifacts/linux-runtime-package/telegram_like_linux_desktop_0.1.0_x86_64.tar.gz \
    --evidence-dir artifacts/linux-runtime-package/evidence
```

Use the archive name CPack reports for other existing project versions or native
architectures. Its extracted `bin/app_desktop` uses an origin-relative library
path. The desktop entry, icon and existing third-party notices are included;
copying these files does not itself register or accept a physical desktop launch.
This archive still uses the host's non-Qt runtime prerequisites, including its
compatible libc, graphics/audio libraries, OpenSSL, libsecret, DBus/keyring and
font support. It is not evidence for every Linux distribution.

The package check uses the shipped `xcb` platform in an owned virtual display.
`xvfb` and `xauth` are test prerequisites; `xvfb-run -a` selects its own display
and cleans its server and authority file after the command exits. Its stderr is
retained in `platform-package-xvfb.log`. This does not establish physical desktop
integration. The package payload does not gain a test-only platform plugin.

The checker compares every regular file/link and executable bit with the archive
without extracting it, then launches the installed app from an owned scratch
working directory. Qt SDK/loader variables are removed only in the child;
`ldd` and actual loaded Qt/xcb-plugin paths must resolve inside the package.
The original GUI smoke renders its preview-provider pages and requires compiled
and loaded Qt 6.11.3. Logs, exact hashes and original frames are retained in CI
under `artifacts/linux-runtime-package`; real service behavior has its own tests.
Actual hosted package results, DEB/RPM/AppImage, physical desktop integration,
macOS delivery and complete first/second-stage acceptance remain separate.
