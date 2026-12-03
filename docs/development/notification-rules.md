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

The device-local master volume remains separate; see `notification-sound.md`.
Category/peer volume, custom tones and reaction/poll notification functionality
are unfinished work, not implied by policy synchronization.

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
