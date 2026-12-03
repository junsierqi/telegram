# Settings support conversation

The optional `support_chat_request` is authenticated and carries an empty
payload. Python selects the operator from trusted service configuration; a
client-supplied target cannot redirect it. The response is the existing
`conversation_updated` descriptor. Existing providers may reject the optional
`open_support_conversation()` capability.

Configure `TELEGRAM_SUPPORT_USER_ID` or `python -m server.main
--support-user-id <existing-user-id>` alongside the normal storage arguments.
The account must already exist. This does not create an operator, grant a role,
claim Telegram affiliation or expose its private email. Empty, missing or self
targets return `support_unavailable` without creating a conversation.

Support uses ordinary direct-chat membership, message policy, fanout and durable
storage, including ordinary recipient blocking. Repeated opens reuse the existing pair. Save failure uses the existing
rollback. No separate support table or client-owned permission is introduced.
Configuration belongs to the deployment; conversations and messages remain in
the service database after restart.

The native confirmation retains FAQ and Escape. A pending request disables
duplicate submission. Failure remains visible for retry; success selects the
authoritative chat. Closed, covered or superseded account/page results cannot
navigate. Covered results resume only after the modal-stack operation finishes
and their owner is active; dismissing the whole settings stack cannot apply an
intermediate result. Cancelling a request whose server transaction already committed does
not erase that ordinary conversation; it prevents the old UI result from
navigating or sending a message.

The project-service dialog identifies its own account support team and uses
Contact Support. It does not claim Telegram affiliation or volunteer staffing.
The reference preview and future Telegram provider retain the pinned native
presentation; the shared dialog structure, FAQ and Escape behavior are unchanged.

`scripts/validate_support_chat.py --binary <support_chat_test>` exercises real
TCP/SDK routing, authentication, rollback/retry, send/fanout and JSON/SQLite
reload. Its optional PostgreSQL argument requires an explicitly owned database.
`scripts/validate_desktop_support_chat.py --binary <app_desktop> --qt-bin <Qt/bin>
--expected-qt-version 6.11.3 --evidence-dir <directory>` runs actual native
success, unavailable, save failure/retry, pending cancellation, stale-account,
covered-result restoration and whole-stack dismissal
cases. Response markers, a same-connection RPC barrier and observation of the
actual queued UI completion coordinate stale checks without extending the
product RPC deadline. Operator enrollment and
fault injection are owned fixtures, not email-delivery acceptance.

PreviewBackend still reports support unavailable. Preview and whole-page visual
acceptance remain distinct from the real service workflow.
