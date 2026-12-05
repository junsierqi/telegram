# Recurring scheduled messages

The shared Core/Python contract adds optional `schedule_repeat_period`, in seconds.
Zero/missing means one-off. Production accepts86400,604800,1209600,2592000,7862400,
15724800 or31536000. A nonzero interval requires a positive scheduled intent.
The short Test DC intervals are not enabled in the production service.

The existing account-features response advertises `scheduled_repeats_supported`.
The SDK checks this before mutating a repeating send/upload, so an older server
cannot silently create a one-off message. This capability grants no permission.
Python separately requires an actual Boolean Premium entitlement. Ordinary
account-feature updates cannot grant Premium. Tests provision only owned local
accounts; they do not establish subscription purchase or billing integration.

Recurring intent is implemented for text/replies/formatting and single configured
attachments, including animation/video metadata. Other structured message and
forward/album paths must receive their own complete provider/UI integration;
an unsupported path must retain the draft and fail explicitly. Completing the
Core/service milestone does not complete the desktop recurring UI feature.

An occurrence and its next queued copy commit in one existing state transaction.
The next timestamp is delivery current time plus interval, not the old timestamp
plus interval: restarting after downtime does not flood every missed occurrence.
The new copy has a new message ID and copies content/reply/formatting/media only;
it does not inherit the previous request ID, expiry or delivery bookkeeping.
Queued metadata and future content remain owner-private. Public delivered rows
have interval0; the owner receives an authoritative new queue snapshot.

The same rule covers automatic delivery, manual Send Now and an upload completed
after its original scheduled time. A failed persistence write restores the
original message/replies/change sequence without a surviving future copy or heap
entry. A queue notification failure after commit does not undo a successful send.
Existing scheduled revision and account/context guards still apply.

Rescheduling through the original SDK method preserves the interval. The additive
concrete SDK overload accepts an optional interval: absent preserves,0 disables,
positive requires Premium. Existing public signatures remain. The desktop provider
and dialog integration is described below. Deleting the current queued copy stops
that repeating series. Project entitlement policy: an already accepted occurrence
may deliver once after revocation, but no further occurrence is created; disabling
an existing interval remains allowed. This policy is explicit rather than an
unverified claim about every closed-source Telegram server boundary.

Text operation fingerprints include a nonzero interval. The zero form preserves
accepted legacy fingerprint bytes, including after an existing operation's time
has passed. A copied occurrence has no original operation key. Shared wire/store
and outbox/cache DTOs retain the interval; missing legacy fields load as0 and
malformed/nonproduction values are rejected before replacing good data.

The preexisting low-level gateway response and backend model declared identical
remote rendezvous candidate types under one public transport name. Composing the
new SDK/wire test exposed the redefinition. The gateway now reuses the identical
backend model with the same public name, field names/order/types. Rebuild static
Core consumers together, as required for additive message DTO fields as well.

`recurring_schedule_test` is a Qt-free console target. Its unit mode checks
strict options/JSON, legacy request/cache defaults and malformed metadata.
`validate_recurring_schedule.py` runs it against two separate real Python service
processes sharing SQLite and actual blob storage. It checks all production
periods, replay/conflict, real owner updates and recipient privacy, file bytes
after restart, Send Now, period edits, cancellation and entitlement revocation.
JSON/SQLite save-fault and concurrent-release probes, a controlled clock and
old-capability/malformed response boundaries are explicitly test fixtures;
successful service records and acknowledgements are never synthesized.

Reference evidence: pinned Telegram Desktop7.4.4 schedule box and
`ui/boxes/choose_date_time.cpp`; public semantics checked2026-12-04 at
[Scheduled messages](https://core.telegram.org/api/scheduled-messages) and
[TDLib scheduling state](https://core.telegram.org/tdlib/docs/classtd_1_1td__api_1_1message_scheduling_state_send_at_date.html).
The public API is newer than the pinned UI source; no newer UI or constructor IDs
are imported by this contract. Official-account/entitlement edge verification,
the remaining desktop and service features, native mobile and Wallet remain open.


Desktop integration uses the existing reliable text/reply/formatting outbox and
the retained single-file/stash send options. Failed repeating text/stash requests
keep the native time/period form until actual acknowledgement. Preview, grouped
multi-file, forwarding and other unsupported paths retain drafts rather than
discarding recurrence. Single-message reschedule exposes the original Repeat
chooser; batch time edits preserve each message's individual interval through the
legacy provider method. The additive provider overload fails explicitly unless
implemented. Scheduled bubble footer text follows the pinned source's lowercase
daily/weekly/biweekly/monthly/3-monthly/6-monthly/yearly labels and participates in
the existing measurement/painting path; delivered messages have no repeat prefix.

`validate_desktop_recurring_schedule.py` exercises actual native dialogs and the
current production push handler with the real SDK/Python/SQLite path. Owned local
entitlement changes and an omitted capability field are explicit test controls.
They do not fabricate successful messages or replace the live snapshot handler.
The fixture checks permission failure/old-capability draft retention, formatted
reply, text/file stash, two configured uploads, owner push replacement from a
secondary device, distinct periods under batch time edits, native period change,
disable, Send Now and deletion. Runtime proof and full-page acceptance remain
separate from these implementation contracts.


Reply previews resolve an available target from the same conversation's existing
cache even when the scheduled/regular display filter excludes its row. Body,
sender label and color seed share the same target lookup; existing deleted,
spoiler and media/text preview rules remain. Switching the selected peer cannot
resolve a previous row's target through the new peer. No rendering-time network
request or additional global reply cache is introduced. Genuinely unloaded or
unavailable targets keep their explicit placeholder; completing that fetch path
is a separate service/UI requirement.

The model builds a private ID-to-position index during its existing cache
traversal and clears it on every reset. Reply role queries do not rescan history
or duplicate message bodies. Only targets referenced by visible replies are
indexed, so views without replies allocate no lookup entries. Account/peer
identity, position bounds and the
actual target ID are checked before dereference. Owned Qt fixtures cover stale
positions, scope switches and index reset, plus a 5,000-message/10,000-query cost
measurement. That measurement is separate from whole-workflow timing evidence.
