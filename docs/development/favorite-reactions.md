# Quick Reaction account preference

The existing desktop picker offers `+1`, `heart`, `fire`, `laugh`, and `sad`.
For the project provider, confirmed preferences belong to the authenticated Python
account. The optional Qt-free backend method reports unavailable support for other
providers; their existing local behavior remains available.

`favorite_reaction_settings_get_request` accepts an empty object. It returns
`favorite_reaction_settings_response` with `{revision: 0, emoji: null}` until the
account explicitly saves a choice. Reading never writes or migrates local settings.
The desktop retains its existing account-scoped local value in this unset state.
A missing record is unset; a present malformed record, including a null record,
returns an unavailable error for both reads and saves. It is never silently reset.

`favorite_reaction_settings_update_request` accepts exactly `revision` and `emoji`.
The revision is an integer from zero through 2147483647. A matching current revision
and unchanged choice is a no-op. A changed choice increments the revision after
durable storage; stale or exhausted revisions return
`favorite_reaction_settings_conflict`. Invalid types and unknown aliases return
`invalid_input_payload`. The account comes from the authenticated session.

The private `favorite_reaction_settings` record resides inside `account_settings`.
JSON, SQLite and PostgreSQL reuse the established account-settings persistence path.
The account lock and persistence guard cover validation, staging, storage and
rollback. Unrelated account settings and unknown nested metadata survive updates.
`favorite_reaction_settings_changed` is sent to the owner's sessions after commit
and after both guards are released. Other accounts receive no preference data.

The desktop controller checks provider, actor, session, account scope and generation.
It applies monotonically increasing revisions, preserves an edited draft on errors,
and exposes reload/retry. Confirmed state updates the actual double-click reaction
consumer's account cache. A closed, covered or retired picker cannot initiate Save.
An already dispatched valid save can commit after its picker closes; its late ACK
must not close an unrelated dialog or update another account's view.

Verification entry points:

* `python scripts/validate_favorite_reactions.py` runs owned JSON/SQLite TCP cases.
  Add `--binary <favorite_reaction_sdk_test>` to exercise the Qt-free SDK.
* `python scripts/validate_desktop_favorite_reaction.py --binary <app_desktop>
  --qt-bin <Qt/bin> --expected-qt-version 6.11.3 --evidence-dir <new-directory>` runs
  both stores and themes. Delay, pre-write failure and withheld competing-push cases
  are explicitly owned fixtures around the real service. Successful paths also
  start a fresh client without cached preferences and exercise an actual message
  reaction through the production double-click handler.

The general validator sweep selects the SQLite/light success baseline. Dedicated
platform CI and feature acceptance run the full JSON/SQLite, light/dark and lifecycle
matrix separately; the full feature coverage is not replaced by that sweep baseline.

These commands describe required checks; their presence is not an acceptance result.
Dynamic/custom reaction catalogues, whole-page pixel parity, physical system
integration, installation and complete desktop/service acceptance remain separate.
Payments are retained with acceptance skipped; mobile and Wallet remain later stages.
