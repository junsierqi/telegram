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
    fontconfig fonts-noto-cjk \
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
  CI just produces the raw binaries)
- Record current Ubuntu CI build/runtime results and physical desktop
  acceptance; other distributions have no current acceptance evidence
- Wire `windeployqt` analogue (`linuxdeployqt` or `linuxdeploy`) so the
  binary tree is portable, not tied to system Qt
