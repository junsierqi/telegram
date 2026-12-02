# Conversation history pagination

The shared provider's `conversation_history_page` retains its public signature.
It sends the existing `conversation_sync` request with an optional
`conversation_ids` array containing the selected conversation. Omitted or null scope
retains full synchronization, including serialized default Python payloads. Explicit empty scope returns an empty delta, not
an authoritative empty account snapshot. Scope accepts at most 1000 unique,
nonempty UTF-8 identifiers, each at most 256 encoded bytes. Invalid scopes and
inaccessible selections fail before returning any conversation data.

The service limits the response and its removed-conversation metadata to the
scope. Per-conversation history limits and before cursors retain their existing
behavior. The C++ provider also filters broad replies from older services that
ignore the extension. Missing selected conversations, duplicate selected
descriptors and malformed conversation arrays fail instead of reporting success.
This is additive compatibility for our control-plane protocol; it does not
establish official Telegram provider compatibility.

Previously a page for one conversation could return full snapshots of other
conversations. Applying that page to the shared store reset those conversations'
history cursors. An owned TCP reproduction is retained in
`artifacts/history-page-scope-original.log`. The regression checks independent
cursors through the real C++ provider and shared store, as well as JSON/SQLite,
legacy full sync, empty/invalid/private scopes and broad/malformed replies.

Desktop pending history requests also include the session generation. An old
request marker belonging to the same provider object cannot block a later
account session or erase its pending request. The actual desktop Calls fixture
seeds an old-generation marker and uses the normal history loader before opening
Calls, then retains the grouping, deletion recovery and real voice-redial checks.

This does not complete exact message-anchor navigation. Current Show in Chat
routes can still miss a message that is absent from loaded history. Loading the
target, preserving pagination boundaries and canceling stale navigation across
account/conversation changes remain required alongside structured call messages.


Verification passed for the working tree and complete indexed candidate: actual
C++ scoped/legacy/malformed replies, the desktop history-generation case with
Calls deletion recovery and voice redial retained, shared-core process recovery,
and 130/130 desktop workflows for each. Logs use `artifacts/history-scope-*`.
No-Qt MSVC and Windows C++ to an owned Python/PostgreSQL service also passed.
The original broad-response reproduction remains recorded. Additional failed
runs recorded an unsupported surrogate in the fixture's UTF-8 encoder and a
missing initial chat selection; the protocol boundary case and desktop launch
precondition were corrected, with those logs retained. No product completion or
resolution of the separate Business Hours intermittent issues is inferred.
