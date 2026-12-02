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
