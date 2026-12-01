# GIF library contract

The own-service provider uses `gif_catalog_request`, `gif_catalog_item_request`
and `gif_library_update_request`. The shared `media::GifPage` and `media::GifItem`
values are independent of Qt and this wire protocol. An official Telegram provider
must map its own document identities and authorization into those values.

All requests require an authenticated session. `actor` must match its account.
An empty query returns saved GIFs without pagination. A nonempty query searches
saved GIFs and animated documents in chats the account can currently access.
It does not query a global GIF provider. Queries accept at most 4096 UTF-8 bytes
and reject invalid Unicode. Search pages contain at most 30 items;
`next_offset` is opaque and bound to the account, normalized query and library
revision.

Item lookup and mutations require the returned `scope` and positive `revision`.
The scope is context, not a credential. Stale mutations return
`gif_library_conflict`. Saved-library capacity is 200 items, with an 8 MiB limit
per copy. A full library returns `gif_library_limit`.

Saving creates a private owned copy. Deleting the source message cannot remove
that copy, and another chat participant cannot fetch it by its saved attachment
ID. Reads verify the stored size and SHA-256. Source access is checked again
before copying. A failed state write restores the previous library and removes
the new blob. Removing an item commits state before discarding its detached blob.

The service persists library revisions and records in JSON, SQLite or PostgreSQL
(schema v30). Account deletion includes the library in its staged transaction and
cleans its files after commit. Metadata export excludes internal storage keys
and inline bytes. Full desktop archive inclusion of saved GIF files is pending.

Successful changes notify the account's other connected devices through
`gif_library_changed`. The C++ provider exposes a local invalidation sequence;
the desktop rereads the catalogue when that sequence changes. This sequence is
not the persisted revision. Every selection still performs item lookup and
attachment authorization before sending.

SQLite, JSON and isolated PostgreSQL tests cover permissions, rollback,
pagination, restart, integrity, metadata export and account cleanup. The no-Qt
C++ integration covers a real Python process restart and a second logged-in
device receiving library changes. Desktop runtime evidence is tracked separately
in `service-data-coverage.md`.
