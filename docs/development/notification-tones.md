# Custom notification sounds

The reference is Telegram Desktop 7.4.4, especially `api/api_ringtones.cpp`,
`boxes/ringtones_box.cpp`, the history context menu, and
`window/notifications_manager.cpp`. Source defaults are 100 KB, five seconds,
and 100 saved sounds per account. Upload accepts MP3. Saving an existing chat
attachment also accepts short voice/music OGG and WAV, with service-side
conversation visibility, deletion, expiry and media-kind checks.

## Ownership and storage

`NotificationTonesService` owns catalogue permissions and mutations. IDs are
opaque account-owned identifiers. Upload deduplicates identical bytes per
account using SHA-256; sharing the same chat audio does not share ownership.
Saving chat audio creates a separate blob that survives removal of its source.
Descriptors expose filename, MIME type, byte count, actual decoded duration,
hash and creation time. They do not expose the owner or storage key.

JSON snapshots, normalized SQLite rows and PostgreSQL schema 33 retain tone
metadata. Blob storage uses the configured attachment directory with separate
tone keys. Failed metadata writes restore catalogue, rules and revisions and
discard newly created blobs. Successful deletion removes references in the same
metadata transaction before discarding the blob. Account deletion uses the
existing post-commit orphan cleanup; exported account metadata includes only
the account's tone descriptors.

## Decoder deployment

FFmpeg must be available on the service PATH, or configured through
`--notification-audio-decoder` / `TELEGRAM_NOTIFICATION_AUDIO_DECODER`.
The service invokes it without a shell, permits only pipe protocols, forces the
declared audio demuxer, and decodes mono 16 kHz PCM just beyond the duration
limit. Actual sample count determines acceptance. The process has a timeout;
missing or failed execution reports unavailable. Client duration metadata is
not evidence of a short sound. No new Python codec package is required.

The catalogue advertises `upload_available` only when both the decoder and blob
store are configured. Default and No sound do not depend on custom upload.

## Shared API and desktop

The Qt-free `client_core` API provides catalogue, upload, get, delete and
save-message operations. Protocol errors append existing enum ordinals. Old
notification requests and responses retain their shapes when custom IDs are
absent. Category selections use `category_tone_id`; peer selections use
optional `tone_id`, where explicit empty means Default and missing preserves
legacy edit semantics. Service catalogue and rule pushes are account-bound.

The desktop caches at most the bounded account catalogue, verifies content
size and SHA-256 before playback, and fences asynchronous results by provider,
authenticated identity and session generation. Incoming playback falls back to
the embedded default when custom bytes are unavailable, matching the pinned
source. Device-local category/peer/master volume retains its existing
replacement precedence. Cloud tone selection remains separate from local
volume persistence.

## Verification

`validate_notification_tones.py` runs owned TCP/audio/blob/policy/lifecycle
workflows against JSON and SQLite, and optionally the actual Qt-free SDK
executable. Its reusable `verify(pg_dsn=...)` covers PostgreSQL. Decoder timeout
and execution failures are explicit injected failure cases; normal media
validation uses actual FFmpeg. The standalone desktop player test decodes
default/custom/default source changes with muted actual output.

The native regression runs nine cases in light and dark against both the
actual worktree and the complete-index candidate: normal operation, failed
upload/save/delete and retry, deletion, closed/stale/covered responses, and a
delayed catalogue. It exercises the real MP3 picker, category and peer policy,
duplicate upload from No sound, volume visibility, actual chat voice context
Save, incoming custom decoding, reopen and Cancel. Captures require stopped
animations and completely visible sliders/percentage labels. Clicking an
already selected sound previews again; opening/rebuilding a list does not.

The local TASK-106 milestone also passes the previous notification/volume/
freshness/master checks, full preview and 130 desktop workflows independently
in both trees. This verifies this feature, not global desktop/service completion.
The CI follow-up must explicitly bootstrap the FFmpeg CLI and select the new
service/SDK checks before publishing. Hosted CI, external push delivery,
physical speakers, official-provider compatibility and native mobile clients
are separate acceptance and are not established by these local fixtures.
