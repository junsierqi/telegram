# Manual unread reminders

A manual unread mark is an account-private reminder. It does not create an unread
message, reduce a read marker or resend a read receipt. Python stores and
authorizes it; the static Qt-free `client_core` keeps its ordered canonical state
and cache. Desktop Main and Archive render the same owning account model.

The reference is pinned Telegram Desktop 7.4.4: `addToggleUnreadMark` in
`window/window_peer_menu.cpp`, `Histories::changeDialogUnreadMark` and
`History::readInboxTillNeedsRequest`. Its English labels are `Mark as unread` and
`Mark as read`; `dialogs.style` defines an eight-pixel marked-only dot.

## API and durable state

`conversation_unread_mark_update_request` takes `conversation_id` and a required
exact boolean `unread_mark`. The response type ends in `_response` and returns
these two fields plus the existing private `preferences_state` envelope.
Participant and visibility checks stay in Python. Other participants do not
receive the owner's manual mark. A failed or unchanged command advances no
preference version and emits no successful preference update.

The mark uses the existing per-owner preference revision, event and missed-sync
watermark. It does not advance message history or unread-message cursors. See
[conversation preferences](conversation-preferences.md) for that contract.
New canonical states include boolean `unread_mark`; C++ accepts its absence as
legacy metadata without clearing a known reminder. A present non-boolean value,
foreign owner, conflicting equal version or older update cannot change it.

JSON stores owner/peer rows and SQLite/PostgreSQL use the additive
`conversation_unread_marks` table. PostgreSQL schema version 36 adds the table;
existing `conversation_flags` constraints remain intact. Legacy stores have no
manual marks. Account deletion, saved-chat removal and channel deletion include
the new rows and existing revisions in their cleanup and rollback. Saved-chat
and channel removals acquire persistence before staging changes, so another
whole-state save cannot publish a deletion that later fails.

A real message read clears the manual mark in the same guarded durable operation,
even when its message marker was already reached. A failed save restores marker,
private-read timestamps, changes, mark and preference revision together. The ACK
and actor-private preference event project the accepted state. Independent
ordering prevents an older read or mark ACK from clearing a newer reminder.

## Desktop behavior and adapter support

Marked-only chats retain actual `unread_count == 0`. The chat list displays a dot;
Unread filters include the reminder. Existing aggregate tray/title rules count
one marked-only chat and do not count it again when real unread messages exist.
Muted and count-messages preferences retain their existing behavior.

The menu clears actual unread messages through the existing read API. It clears
a marked-only chat through the new preference API, including empty histories.
Explicit visible, active, unlocked ordinary chat-row activation clears a reminder
without inventing a message receipt. Background account recovery and programmatic
cache restoration do not perform that user action. Archive bulk read uses the
preference API for mark-only peers and real message targets for unread histories.

The operation has an additive `BackendCapabilities.unread_mark` flag and a default
unsupported virtual implementation. The production control-plane backend supports
it. Preview and other legacy adapters currently leave that capability disabled;
the new action is explicitly disabled there rather than returning fake success.
Their existing message-read operations remain available. Further provider parity
is separately tracked.

## Verification

`python scripts/validate_conversation_unread_mark.py` runs real TCP and private
JSON/SQLite fixtures, checking actual counts/receipts, private events, no-op/save
failure, atomic read clearing, empty history, missed sync, bounds and cleanup.
`conversation_preferences_test` checks strict optional metadata, history/cache and
stale state. `validate_account_session.py --binary <account_session_test>` exercises
the real SDK and old read/mark acknowledgements against a temporary Python service.

Native `validate_desktop_account_runtime.py` cases `unread-mark`,
`unread-mark-race`, `unread-mark-archive` and `unread-mark-empty` must pass with
light/dark current frames, SQLite/private cache and cold client recovery. Existing
read, preference, account, send, Archive and Calls workflows remain regression
surfaces. Working tree and full-index candidate require independent checks.

For TASK-165, the working tree and independent full-index candidate passed 56
targeted native workflow commands, 24 service regression runs, independent
Qt-free Core/SDK checks and 130/130 full desktop/service scenarios each. Affected
light/dark menu and Archive frames were inspected before the final overall runs.
Both full native-audio runs exited normally. The initial invocation omitted the
required audio fault-fixture switch; its failures and corrected invocation are
retained separately, without changing product assertions.

These bounded checks do not establish complete desktop pixel parity, all
providers, inactive OS notices/calls, native Android/iOS or Wallet. PostgreSQL
runtime requires an isolated available fixture. The earlier independently
reproduced Qt 6.11.3 WASAPI exit wait remains an intermittent regression risk;
the successful current runs do not prove its root cause has been resolved.
