# Business chat links

The Business chat-link page lists, creates, edits and deletes the current account's links through the Python service. The native **Share Link** action uses the same recipient picker, text preflight and independent durable outbox as Story album links. The established Story controller constructor and callbacks remain available through a thin adapter.

## Sending and ownership

The source is an owned `telegram-like://business/` URI followed by exactly 32 lowercase hexadecimal characters. Loading, searching, copying, cancelling and checking the source use the owner list API. They never resolve a visit. Only opening the link through the existing receiver flow calls resolution, which applies both-direction blocking and records a foreign visit durably.

Share sends one message per chosen recipient: the canonical URI, followed by a newline and the user's optional rich comment. The link's preset message is reserved for the receiver's draft and is never inserted as the sender's comment. Comment formatting shifts by the URI's UTF-16 length and separator. The existing `clear_draft=false` policy preserves independent composer drafts.

Python remains authoritative for link ownership, Premium management, delivery permissions, blocking, visit counts and persistence. The picker reloads source data and checks current recipients before admission. All original local operations are saved before any message RPC. Existing stable operation IDs, rollback, retained account settlement and retry apply; sharing creates no new queue or storage schema.

The common native controller supports Story albums, Business chat links and actually issued invitation text links. Generic QR-image, photo and other Story sharing paths retain their existing guards. Closing the source or retiring the account invalidates pending preparation; owned Share and scheduling children use the captured dialog lifetime. After durable admission, settlement belongs to the captured account.

## Receiving from the message timeline

Business and Story links share the existing rendered text geometry and exact hit testing. A Business body click or context action uses the clicked canonical destination, including an explicit rich-text URL. It never chooses another URL elsewhere in the message. Hidden spoilers, message selection, scheduled history and dragging retain the existing interaction guards. The public Story queries and signals remain compatible.

The receiver uses the existing Qt-free Core and Python resolution API, then the existing direct-chat API. Both asynchronous UI completions retain the source account, session, scope, provider, message, conversation, presentation and modal identity. A changed or deleted source and retired presentation cannot navigate or replace the current composer. Repeated activation is coalesced while this request remains pending. A visit already admitted by the authoritative service stays recorded when its UI is later retired.

The preset remains a rich draft and is never sent automatically. Existing nonempty destination drafts are kept. Python continues to enforce both-direction blocking, missing links, visit counts, durable saving and rollback; owner list/copy/source preparation does not count a visit. No protocol or storage schema is added.

## Portable client contract

`client_core` remains independent of Qt. Business replies bind to the requesting actor and session. The transport rejects noncanonical/mismatched URI IDs, duplicate rows, malformed present metadata and malformed formatting without returning partial lists. Omitted optional legacy metadata keeps established defaults. Existing public model fields, service protocol and errors remain unchanged.

## Verification

Run the actual service checks with optional compiled Core coverage:

```text
python scripts/validate_business_link_sharing.py --sdk-binary <business_links_test> --evidence-dir <new-directory>
```

The suite exercises JSON, SQLite, real CLI processes, read-only source queries, rich delivery, independent drafts, idempotent receipts and restart. `--pg-dsn` adds a disposable schema on an owned physical PostgreSQL server. Entitlement setup and altered wire responses are named fixtures; they do not establish enrollment or payment behavior. Omitted SDK or PostgreSQL checks remain explicit skips.

Run named native scenarios against the real Python service:

```text
python scripts/validate_desktop_business_link_sharing.py --binary <app_desktop> --qt-bin <Qt-bin> --expected-qt-version 6.11.3 --evidence-dir <new-directory>
```

The driver retains original process exits, logs, authoritative request observations and unedited light/dark page images. Inspect changed original images personally. Repeat original Business CRUD/receiver and Story sharing workflows after changes, then run the final overall regression against frozen current sources and binaries. Keep existing verification programs intact by using fresh executable output directories.

## Acceptance boundary

This integration is a bounded first-two-stage feature. Dedicated native scenario expansion, current final source/build/index binding, visual inspection, original regressions and exact-head platform receipts remain required before its milestone is accepted. Full desktop/page parity, invitations and other sharing variants, viewer details, system integration, installation and whole desktop/Python stage acceptance remain separate open work. Android/iOS and Wallet remain deferred in the agreed order.

Issued invitation text links now use the same finite sharing controller through a concrete source descriptor. See [issued invitation sharing](invitation-sharing.md) for its supplied-code, read-only authority and unchanged hash-only privacy contract. The original Story and Business constructor adapters remain compatible.
