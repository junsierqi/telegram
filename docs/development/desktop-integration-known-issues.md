# Desktop integration issues requiring follow-up

A later successful run does not resolve an earlier observed failure. Keep the
original evidence and identify the failing operation before claiming a fix.
Runtime logs under `artifacts/` stay local and are not committed.

## Observed on 2026-12-02

| Workflow | Original failure | Follow-up evidence | Status |
| --- | --- | --- | --- |
| Account recovery/sign-in | `account retry did not log in` | The same binary later completed recovery, 2FA and 128 scenarios. | Not reproduced with diagnostic output; cause unresolved. |
| Published Business Hours | `disabling the public schedule continued returning weekly hours` | Server state recorded revision 2, enabled false and public available false; the unchanged binary later passed 129 scenarios. | The combined assertion did not identify which operation failed; cause unresolved. |
| Loading Business Hours | `Business Hours opened without its live schedule or time zones` | During the noise-suppression milestone, the actual working-tree overall regression failed this assertion; the separately built commit candidate passed 130 scenarios. | Need separate schedule, entitlement and timezone response diagnostics; unresolved. |

Original evidence:

- `artifacts/conference-transition-worktree-final-workflows.log`
- `artifacts/invitation-transition-worktree-final-workflows.log`
- `artifacts/conference-noise-suppression-worktree-initial-workflows-failure.log`

Later diagnostic evidence:

- `artifacts/conference-transition-worktree-diagnostic-workflows.log`
- `artifacts/invitation-transition-worktree-diagnostic-workflows.log`
- `artifacts/conference-noise-suppression-candidate-final-workflows.log`

The original notes in this file contained literal question marks in place of
non-ASCII text. This revision restores readable descriptions in UTF-8. None of
the failures above is marked fixed merely because another run passed.

## Scoped RPC diagnostics

For a local diagnostic run, set `TELEGRAM_BUSINESS_HOURS_DIAGNOSTICS=1`.
The C++ client writes the operation, client correlation number, elapsed time,
response type, error code, entitlement/availability flags and timezone count.
It does not dump request/response payloads, identities, credentials or schedules.
The diagnostic flag is disabled by default and does not retry or change RPC results.

`artifacts/business-hours-load-worktree-diagnostic.log` records a subsequent
130/130 working-tree run with client and service diagnostics. Business Hours
reads succeeded; the first timezone load took about 375 ms. The page implementation
also matches the committed implementation. This run did not reproduce the earlier
failure and does not establish its cause. Keep all three issues above open.

## Repeated candidate observation during TLS isolation verification

After refreshing the entire isolated candidate to the actual staged source
snapshot, its desktop regression again failed `Business Hours opened without its
live schedule or time zones`. Evidence remains in
`artifacts/tls-isolation-candidate-final-workflows.log`. The working-tree run
passed 130 scenarios. A later diagnostic run of the same refreshed candidate
also passed 130; the first timezone RPC returned 555 entries in about 423 ms and
the schedule reads reported Premium entitlement. See
`artifacts/tls-isolation-candidate-business-hours-diagnostic.log`. The failed
operation has not yet been isolated; this remains unresolved. TLS handshake
isolation and outbound backpressure have independent reproductions and tests,
and are not claimed to fix this issue.

A separate candidate-source check detected stale tracked files in the previously
reused validation directory, including `chat_store.cpp` and validator scripts.
The directory was refreshed from the full Git index, rebuilt, and checked with
`verify_commit_candidate.py`; both refreshed cache tests and native TLS checks
passed. The full-source procedure is documented in
[commit candidate verification](commit-candidate-verification.md).

The desktop workflow harness now enables the existing scoped RPC diagnostics by
default so a future failure includes client operation, correlation, elapsed time,
response type/code, entitlement and timezone count. An explicit environment
value still overrides this test default. Normal program launches keep diagnostics
disabled. This improves failure evidence and is not a Business Hours fix.

## Correlated unexpected errors and optional RPC tracing

An owned TCP probe with an injected unexpected application exception reproduced
a separate error-boundary defect: the request used `rpc_owned_exception`, but
the handler replied on `corr_transport_error`. The portable SDK waits for its
own request correlation, so that otherwise valid error could only become a
transport timeout. The handler now preserves a nonempty string correlation of
at most 256 characters without NUL. It resets parsed request state for every
frame; malformed JSON or invalid correlation uses `corr_transport_error` and
cannot inherit a previous request. Public errors use the existing `unknown`
code and a generic message without internal exception text. Normal application
error responses and authenticated route registration are unchanged.

`python scripts/validate_control_plane_errors.py --binary <app_chat>` verifies
the actual TCP boundary, consecutive/malformed inputs, connection recovery and
the actual Qt-free SDK. It injects a known unexpected exception; this is not
proof that such an exception caused the historical failures above. The original
and repaired observations are retained in
`artifacts/dispatch-error-correlation-original.json` and
`artifacts/dispatch-error-correlation-fixed.json`.

Set `TELEGRAM_RPC_DIAGNOSTICS=1` for optional client/server tracing. The client
logs operation, its generated RPC correlation, elapsed milliseconds, response
type and error code. The server logs dispatch entry/exit, exception type,
enqueue byte count and connection abort. It records only recognized operation
types, numeric `rpc_` correlations or the generic transport-error correlation;
push correlations are replaced by `<push>` and other opaque correlations by
`<opaque>`. Payloads, credentials, account identifiers, raw frames and exception
messages are omitted. A failed diagnostic sink cannot fail an otherwise valid
request. Ordinary launches keep tracing disabled, and existing scoped Business
Hours diagnostics remain available.

The owned desktop workflow validator enables this flag by default for its
server and child clients; an explicit environment value still takes precedence.
No RPC deadline, automatic retry, receipt or UI layout policy changes. These
diagnostics locate future failures and do not close an intermittent issue from
a passing rerun.

The call-message milestone also retained an initial ordinary-deletion failure
and another Business Hours timezone timeout in
`artifacts/call-message-integration-worktree-original-delete-failure.log` and
`artifacts/call-message-integration-worktree-original-workflows-failure.log`.
Both final working-tree and complete-index candidate runs passed 130 workflows.
Their initial failures remain causally unresolved; the correlated-error repair
must not be described as their cause or fix without matching evidence.

## Cold timezone catalog readiness

The expanded trace later reproduced a loading failure with a distinct measured
boundary: `business_timezones_request` on `rpc_1346` took 4198 ms in server
dispatch, while the client expired its unchanged deadline at 3001 ms. The
response was eventually enqueued; no dispatch exception preceded it. The
original evidence is retained in
`artifacts/rpc-error-boundary-worktree-timezone-cold-original.log`.

An independent actual-construction/authenticated-TCP probe observed zero catalog
loads before serving and one after the first timezone request. The existing
lazy catalog enumerated zone files and constructed `ZoneInfo` objects within
that request. The 4198 ms measurement covers the whole dispatch; it does not
separately measure each catalog-loading step or establish every historical
timeout's cause.

`BusinessHoursService` now prepares the existing cached zone objects during
initialization, before its containing application can be exposed by the TCP
server. Cold initialization can take time; it is not presented as a ready
listener. Query offsets are still calculated from each request's current
instant, so DST is not frozen at startup. No deadline, default zone list,
schedule, retry or persistence policy changes.

`python scripts/validate_business_hours.py` now includes a deterministic cold
readiness regression before its existing SQLite/JSON schedule checks. The new
test failed against lazy initialization before the repair. It verifies that
catalog I/O finishes before serving, makes actual first/repeated authenticated
timezone requests with further enumeration forbidden, checks winter/summer
offsets, and verifies reuse by another application instance. Observed before
and after probes are retained in
`artifacts/timezone-catalog-readiness-original.json` and
`artifacts/timezone-catalog-readiness-fixed.json`.

This removes cold catalog filesystem work from the measured request path.
Final working-tree and complete-index candidate desktop runs each passed
130/130 workflows. Their first timezone queries measured respectively
2 ms and 2 ms in server dispatch, and
8 ms and 9 ms at the client. These are observed samples, not latency guarantees.
Both sources also passed the persistent TCP/SDK error/recovery and cold-readiness
tests, existing business schedule/DST and linked-call integration. Unrelated
account retry, published-schedule and ordinary-deletion observations remain
open. Hosted CI and native devices are unverified.

CI now runs the actual portable SDK boundary checks on its four host jobs,
prepares Python and validator dependencies before service checks, installs the
service's declared `tzdata>=2024.1` dependency, and builds the Linux service-chain
target before commands use it. Source/YAML ordering was checked locally;
this does not claim a hosted CI run.
