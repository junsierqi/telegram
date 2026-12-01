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
restart and a second logged-in device. Desktop selector integration and acceptance
are still pending. Mask/custom-emoji catalogues and sticker authoring UI have
separate scope; the regular-sticker selector does not claim those capabilities.
