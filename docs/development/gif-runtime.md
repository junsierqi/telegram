# Composer GIF runtime acceptance

The desktop GIF search, private saved copy, remote removal and actual send use
the shared SDK and Python service. The focused `--ui-gif-runtime-smoke` mode and
the overall workflow call the same native test module; the focus mode is not a
second implementation or a fixture backend.

`scripts/validate_desktop_gif_runtime.py` starts a disposable TCP service with
SQLite and attachment storage, checks loaded/compiled Qt versions, records the
platform and exact executable, and retains runtime traces and frames. It checks
two independent authenticated sessions for save/remove, distinct source/sent
animation attachments and SQLite reload of the resulting messages/library.
The media input is declared synthetic H264, not real Telegram or user content.

Internal GIF cell properties report request, discard, decoding, playback and
error state alongside the existing real decoded-frame count. They are diagnostic
observations, not successful fake frames or user-facing protocol details.
Context, actor and viewport checks remain authoritative; they must not be removed
to obtain a passing test. Traces distinguish a hidden/stale selector from missing
data, a discarded reply or a decoder failure.

The Windows failure exposed video metadata parsing on a foreign `std::thread`
in the timeline thumbnail path. The exact old function stalls on native Windows
and can prevent the concurrently opened GIF decoder and shutdown from advancing;
the same input passes on the GUI thread or Qt thread pool, and on an offscreen
foreign thread. Basic Qt, the exact production player and the production GIF
panel with real SDK/TCP/SQLite also pass in simple hosts. These observations
distinguish the thread-ownership defect from a global Qt or codec failure.

`media/video_details_probe` owns the Qt decoding thread and returns the existing
duration, audio flag, GIF classification, dimensions and thumbnail. It preserves
the original five-second parse deadline. Callers may be GUI, ordinary C++ or Qt
worker threads; the helper joins its owned thread before returning. The existing
frame conversion function keeps its public name and rotation/mirror behavior in
the same small media module. No Qt type or platform decoder enters `client_core`.
`video_details_probe_test` exercises those caller types, invalid input and clean
teardown on native Windows and offscreen before the whole application build.

Native and offscreen composer results must still be checked separately, including
the original full-workflow failure, remote state and process shutdown. Component
results alone do not accept the composer path. Qt remains 6.11.3 and the desktop
reference remains Telegram Desktop 7.4.4. No complete desktop/service, mobile or
Wallet acceptance follows from a GIF result alone.
