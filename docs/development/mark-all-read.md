# Account and archive read-all

The account row's context action and Archive's read action share the Qt-free
`chat/mark_all_read` planner and executor. The desktop captures the owning retained
session and settles each actual receipt through `AccountSession` on the GUI thread.
Switching accounts does not transfer the operation to the newly active account.

The planner follows the fixed Telegram Desktop 7.4.4 reference: include the archive,
for the account action exclude muted chats without effective mentions when the global
unread-counter preference excludes muted chats, and confirm only above 1000 unread
messages. Archive read-all includes muted chats regardless of that global preference,
matching AddChatListAction's default Include mode. The folder badge setting is separate. Manual marks
contribute an action but do not inflate the message confirmation threshold.
Mention-only chats do not create an ordinary inbox read action. The existing portable
notification policy resolves explicit and inherited category/exception mutes from the
owning account's accepted rules. Unknown policies are excluded when filtering muted
chats; Saved Messages remain unmuted as in the existing account badge policy.

The executor requests one latest visible row per captured conversation through the
existing history API. It never guesses the tail from sparse local history or merges
that single row into normal history. It marks the returned tail once. Messages
arriving after that lookup remain governed by the server's monotonic read marker
and the returned unread count. Visible deletion tombstones remain valid server inbox
positions, so a deleted latest message does not block reading earlier messages.
Manual-only reminders use the existing preferences API even when history is
nonempty; clearing one does not invent an inbox read position. Existing Python authorization, persistence and rollback remain
the authority; there is no duplicate global read-all endpoint or unread store.

Operations are individually durable, so a batch may partially succeed. Failed,
malformed or ambiguous replies do not clear local counters. There is no automatic
retry which could silently pick a later tail. Another explicit action can retry.
Text mentions and unheard voice/video-note contents retain their independent read
state. A read-all operation never sends a mention or media-contents receipt.

TASK-242 validation passed for this bounded feature: the actual Qt 6.11.3 desktop
build and isolated Qt-free Core build, portable fixtures, real Core/Python TCP
integration with JSON and SQLite reload, and light/dark native account menus and
archive workflows. Candidate desktop components were compiled separately; their
unchanged sources were checked by hash against the final tree. There is no claim
of a separately linked full candidate application. Actual native frames were
inspected. The resumed original overall regression exited normally with 130/130
scenarios and the original native-audio requirement and 300-second application bound.
Evidence is retained under `artifacts/mark-all-read-*-v5` and
`artifacts/mark-all-read-overall-resumed-v6`. Earlier failed fixtures and interrupted
overall evidence remain separate. These automated Qt window checks do not replace
manual Windows or full-page pixel acceptance.
Other account context commands, cross-account windows, remaining desktop pages,
mobile clients and Wallet are outside this slice and remain open.
