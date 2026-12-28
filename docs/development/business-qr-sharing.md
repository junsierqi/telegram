# Business QR image sharing

Real owned Business chat links use the existing QR renderer and recipient chooser. Share freezes the rendered PNG together with its source URL; a source owner/id/URL recheck must still match before admission. Source reads do not record Business link visits. Other real QR sources retain their existing availability boundaries.

## Delivery behavior

The Telegram Desktop 7.4.4 `FastShareImage` reference sends an optional independent rich comment first, followed by the actual Photo with the QR URL as its caption. Both operations preserve independent drafts. Silent and scheduled options are passed to both operations; formatting remains relative to the separate comment, without a URL prefix shift. Empty or whitespace-only UI comments select the one-photo path. No payment or until-online policy is inferred from preview metadata.

## Authority and preparation

The typed `message_photo_preflight_request` / `message_photo_preflight_response` API checks one to one hundred exact conversation/user targets without creating direct conversations, messages, uploads, receipts or draft records. Python applies existing private delivery and channel posting authority. Group checks require PHOTO permission and additionally TEXT for a nonempty comment. Existing owner/admin exemptions remain. A two-message comment/photo submission is refused under group slow mode, including a scheduled submission; current interval restrictions are also checked before admission. Send/upload still reauthorize actual delivery.

The Qt-free Core checks typed request metadata, provider capabilities, original account/session response context, exact response type and complete ordered target checks. Unsupported or malformed responses do not produce partial permission grants or trigger a text-only fallback.

## Durable order and recovery

All recipients' original text/photo request IDs, protected immutable PNG bodies and the account snapshot are saved before the first send RPC. Admission rollback removes only the exact newly created rows and caller-known newly Published protected bodies. Existing files and independent drafts remain owned by their original paths.

A dependent scalar attachment carries its original comment local ID/request ID and a confirmed service message ID after a matching acknowledgement or replay. The local protected body key is `<original-photo-request-id>.comment-photo`; the wire request ID remains unchanged. Original comment identity is part of the protected body header, while mutable acknowledgement state is not. Existing strict scalar cache readers reject the tagged dependent photo rather than replay it independently; new readers reject missing or malformed dependency metadata. Ordinary independent attachment rows keep their existing format.

An ambiguous comment result leaves the photo blocked. Retry and restart reuse the original comment and photo once IDs; a confirmed comment is not resubmitted before a photo retry. Before admission, stale source/account/dialog/render callbacks are rejected. After admission, settlement belongs to the captured account runtime and protected cache, including when its presentation closes or switches.

## Removing an outbox operation

Removing an unconfirmed local comment also cancels its original dependent images. Removing an image clears its pending dependency and discards its unconfirmed local comment only when no remaining image or forward reference needs it. An already confirmed service comment is retained. Local outbox removal does not retract a message already committed by the service.

Deleted rows clear their pending-only dependency metadata. Both snapshot publication and loading check dependency integrity; an invalid in-memory dependency is refused before a file is opened for replacement. Local edits cannot change the once payload of an unconfirmed dependent comment. Saved cancellation state must reopen under the same account, and late replies cannot resurrect the removed original operations.

## Verification

`scripts/validate_business_qr_sharing.py` exercises actual JSON/SQLite services, their CLI entrypoints and optional owned PostgreSQL (`--pg-dsn`). `--sdk-binary` adds the actual Qt-free SDK plus explicitly labelled malformed-response fixtures. `--core-binary` exercises original-intent dependency, rollback, replay and restart; `--old-cache-reader` runs a matched original-source cache reader positive control and dependent-photo refusal. These controlled cache checks are distinct from real service delivery.

`--desktop-binary <app_desktop> --qt-bin <Qt/bin> --native-only` runs the actual Business page, QR render, visible Share, real recipient selection, comment, photo delivery and raw page captures against the owned service. The 27 named native cases include photo/comment/rich/Markdown, silent/schedule/reminder, cancellation and photo/text/slow-mode policy; correlated comment/photo ACK loss, two-process restart, exact protected-cache failure and fanout rollback, closed/covered/deleted sources, actual account switching, and removal of either original outbox row followed by restart. JSON/SQLite and light/dark combinations are separate results; default platform is offscreen and `--platform windows` exercises Windows presentation. Fetch bytes must equal the frozen native PNG, comment order and independent drafts must survive, and source visits remain unchanged.

Owned native runs retain credential-free Core RPC diagnostics and passive dispatch duration without changing RPC limits, durable storage or returned responses. Evidence records failures and skipped optional layers explicitly. This feature's source changes, controlled cache checks, real API delivery, native UI checks, original regressions and exact hosted platform runs are separate obligations. No whole Desktop/Python stage acceptance follows from a partial result.
