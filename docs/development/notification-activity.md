# Reaction and public-poll activity

Reaction preferences and actual activity delivery are separate workflows. The
Python service owns message activity, unread markers, permissions and persistence.
The portable `client_core` parses typed activity and merges ordered changes. The
desktop controller displays verified activity without generating message objects.

## Service contract

`notification_activity_list_request` returns an owner-only, paginated snapshot,
including read tombstones. `notification_activity_get_request` rechecks the exact
event against current permissions and notification policy before presentation.
`notification_activity_read_request` acknowledges exact event IDs; stale IDs never
clear a newer reaction. `notification_activity_changed` reaches the owner's
sessions only. Pagination is bounded to 100 items and a 512 KiB encoded budget.

Activity is stored with its source message through the existing message/poll
transaction. JSON, SQLite and PostgreSQL message payloads preserve this metadata.
Failed writes restore the activity, source reaction/vote and change journal.
Blocked-user changes use the account lock and restore the previous list on failure.
Deletion removes private activity referencing the deleted account. Public exports
do not expose these private notification records.

Anonymous polls and polls with hidden results never expose voter activity. Self
actions and unchanged votes do not create notifications. Source None/Contacts/All,
blocked actors, reactor-private mute rules, account master enable and preview
settings are authoritative. Muting the target group alone does not suppress a
reaction from an otherwise eligible private actor, matching the pinned reference.

## Desktop presentation

Initial snapshots are quiet. Live events require a fresh targeted server check;
old session callbacks and read markers cannot resurrect a card. Transient errors
retain unread state and retry within a bounded policy. Notification clicks navigate
to the real message and acknowledge through the SDK. Read failures leave the event
unread until a successful retry. Closing a card does not mark it read.
Disabling desktop banners does not disable visible-message read acknowledgements;
the actual foreground message and account/lock checks still govern those reads.

Reaction and poll notifications are silent in the pinned Telegram Desktop 7.4.4
`computeSkipState` implementation. Each kind has a separate one-hour cooldown per
message. Cards use existing desktop assets, emoji atlas, themes and shared stacking.
They have no invented reply controls. Sender/content privacy applies to both the
painted card and its accessible description.

## Verification

Run `python scripts/validate_notification_activity.py` for the real TCP JSON and
SQLite service checks. Add `--binary <notification_activity_test>` for actual
Qt-free SDK integration. Running the portable executable without arguments checks
the parser and activity merge state, including live events during synchronization.

Run `python scripts/validate_desktop_notification_activity.py --binary <app_desktop>
--qt-bin <Qt bin> --expected-qt-version 6.11.3 --case all --theme light` and repeat
with `--theme dark`. The native harness drives actual incoming reactions/votes,
privacy, quiet restore, stale/read-before-popup callbacks, failed reads/verification,
covered modals, controller closure and per-kind cooldowns against owned SQLite.
Source and binary hashes are recorded with captures and durable reload results.

Freeze C++ inputs before compiling and wait for the build to finish before starting
native checks. Preserve any user preview executable in a separate output directory.
An isolated candidate and the actual working tree require independent verification.
These checks do not establish whole-application visual parity, physical-device
delivery, hosted CI success, mobile provider delivery or completion of mobile UI.
