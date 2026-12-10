# Account context menu

The fixed Telegram Desktop 7.4.4 account menu copies the account's own identity,
offers Activate for an inactive account, and conditionally offers read-all.
The project service uses email as its primary identity, so its native action is
Copy email address. A legacy login alias is not a substitute for an email.

The menu reads the selected retained account's authenticated profile through the
existing private `profile_get` API. The operation captures its provider, UID, SID
and account scope. Only a successful matching profile with a nonempty email can
write the clipboard. Lock, retirement, shutdown, foreign profiles and failed
requests preserve the clipboard; another explicit action may retry. Copy does not
activate the selected account. Each runtime has one email-copy request in flight.

Activate reuses the existing account-row click and retained activation workflow,
including drawer dismissal, profile refresh, per-account drafts and data isolation.
The current account has no Activate action. Copy stays available with zero ordinary
unread messages; read-all continues to use the shared executor documented in
`mark-all-read.md` and consumes no mention or media-contents receipts.
Disconnected retained rows keep their context menu so logout can reconnect;
identity copy and read-all wait for a connected provider. Cached offline identity
copy remains part of the complete account-domain review rather than this node's
online profile-copy acceptance.

TASK-243 validation passed for this bounded feature. The actual native scene,
`scripts/validate_desktop_account_runtime.py --case account-menu`, exited normally
in light and dark themes and against the isolated candidate service. It exercises
real authenticated email copy, explicit foreign/empty-profile fixtures, retry,
a held response across actual local lock, retained activation/draft isolation and
the zero-unread menu. Clipboard MIME formats are restored after the owned scene.
Actual menu, locked and activated-window frames were inspected.

The actual Qt 6.11.3 application, Store's 26 checks and local-passcode check passed.
Candidate Root and native scene components were compiled independently, with
byte-exact Root/header reuse for the final fixture-only revision; this is not a
separately linked full candidate application claim. Existing own-profile and
verified-email service regressions, read-all, archive and cold account-switch
scenarios passed. The original overall regression exited normally with 130/130,
required native audio and the unchanged 300-second application bound. Evidence is
under `artifacts/account-context-*-v2`; source and runtime boundaries are recorded
in `account-context-final-review-v3.json`. Automated native windows do not replace
manual Windows or full-page pixel acceptance.

TASK-244 inactive-account logout passed bounded validation. Its named attention confirmation
uses the existing durable session-end controller and captured account connection.
Cancel or an unconfirmed error preserves that account. The pending target cannot
be activated or replaced by recovery; an offline retained identity can use the
controller's existing reconnect path. Successful termination settles the original
account even while locked, with encrypted catalogue removal deferred through the
existing pending-forget mechanism until unlock. Other authorizations and accounts
remain independent. Temporary download/index cleanup and encrypted chat snapshot
retention follow the established current-account logout policy.

The new native `account-logout*` cases cover Cancel, actual termination, repeated
refusal/retry, a post-commit uncertain reply, lock/pending activation, reconnect and
cold restore. The same visible drawer must disable the pending target, re-enable
it after refusal and remove it after confirmed termination. Independent review
identified this live-row defect, and the original native failure is retained in
`artifacts/inactive-logout-native-before-row-fix-v1`; canonical row refresh is now
implemented and passed the same real path plus the held live-drawer cases.
Refusal and reply faults are explicit fixtures; successful session
termination and subsequent invalid-session confirmation use the real service.

Independent source review and focused re-review confirmed the repair; root
reconciled final runtime evidence. The actual Qt 6.11.3 application and separately
compiled candidate Root/native components passed. Ten light/dark logout scenarios,
the isolated candidate-service scene and seven existing account/menu/read/archive/
remote-revocation/cold-switch scenarios exited normally. All logout scenarios
confirmed target-only durable termination, another Alice authorization surviving,
Bob's original provider and acknowledged draft surviving, and client cold restart
recovering only the remaining saved account. The local-passcode and Store26/26
checks passed. Existing real TCP JSON/SQLite session-end and Qt-free SDK checks,
four current-account logout regressions and the original overall130/130 passed
with native audio and the unchanged300s application limit. Actual menu, named
confirmation, failure row, completed row and locked frames were inspected.
See `artifacts/inactive-logout-final-review-v3.json` and its referenced manifests.
The v1 assertion failure remains separate from final v2 evidence; no separately
linked candidate application or manual full-page pixel acceptance is claimed.

Capacity eviction of a pending runtime and abrupt restart while locked before
the encrypted catalogue forget flush are not covered by these scenarios. They
remain in the full account-lifecycle acceptance queue; normal unlock followed by
cold recovery must not be described as covering abrupt pre-unlock restart.

Independent windows remain subsequent account-menu work.
Full-page visual, whole desktop and Python service acceptance remain open; native
Android/iOS are stage three and Wallet is stage four.
