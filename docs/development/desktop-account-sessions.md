# Desktop account sign-in and session ownership

Desktop sign-in uses the shared Qt-free backend SDK and the Python service's
authoritative accounts, credentials and persistence. Email is the primary account
identifier; legacy usernames remain compatible. Email device identity already uses
an installation/account hash. This is separate from adding a saved-account registry.

## Staged secondary sign-in

The original Add Account form explicitly returned unavailable. Its primary sign-in
helper disconnects before authentication, so removing that guard alone would break
the active account. `SecondarySignInController` instead prepares another provider,
authentication and initial synchronization without changing the current client,
store, input fields, selection or session generation.

`PreparedAccountSession` owns the candidate's bounded push bridge. Its independent
Qt request context buffers events before acceptance and forwards them with the
current provider/generation guard after acceptance. Closed or cancelled attempts
cannot install their results. A shared successful activation helper supplies the
normal and secondary paths; native form validation and retry stay on their page.
Account controls cannot change the request while it is working. Changing the
identifier, password or endpoint cancels the former attempt and clears its factor.

Only actual authentication and initial data success permit activation. A duplicate
current account is rejected without replacing it. Successful activation retires the
old view context, applies the new scoped data and restores the prior window size.
Covered, closed, stale and cancelled pages cannot dismiss a different modal or
switch accounts. Passwords, authenticator codes and bearer credentials are not
persisted in QSettings. Temporary owned test inputs are not production storage.

## Ending an abandoned prepared session

`session_end_request` accepts only an empty object. It targets the authenticated
credential; it accepts no user, device or other session ID. `session_end_response`
confirms `ok: true`. Python saves the session removal under the credentials and
persistence locks. Failure restores the credential. Auth cache and live push route
invalidation occur after the save succeeds. Other credentials and the device's
authorization remain intact, including other sessions using the same device.

The optional SDK operation preserves older providers with unsupported feedback.
After a confirmed response it disconnects and clears that client's identity.
Abandoned received credentials are cleaned up after their authentication worker
finishes; bounded retries handle transient termination errors. Unconfirmed cleanup
is reported and is never represented as successful remote revocation. A credential
never received after a lost authentication reply cannot be ended by this local
path; authoritative expiry/device controls and later recovery work remain relevant.

## Explicit user logout

User confirmation is separate from local retirement for a server-ended or deleted
account. The native account sign-out controller sends the existing authenticated
self-session request off the GUI thread, using the captured active provider and
accepted endpoint. It retries bounded recoverable failures with that credential;
advanced input edits cannot redirect a credential to another server. A confirmed
ACK or authoritative invalid-session result permits local retirement. Failed save,
unsupported operation or unconfirmed transport does not fabricate server logout.

The additive SDK `request_current_session_end()` verifies server confirmation but
leaves the caller-owned connection and identity alone. Existing
`end_current_session()` retains its combined request/disconnect/identity-clearing
behavior for abandoned new sign-in sessions. The desktop worker uses the request-
only operation, and the GUI owner performs local view cleanup. Private connection
lifecycle synchronization prevents concurrent connect/disconnect/heartbeat joins.
`client_core` remains independent of Qt and platform credential storage.

Busy-state settlement and account mutation have different guards: completing an
old request releases its own disabled UI, while errors and retirement still require
the captured account/provider/generation. Closing settings cannot undo a confirmed
server termination. Preview providers retain explicitly disposable local logout;
that path cannot establish support in a real provider. The actual native logout
runner inspects the service credential and durable reload, rather than inferring
server completion from an empty local chat list. Its baseline captured local
retirement with no server request and a still-valid authoritative credential.

Authentication styling uses the native Open Sans-supported U+2022 password mask.
The former Qt default U+25CF lacks a glyph in that font in the verified environment.
Native field and screenshot checks remain necessary for acceptance.

## Acceptance boundaries

`validate_session_end.py` exercises real TCP authorization, strict payload shape,
write failure, same-device and other-account isolation, live delivery and durable
JSON/SQLite reload. Its optional `session_end_test` runs the actual Qt-free SDK.
Owned PostgreSQL and Linux/Windows Qt-disabled builds are separate checks.
`validate_desktop_secondary_sign_in.py` drives the actual drawer and native forms
against an owned SQLite service, including failures, factor retry, cancellation,
late responses, modal ownership, candidate cleanup and stale message completion.

These are separate from complete saved-account lists, secure persistent session
recovery, inactive-account notifications and independent windows. Those remain
required desktop work. Whole-page visual parity, native Android/iOS, official
provider connectivity, hosted CI and Wallet stage four are not inferred from this
bounded sign-in path. Preserve user previews and verify both the actual working
tree and full-index commit candidate before accepting a milestone.
