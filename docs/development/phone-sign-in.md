# Project phone sign-in

The desktop uses a separate unauthenticated project provider for a phone
challenge. The shared Core remains independent of Qt. Python decides OTP,
second-factor, device ownership and durable account/session authority. Existing
password and saved-session entry points retain their defaults.

## Challenge and compatibility

The existing `phone_otp_request` response supplies the canonical E.164 number,
code length and issuance TTL. `supports_signup` is an optional boolean: absent
means false, and malformed types are rejected by the typed Core parser. The
project service explicitly advertises true. The local countdown is informational;
only the service decides whether a delivered code is valid.

`phone_otp_request`, `phone_otp_verify` and
`phone_otp_verify_with_two_factor` keep their signatures and legacy behavior.
Old verification requests still create a new phone owner immediately, using
their existing display-name/default semantics. No existing wire field is renamed.

The optional typed `phone_otp_sign_in` entry uses the same verification RPC with
`require_signup: true`. It sends optional `first_name` and `last_name` together.
The desktop selects this entry only after genuine advertised signup support.

## New owner ordering

After a correct delivered code and the existing device checks, a new opted-in
owner without name parts receives `phone_signup_required`. This response creates
no user, device or session, consumes no challenge and conveys no credential.
Another connection may finish using the same still-valid code. Back or close
before Finish therefore leaves no partially registered account.

Finish supplies canonical name parts. The existing `profile_full_name` rules
apply: first name is required, last name may be empty, each part has at most 64
Unicode code points, surrounding whitespace is removed by the source-native UI,
and the service rejects noncanonical whitespace/control/surrogate input. Both
parts are stored in the existing UserRecord fields and durable formats. The
legacy display-name limit and old caller behavior remain unchanged.

An existing phone owner follows the existing second-factor/device checks and
retains their current profile, even when valid signup name fields are supplied.
The result preserves the service's `new_account` boolean as optional Core metadata;
missing metadata conservatively defaults to false.

## Persistence and desktop lifetime

Account, device and session staging, save and rollback remain inside the existing
`persistence_guard`. Save failure restores staged identity state, returns the
established structured error and retains the valid delivered code for retry.
The code is consumed only after durable success. Concurrent whole-state saves
must observe the previous state or the committed account, never failed staging.

The native phone controller adds a Your Name phase and Finish while retaining
the existing prepared-session owner for synchronization, drafts, buffered pushes,
account adoption and abandoned-credential cleanup. Route/account/endpoint/proxy,
layer, lock and generation checks apply to signup too. Canceled or stale work must
not replace the active account. The controller clears its retained code on cancel,
destruction and successful preparation. Signup phone/code validity errors return
to the Code step, matching the source Back path, and invalidate the local
deadline. The existing Resend action can obtain a new challenge; an authoritative
invalid code must not retain a misleading positive countdown. Save failures retain Your Name for explicit retry.
No parallel token or pending-user store is introduced.

## Evidence and remaining work

`validate_phone_signup.py` exercises real TCP and JSON/SQLite precreation,
canonical names, cross-connection Finish, compatibility, second factor, restart,
save rollback and concurrent snapshot isolation. Explicit MockSender, clocks,
failed writes and barriers are fixtures; none establishes real SMS delivery.
The existing SDK/native phone validators extend their original checks through
signup and preserve their original assertions and deadlines. Original field
frames wait for the existing placeholder/focus/border/error animations to stop
naturally; capture readiness does not disable motion or change product styling. Current source-bound
builds, affected original light/dark frames, PostgreSQL and original overall
regressions need separate recorded results.

Signup photo selection/upload still requires its separately recorded current
acceptance; complete onboarding, genuine external delivery, QR,
independent macOS execution, system integration, installers and final overall
stage acceptance remain separate. Payment is retained and its acceptance is
skipped until the other desktop/Python work is complete; mobile and Wallet follow
the agreed later discussion order.

## Optional signup photo

The optional native photo button uses the pinned 72-pixel geometry and existing
photo chooser/editor. Before Finish, its chosen image is local to the current
phone surface. Back, close or invalidation clears it without uploading. Only the
registered editor may Apply a local draft. Selection runs on the idle Profile
step; the existing working-only authentication timer stays unchanged, so the
editor and its existing color child need no timer exception. Arbitrary layers,
lock and stale account/endpoint contexts retain their submission guards. Finish
remains unavailable while editing.

The prepared session carries no new upload protocol or pending-account state.
The image is captured before the login surface closes and forwarded to the
actual adopted account window. Only a genuine new-account response starts the
existing authenticated avatar upload, using the adopted provider. The existing
Python avatar/profile-photo authority owns bytes, permissions, history and
persistence. Late callbacks check the account, provider, generation, scope and
photo revision before updating the current view. Upload failure reports that the
photo could not be saved; the successfully created account remains usable and
the existing Settings photo workflow remains available.

The pinned signup widget presents a photo chooser but its completion call does
not forward that selection. Its generic session creation supports a photo and
uploads after creation. This project implements the real chosen-image outcome
through its existing authenticated API; it does not claim the omitted pinned
call already implements that outcome. Current source-bound runtime, lifecycle,
durability, original regression and page evidence are required separately.


## Reauthentication of revoked devices

A fresh delivered-code sign-in may reactivate an existing device belonging to
the authenticated account, following the existing password-login policy. OTP,
second-factor and device-owner checks precede the change. Reactivation and the
new session are saved inside the existing persistence guard. A failed save
restores the original inactive flag and authentication state and retains the
delivered challenge for retry. Success consumes the challenge only after the
durable write. Previously revoked credentials and push tokens remain revoked;
device identity, trust and metadata are preserved.

The authoritative check is session inspection and saved-account restoration,
not only conversation synchronization. The real TCP persistence fixture adds
revoked-device serial/concurrent failure and retry cases without removing the
original twelve cases. SDK and desktop fixtures authenticate two actual device
IDs and revoke the target through the service API before re-login. The desktop
case uses a private installation setting in its owned preference directory to
match the actual scoped device ID; it does not alter user preferences. Delivery,
clock and write/concurrency faults remain explicit fixtures. JSON/SQLite,
physical PostgreSQL, separate-process reload, Qt-free SDK, native UI and original
overall regressions require their own source-bound results.
