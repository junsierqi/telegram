# Chat-folder membership

Python owns account-private folders, permission checks, revisions and durable
settings. The existing `chat_folders_get_request` and
`chat_folders_update_request` operate on the authenticated account; updates carry
`expected_revision` and the complete folder list. Other accounts do not receive
these private settings. The service validates member IDs and folder constraints,
rejects stale revisions and commits or rolls back before another snapshot can
publish staged data. JSON/SQLite reload and failed-publication proof are covered
by `scripts/validate_chat_folders.py`. PostgreSQL runtime needs its own fixture.

## Shared rules and desktop projection

The static Qt-free `client_core` module `folders/chat_folder_membership` uses the
existing `backend::ChatFolder` model. A conversation input supplies its opaque ID,
known category and effective archived/unread/muted state. Effective unread includes
an independent manual reminder; this does not create an unread message or receipt.
Exclusion wins explicit inclusion; explicit inclusion wins category/read/archive/
mute filters. Removing a category match may require an explicit exclusion. A
folder with no category rules cannot lose its last distinct explicit member.
Intent helpers return copies and preserve unrelated fields and member order.
Python still decides authorization, limits, expected revision and durable success.

The explicit local legacy `all` flag is a compatibility input, not a new protocol
field or an inferred contact category. Missing metadata stays unknown. A folder
menu row whose membership cannot be determined is disabled. These rules cover
the fields exposed by this project's folder model, not every conditional feature
of the official provider.

The reference is pinned Telegram Desktop 7.4.4: `addToggleFolder` in
`window/window_peer_menu.cpp`, `ChangedFilter` and `FillChooseFilterMenu` in
`boxes/choose_filter_box.cpp`, and `ChatFilter::contains` /
`CanRemoveFromChatFilter` in `data/data_chat_filters.cpp`. Its label is
`Add to folder`; the old project `Show in folder` only selected built-in tabs.

Main and the independent Archive use their account owner's loaded folder state.
The submenu shows real custom folders with checkmarks and a disabled final-sole
removal. Clicking an unselected row changes that target's membership without
opening its chat. Production revision-zero state is authoritative and does not
silently import local legacy folders; the existing editor retains its explicit
migration path. Preview uses its separate account-scoped local settings. Other
unsupported adapters do not receive a fake successful membership action.

Requests capture the original folder snapshot and expected revision. A refused
save retains accepted presentation. A conflict reports the failure and reloads;
it never silently overwrites a newer other-device update. Older successful ACKs
cannot replace newer folder revisions. Provider, generation, actor, scope,
window lifetime and lock checks prevent replies from repainting another account
or a retired view. Accepted current-owner metadata still settles while locked;
rendering waits until unlock. A closed Archive source does not discard an
accepted update to its live owner. Returning or restarting reloads authoritative
service state.

## Acceptance commands and boundaries

`chat_folder_membership_test` checks source-derived shared-rule boundaries without
Qt. Linux and Windows CI build and execute it alongside the existing portable
targets; see [client core checks](client-core-tests.md).

Native `validate_desktop_account_runtime.py` cases `folder-membership`,
`folder-failure`, `folder-conflict`, `folder-race`, `folder-old-ack` and
`folder-archive`, `folder-locked` and `folder-closed` exercise actual owned menus, tabs, real
passcode lock/unlock and account rows through the
typed SDK, real TCP, private SQLite and cold client recovery. Controlled failed
saves and held ACKs are fixture-only timing/failure injection around real work;
deadlines and production outcomes are not replaced. Current affected light/dark
frames, independent working-tree/index checks and final overall regression are
required before accepting the node.

Source-only sidebar/CI checks do not establish runtime or pixel parity. Remaining
mute/independent-window/conditional history and membership menus, whole-page
visual acceptance, provider/service completeness, hosted CI, PostgreSQL runtime,
native Android/iOS and Wallet remain separately tracked. Earlier intermittent
Qt WASAPI shutdown evidence remains a risk despite recent full clean-exit runs.
