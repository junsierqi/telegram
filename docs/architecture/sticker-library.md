# Sticker library contract

The own service stores a public catalogue separately from each account's
favorites, recent selections and installed set IDs. These records persist in
JSON, SQLite or PostgreSQL (schema v31). Existing GIF records are independent.

The authenticated RPCs are `sticker_catalog_request`,
`sticker_catalog_item_request`, `sticker_library_update_request`,
`sticker_set_publish_request` and `sticker_set_withdraw_request`. `actor` must
match the authenticated account. Requests never grant access through actor,
scope, set ID or attachment ID alone.

An empty catalogue query returns favorites, recent selections and installed
sets. Search matches public set titles and sticker filenames/alternative text;
`set_id` opens one public set by opaque ID or short name. Search and set lookup
are mutually exclusive. Pages contain at most 20 sets. Cursors are bound to the
account, query, set lookup, catalogue generation and account revision.

Item lookup and actions require the returned scope and positive revision.
Actions are `favorite`, `remove_recent`, `install` and `record_recent`.
Recent selections describe user selection rather than delivery confirmation.
Writes use revision checks; no-op writes retain their revision. Capacity limits
are own-service policies: 200 favorites, 40 recent selections, 50 installed sets
and 120 stickers per published set. Sticker bytes are limited to 2 MiB.

Explicit publication checks source-message access and document metadata, copies
the source bytes and assigns new catalogue identities. A caller-provided set ID
in a chat document cannot publish or impersonate a public set. Downloaded copies
are checked against their stored size and SHA-256. The client owns codec decoding.

Withdrawing a set requires its owner and revision. It removes installed-set
references. Favorites and recent selections retain their assets; unrelated
accounts lose file access. Once the last reference disappears, state commits
before file deletion. Failed writes restore metadata and retain old files;
failed publication removes its new files. Account deletion removes its library,
cleans unreferenced assets and anonymizes ownership of retained public sets.

Account changes notify other devices with `sticker_library_changed`. Public set
changes notify connected accounts with `sticker_catalog_changed`. The Qt-free
C++ provider validates normalized catalogue values and exposes a local
invalidation sequence. Each view keeps its own account and widget lifetime guards.

SQLite, JSON and isolated PostgreSQL checks cover storage, publication,
authorization, pagination, notifications, rollback, withdrawal, account cleanup
and restart. The pure C++ integration additionally covers a real Python process
restart and a second logged-in device. The desktop selector now uses the real
service for search, set installation, favorites, recent selections and typed
attachment upload. Both the isolated commit candidate and the working tree passed
107 desktop integration scenarios on Qt 6.11.3. Captured selector rendering and
WebP/TGS/WebM decoder checks passed; whole-page desktop acceptance remains open. Mask/custom-emoji catalogues and sticker authoring UI have
separate scope; the regular-sticker selector does not claim those capabilities.

The optional Qt renderer uses pinned upstream tlottie source and FFmpeg public
headers under `third_party/`; their recorded source hashes were checked locally.
Its WebP, TGS and WebM decoder tests passed against the Qt 6.11.3 SDK, including
alpha, timing, rewind, malformed input and resource limits. Desktop CI installs
Rust 1.96.0 explicitly, and Windows CI selects Qt 6.11.3/MSVC 2022. Workflow YAML
was parsed locally; remote CI execution remains unverified. The standalone
`client_core` build does not require Qt or Rust.

Account summaries and the archive index now include the owning account's
favorites, recent selections, installed sets and published sets. Asset metadata
contains checksums and normalized document attributes, never internal blob paths
or base64 file contents. Withdrawn favorites survive restart and remain in the
owner's export; unrelated public sets are excluded. Only the selected archive
section exposes this metadata. The native archive does not yet download the saved
library files themselves. Chat-history export uses normalized attributes for
sticker, animation and explicitly sent file categories; real WebP export was
checked with sticker-only and photo-only selections and original-byte equality.

The shared playback callback lifetime regression reproduces a native access
violation in the prior implementation when a callback destroys its owner.
Callbacks now retain their callable and scope values, check QObject lifetime
after return, and abandon interrupted work after reentrant synchronization.
The focused regression covers synchronous and queued worker callbacks, clear,
scope retirement and same-scope removal. Working-tree and isolated candidate
binaries passed. CI jobs explicitly build and run it; remote execution remains
unverified.

Chat-timeline integration uses the same bounded playback engine with current
provider, actor, account, peer, session and message/document guards. Sticker roles
exclude stale photo/GIF thumbnails and video durations. The pinned native source
uses maxStickerSize 224px (ui/chat/chat.style:170); the current chat sizing retains
that bound. Existing role ordinals and the document-availability API name are
preserved. The real desktop workflow now waits for the uploaded WebP sticker to
decode in the visible timeline, saves its rendering, and checks that a data-change
signal may destroy a test view safely. Whole-page and high-DPI acceptance remain
open; the real catalogue fixtures cover WebP, TGS and WebM chat rendering. The two
animated formats are sent by clicking decoded selector results, read back from
real service history with their exact document attributes and original bytes,
and observed producing different decoded frames in the actual chat timeline.
Both the working tree and the isolated candidate passed 109 desktop workflows.
