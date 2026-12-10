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

Independent windows and inactive-account logout are subsequent account-menu work.
Full-page visual, whole desktop and Python service acceptance remain open; native
Android/iOS are stage three and Wallet is stage four.
