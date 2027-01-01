# Linux desktop media runtime

Qt 6.11.3's original Linux FFmpeg runtime has no usable CPU H.264 encoder for the
desktop round-video recorder. The optional private runtime adds OpenH264 while
retaining FFmpeg 7.1.5's public ABI, network/OpenSSL support, AAC/MPEG4, VAAPI and
NVENC registrations. The NV codec headers retain the original driver API floor.
Hardware registration does not establish availability of a physical GPU or driver.

`third_party/ffmpeg/linux-runtime.json` pins source archives, their SHA-256 hashes,
configuration, library ABI and notices. The builder checks FFmpeg's source against
all vendored public headers and licenses in `UPSTREAM.json`. It uses native Linux
build tools (`make`, C/C++, NASM, pkg-config, patchelf) plus OpenSSL, VAAPI and DRM
development packages. It never installs tools or libraries into the host system.

```sh
python scripts/build_linux_media_runtime.py --prefix /absolute/private/runtime \
    --cache-dir /absolute/private/cache --jobs 2
python scripts/validate_linux_media_runtime.py --prefix /absolute/private/runtime \
    --evidence-dir /absolute/private/evidence
cmake -S . -B build-linux -GNinja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_ROOT_DIR" -DTELEGRAM_LIKE_PACKAGE_LINUX_DESKTOP=ON \
    -DTELEGRAM_LIKE_LINUX_MEDIA_PREFIX=/absolute/private/runtime
```

Use a new prefix. A complete existing prefix is checksum-verified and reused;
an incomplete or changed prefix is rejected and preserved for diagnosis. Source
downloads are bounded and checked before extraction. Build failures retain their
private partial files. No user cache is deleted automatically. Each installed
codec library uses `$ORIGIN` to resolve its private peers; aliases are relative.

The normal packaging default remains available when the optional prefix is absent.
When supplied, the prefix is verified both at configure time and immediately before
installation. Its libraries are copied after Qt deployment, together with the
manifest and FFmpeg/OpenH264/NV header license notices. Relative custom GNU install
directories remain supported. The standalone Core has no dependency on this runtime.

The public-header probe checks ABI before iterating codec structures, inventories
encoders, decoders, hardware configurations, demuxers, muxers and input/output
protocols, then actually encodes and independently decodes twenty 320×320 H.264
frames without a GPU. `--baseline-lib-dir` additionally compares all original
registrations. The sweep routes evidence and requires
`TELEGRAM_LINUX_MEDIA_PREFIX` on native Linux; other environments report a skip.

Passing this probe does not replace desktop recording, Business authorization,
Python/SQLite persistence, fresh extracted-package execution, TLS certificate
controls, full-page UI review or physical platform acceptance. Those results must
retain their own original assertions and evidence. Payment acceptance is deferred;
Android/iOS and Wallet remain later stages.

The existing recorder starts its media clock on the first accepted video frame.
Later presentation timestamps follow that monotonic clock, including intervals
where input frames were dropped. The displayed time uses the same clock; encoder
startup is kept separate from the original startup watchdog and wall-clock limit.
Native template and ordinary/Business tests retain their two-second action and all
original checks, and additionally require at least 1800 ms in the real encoded
video, independently checked with ffprobe. Silent fixtures do not establish
physical camera/microphone alignment.

For longer custom library directory names, Qt 6.11.3's deployment can exceed the
existing ELF RUNPATH capacity. Its existing `-DQT_DEPLOY_USE_PATCHELF=ON` option
allows those paths to grow; provide `QT_DEPLOY_PATCHELF_EXECUTABLE` when using a
private tool. This option affects staged copies, and the default deployment
configuration remains available.
