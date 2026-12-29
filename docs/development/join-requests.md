# Join requests

Real group and channel requests use the existing Python invitation service. A manager opens
the invitation manager, then **Join Requests** to use the native Requests sidebar. The list
uses the same row layout and search/profile navigation as the existing preview page.
Real rows come from the authenticated service; preview rows remain separate fixtures.

## Authority and durable state

`join_request_list_request` accepts `conversation_id`. Its response contains that identifier
and `requests`: `user_id`, `invite_id`, `requested_at_ms`, and optional `display_name`.
`join_request_resolve_request` accepts `conversation_id`, `user_id`, and boolean `approved`;
the acknowledgement echoes all three fields. Session and actor come from the authenticated
envelope. Only the conversation owner or an administrator may inspect or resolve requests.
Ordinary members and outsiders retain the existing access errors.

Approval removes the pending request and adds membership once. Dismissal removes only the
pending request. The service persists both changes in its existing invitation transaction;
a failed save restores the pending request, membership, and change sequence. JSON, SQLite,
and the existing PostgreSQL storage adapter retain the same service interfaces and policy.

The Qt-free Core decoder checks response actor/session, conversation, every row, unique
applicant identifiers, and exact nonnegative request times. It publishes no partial list
when decoding fails. Decision acknowledgements must match the requested applicant and
boolean decision. An absent display name remains compatible with the protocol default.

## Native lifecycle

`NativeJoinRequestsController` owns asynchronous list/decision work in the UI layer.
It binds replies to the provider, actor, session, conversation, and information-view
generation. A hidden application window, covered page, changed peer, retired controller, or replacement account cannot
publish a late reply. Visible, healthy pages refresh every three seconds; failed reads
require Retry. In-flight decisions disable duplicate actions. A successful acknowledgement
removes its row and refreshes authoritative state; approvals also refresh membership.

The sidebar reuses a view descriptor to render service rows. This descriptor does not write
requests into the preview directory or replace the Python service as the authority. Search
and profile Back preserve the existing sidebar context. Loading, empty lists, no matches,
permission loss, persistence failures, and Retry are visible states.

## Verification

`scripts/validate_join_requests.py` exercises real TCP permissions, approvals, dismissals,
rollback, role loss, and durable reload for groups and channels. `--binary` adds the portable
`join_requests_test` SDK checks, including malformed owned response fixtures. Its optional
PostgreSQL mode requires an explicitly owned local PostgreSQL 16 data directory.

`scripts/validate_desktop_join_requests.py` runs the actual Qt application against separate
owned JSON and SQLite services. The native workflow checks 24 group applicants, channel
applicants, search/profile Back, real decisions, persistence-failure Retry, delayed-response
GUI heartbeats, permission loss, and late replies during window hiding, covering, peer changes, and actual
authenticated account replacement. Faults and response delays are explicit test fixtures;
screenshots and their readiness assertions supplement authoritative state/reload checks.
Use `--theme dark` to repeat the same workflow with the alternate theme. Aggregate sweeps
discover both validators; standalone CI also runs the portable SDK workflow directly.

These checks do not establish physical DPI, full-page reference parity, installation on all
platforms, or completion of stages one and two. Payment implementation and acceptance are
deferred by the user; existing payment code is retained. Android/iOS and Wallet remain later
stages. None of those deferred checks is counted as passed by this feature.
