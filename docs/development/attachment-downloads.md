# Bounded attachment transfer

The optional `attachment_fetch_chunk_request` reads ordinary uploaded message
attachments using `attachment_id`, `offset_bytes` and `limit_bytes` (1 through
65536). Each request authenticates the actor and rechecks the same membership,
hidden/deleted/scheduled/forwarded/poll visibility used by the full fetch.
Responses retain file metadata, echo the byte offset, carry canonical base64 and
an explicit `complete` boolean. Uploaded IDs refer to immutable bytes; this
increment does not add a cryptographic integrity guarantee or durable schema.

Durable blobs use safe-key/root-checked seek/read. Legacy inline base64 is sliced
on encoding boundaries before decoding; neither path loads the complete file for
each range. Invalid ranges, truncated data and inaccessible attachments fail.
Existing full fetch and photo/GIF/sticker behavior remain compatible. Library
assets have separate hash/integrity rules and are not covered by this ordinary
message range operation.

The static Qt-free `client_core` contains `transfers::download_attachment`. It
accepts a synchronous byte sink, progress callback and C++ stop token. The SDK
checks typed metadata, strict offsets/sizes/booleans and canonical encoding; Core
checks sequential offsets and unchanged metadata before delivering each bounded
view. Sink and provider failures stop further requests. A stop before a request
prevents that request; a stop during an RPC may allow its bounded response to
finish, without disconnecting the shared account. Stop at the final sink/progress
boundary still reports cancellation.

The caller owns temporary output, final naming, atomic publication and history.
It must not publish on failure/cancellation and must resolve accepted cancellation
versus final commit atomically. Desktop task/account lifecycle integration and
library asset cancellation are the next required feature increments; this API/Core
milestone does not certify completed desktop cancellation.

`validate_attachment_download.py` and the NoQt probe use real upload/full/range
RPCs, cancellation counts, failed sinks, permissions/revocation and SQLite/blob
recovery across distinct service processes. Response mutations are negative
parser fixtures only. Older services fail the optional operation explicitly while
their legacy full fetch and account connection remain available.
