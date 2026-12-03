# Session end before opening a modal page

A separate owned TCP probe revoked the active desktop device while an async
history reply was pending. It confirmed one target session before revocation
and zero afterwards, then observed native exit `0xc0000005`. The initialized
viewer/navigation route had returned before the failure. Evidence and the
owned executable hash are in `artifacts/cold-signout-warm-window-probe.log`.
The earlier image-fetch probe ended before this stable UI state and is not
accepted as a reproduction of the cold-window exit path.

`finish_local_sign_out` called `modal_host_->dismissAll()` even though a fresh
window had not created that optional host. Session-ended pushes reach this path
without requiring a Settings page. Cleanup now checks the host and cancels any
message-anchor job immediately after invalidating the session generation.

The dedicated workflow asserts that the modal host is absent, evicts older
messages, starts real anchor navigation and announces readiness. The service
prepares a valid history page but holds it until a separate authenticated
session revokes the device or deletes its own account. The client must clear
identity, scope and conversations, finish the old history request without
restoring data, and display the login page. SQLite reload verifies device/account
state; only device revocation retains the controlling session.

Both the actual working tree and complete indexed candidate passed device
revocation and account removal from a cold window with a prepared late page.
They also passed the existing anchor, Calls recovery/redial and contract checks,
plus 130/130 overall desktop workflows each. Logs use
`artifacts/session-end-*-final-*`; screenshots under the matching evidence
directories show the cleared login landing page. The separate Business Hours
intermittent issues remain open. This targeted lifecycle result does not establish
full desktop, mobile, or service acceptance.
