# Reaction and poll notification integration

The desktop reference is Telegram Desktop 7.4.4 at
`bf4f714036f21c750d535dab199c811b3f9bfdd4`. The acceptance Qt version is 6.11.3.

## Account preferences

The Python service owns `reaction_notification_settings` inside the existing
durable account settings. Its fields are `revision`, `messages_from`,
`poll_votes_from` and `show_previews`. Sources follow the reference API:
0 means nobody, 1 means contacts and 2 means everyone. Both sources default to
everyone; sender previews default to enabled. Reading defaults does not create
a durable record.

Authenticated clients use `reaction_notification_settings_get_request` or
`reaction_notification_settings_update_request`. The update includes the current
integer revision and at least one changed field. Missing fields remain unchanged.
Zero and false are meaningful values. A stale revision produces
`reaction_notification_settings_conflict`; an unchanged update does not advance
the revision, write storage or emit a push. Successful changes increment the
revision and send the complete `reaction_notification_settings_changed` snapshot
to every session belonging to that account, including the initiating session.
Another account cannot read or receive those preferences.

The existing account settings lock and persistence guard cover the update.
Persistence failure restores the previous in-memory account settings. JSON,
SQLite and PostgreSQL use the existing storage path without a new schema or
parallel settings store. Account export and the Other archive section include
stored preferences; deleting the account removes them.

The Qt-free `client_core` exposes the settings DTO, partial update and typed
owner/session-scoped push parser. Existing providers retain the optional
unsupported-provider default. Desktop asynchronous requests use the existing
Qt request lifetime adapter; responses must still match the account and session
generation. Older GET snapshots cannot replace newer push revisions.

## Desktop behavior

The main Reactions switch is enabled if either source is enabled. Turning it off
sets both sources to nobody; turning it on sets both to everyone. The child page
is titled Notifications for reactions. It offers Reactions to my messages,
Votes in my polls and Show sender's name. Selecting the details of a disabled
source enables everyone directly. An enabled source opens the native contacts /
everyone picker, where Cancel leaves the persisted state unchanged and OK saves
the selected source. A save error retains the draft and permits retry. Initial
load failure exposes retry without presenting local preview data as cloud state.

The production page never reads or writes the `preview/notifications/reactions`
preferences. The preview provider keeps its separate fixture flow. Native chrome
is supplied by the host; the independent desktop controller owns requests,
authoritative snapshots and page lifetime handling.

The pinned visible page has no custom sound selector. Reaction and poll activity
notifications in the reference are silent. Adding an unreferenced sound row would
misrepresent the reference behavior.

## Acceptance boundary and remaining delivery work

Preference integration alone does **not** complete reaction or poll notifications.
The next feature must connect actual reaction and poll vote changes to durable,
account-authorized activity, contact and block filtering, owner-only session
fanout, unread state and desktop notification presentation. Sender visibility,
privacy, silent behavior, duplicate suppression, read changes and restart behavior
need real service/SDK/desktop verification. Provider-dependent delivery remains
explicitly unverified until exercised. Mobile integration follows desktop and
service acceptance; Wallet remains stage four.

Local validators are `scripts/validate_reaction_notification_settings.py` and
`scripts/validate_desktop_reaction_settings.py`. The former runs service tests
without a compiled client and accepts `--binary` for actual SDK integration.
The latter requires a freshly built desktop executable and uses an owned local
service and isolated Qt settings. Hosted CI is a separate verification boundary.

Freeze source inputs before final compilation and runtime verification. If an
input changes during compilation, explicitly recompile that translation unit:
its object may finish after the edit and appear newer despite containing the
earlier source. Check the working tree and complete-index candidate separately,
including their actual page renders; matching source exports alone do not prove
that both executables contain the current implementation.
