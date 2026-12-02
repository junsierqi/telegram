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
