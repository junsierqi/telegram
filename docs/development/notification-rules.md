# Authoritative desktop notification rules

Account notification and preview flags are part of the versioned rules returned
by the service. Changing either flag through account settings advances the rules
revision once in the existing locked save transaction. Categories, exceptions
and category mutes are retained. No-op and unrelated saves retain the revision;
failed persistence restores the previous account data and revision.

The Qt-free transport uses one decoder for RPC notification rules and typed
`notification_rules_changed` events. Events must match the authenticated session
and user and contain the full account flags and categories. Invalid ownership,
shape or permission values cannot update the desktop snapshot. Older RPC
snapshots cannot replace a newer pushed revision.

Desktop message notifications wait while initial project-service policy is
unknown. Waiting does not mark a newly arrived message as handled. A successful
policy load processes it once if allowed, or suppresses it under the account,
category, peer, silent-message, read and foreground checks. Preview-provider
behavior is unchanged. Requests are coalesced for each provider/account
generation; a failed unknown-policy load retries with a one-second cooldown.
Callbacks and retry timers from an old account cannot update a new account.

Device-local master/category/peer volumes remain separate; see
`notification-sound.md` for their account/server isolation and playback precedence.
Custom tones and reaction/poll notification functionality remain unfinished work,
not implied by policy synchronization.

Run `scripts/validate_notification_rules.py` for real TCP JSON/SQLite policy,
version, no-op, rollback and reload checks. Pass `--binary` naming the Qt-free
`notification_rules_test` executable for actual SDK typed-push and conflict
checks; the executable also runs malformed-event and ownership checks.

`scripts/validate_desktop_notification_rules.py` drives an actual Qt client with
owned accounts and explicitly muted audio output. It withholds real policy RPC
responses and observes both actual message receipt and queued UI completion.
Cases cover enabled initial policy without dropping a pending notification,
failed initial policy/retry with notifications disabled, and late responses in
both directions after real account preference updates. This verifies playback
requests and policy ordering; physical speaker audibility is separate acceptance.

## Category and conversation Default / No sound

`category_sounds` contains private/groups/channels default sound flags. The
optional update field `category_sound_enabled` changes a category through the
existing revision/rollback transaction. Missing data or old responses default
to enabled. Malformed supplied values are rejected. Account-level notification
or device master sound suppression remains separate.

Peer exceptions append `inherit_sound` without changing the existing boolean
`sound_enabled` field. Old stored rows and old requests retain explicit sound
behavior (`inherit_sound=false`). New untouched desktop exceptions inherit the
category; editing mute/preview alone preserves that relationship. Reads resolve
the effective `sound_enabled` value while retaining the inheritance marker.
An explicit peer Default or No sound overrides the category's sound flag.

Actual category and header sound actions use the service. Tone-dialog drafts
commit on Save; errors retain the dialog for retry. Valid completed saves update
the account cache even after the initiating dialog closes. Closed/stale UI
callbacks cannot alter a new view; a covered successful dialog waits until its
own card is active before closing. Unscoped legacy local/preview preferences are
not silently interpreted as authenticated cloud data.

`validate_desktop_notification_tones.py` covers native controls and real incoming
messages with owned SQLite/TCP accounts, muted audio, failed-save and held-response
fixtures. The service/SDK regression covers category defaults, inherited and
explicit overrides, no-op/version conflicts, rollback/no fanout, old stored rows
and reload. Local push-queue sound descriptors are fixture evidence; external
FCM/APNs delivery and physical speakers remain separate acceptance. Device-local
category/peer volume is described in `notification-sound.md`. Custom-tone APIs,
ownership, optional rule IDs and desktop acceptance are tracked in
`notification-tones.md`. That local feature milestone passes its native and
overall regressions; reaction/poll notification preferences and delivery remain
separate required work.
