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
versus final commit atomically. Desktop uses the Qt frontend staging adapter described below. Library asset
range integrity/cancellation remains a separate required increment.

`validate_attachment_download.py` and the NoQt probe use real upload/full/range
RPCs, cancellation counts, failed sinks, permissions/revocation and SQLite/blob
recovery across distinct service processes. Response mutations are negative
parser fixtures only. Older services fail the optional operation explicitly while
their legacy full fetch and account connection remain available.

Desktop `stage_attachment_download` composes the pure Core transfer with Qt-only
staging. Ordinary downloads write a same-directory hidden temporary; publication
uses nonoverwriting rename and the existing numbered-name policy. Save As writes
QSaveFile with direct-write fallback disabled: the selected target remains intact
until commit. Worker writes/flushes, then explicitly hands file thread affinity to
the GUI. It does not publish files or local completed history. Discarded output
removes only its own staging file.

Main owns request stop sources through transient DownloadTasks. User cancellation
stops future ordinary ranges and immediately releases request coalescing; request
destruction, account retirement and stale context also request stop. Closing the
download manager leaves the request running. GUI completion checks task/provider/
generation/actor/scope and content-sharing policy, then serializes final commit
and local history against accepted cancellation. Late progress/completion cannot
revive a cancelled task or retire its replacement. Known-size tasks expose bounded
byte progress; legacy tasks retain unknown-size activity until their full reply.

Compatibility fallback is restricted to a first unsupported operation/provider or
unknown ordinary attachment (existing photo/library lookup), with zero bytes and
no accepted metadata. It never follows malformed framing, denied access or a
partially consumed response. Such legacy/library transfers still fetch a whole
body and cancellation prevents publication rather than interrupting that RPC.
Their full-fetch permission/hash checks remain unchanged; range-level library
integrity and transport cancellation are open work.

`validate_desktop_download.py` runs Qt staging with production SDK/upload/range,
real service processes and durable SQLite/blob restart. It checks exact output,
pre/mid/final-boundary and GUI-before-commit cancellation, ordinary collision,
selected-target preservation, cleanup and live account continuity. This is real
Qt/Core/service output evidence; existing native preview tests independently check
Main controls/coalescing/history/account races. It does not by itself certify the
actual Main window against a remote service or global pixel/DPI acceptance.

Known progress uses the pinned 7.4.4 FormatDownloadText convention (integer KB,
one decimal MB, common trailing unit). Native preview acceptance additionally
captures `downloads-streaming-runtime.png` and clicks the actual row Cancel to
check its stop source. These progress bytes are an explicit presentation fixture,
not a successful fake network download. Real Qt tests separately reject malformed
first ranges and mid-transfer server failures without whole-fetch fallback.

The primary and its retained archive share one Qt frontend `DownloadRegistry`:
existing transient DownloadTasks, one shared LocalDownloadIndex handle and
QObject-guarded view subscriptions. Ordinary requests coalesce across these
views; explicit Save As stays independent. Progress, cancellation and completed
history refresh both views. Archive creation reuses the existing copied provider,
session generation and canonical ChatStore; no extra backend/cache is created.
The registry owns device-local metadata, not account permissions or Core state.

Account replacement cancels the previous task owner; secondary retirement cancels
only that view's requests. Application shutdown stops all. GUI completion retains
the registry and removes its task even if the originating window was deleted.
Views unsubscribe before their members retire. Deferred confirmed-delete jobs
retain their index handle and check current index/owner context; private smoke
fixture overrides remain isolated. This does not add cross-process index locking
or inactive-account/background runtime support.

`validate_desktop_download_transfer.py` launches the actual Main executable with
an owned production TCP/SQLite/blob service. The dedicated UI test module uses
real SDK uploads/ranges and actual native controls. A timing-only fixture holds
an already authorized bounded reply intact; tests cover cross-view ordinary
coalescing/Cancel, retained hidden view, exact collision/selected output, final
GUI progress before commit, old completed action and source-view retirement.
Independent file, local JSON, SQLite and blob checks certify the resulting data.
Epoch/final-progress timing controls are explicit fixtures; there is one real
login. This strengthens the overall workflow's existing immediate TCP-cancel
check. Document-bubble active transfer presentation needs its own source-led
audit; library/legacy and global acceptance boundaries above still apply.

## Ordinary document bubble transfer projection

Ordinary unthumbed document bubbles project the shared frontend registry's current
account/actor/generation and selected peer tasks. Appended model roles carry actual
received/total bytes; the controller supplies transient state and painting never
reads local files or starts another transfer. Explicit Save As remains independent
and keeps an already available ordinary document glyph. Peer/account/actor changes
clear old projections; a peer key also rejects late projections for another chat.

While loading, the file icon shows Cancel and a known-size radial with common-unit
received/total text, following the pinned 7.4.4 document hit/status behavior. Only the
44px icon cancels; loading filename/status clicks do not start or cancel another
request. The shared cancellation helper checks the current owner, stops the existing
request and refreshes both timelines and Downloads pages. Completion retains the
existing guarded GUI file/index publication. Other media transfers are separate.

The real native transfer validator clicks the actual root bubble to start, checks
both timelines at65536/131091 bytes, clicks archive document text then its Cancel
icon without an open archive Downloads page, and independently checks exact range
requests, file sentinels and durable index. It also checks the loaded transition and
Save As isolation. Separate model fixtures cover peer/account/actor scope. Timing
fixtures hold intact production responses only. This is feature acceptance, not
complete global UI, DPI, animation or performance certification.

## Owned verification service readiness

The attachment integration fixture publishes its PID/address JSON only after the
same-directory pending file is fully written and closed, using `os.replace` as
with its event snapshots. The consumer retries only not-yet-readable file opens (missing file or access
denied) within its original15-second startup deadline. JSON syntax errors still
fail immediately, and owned process termination remains unchanged. A successful retry alone does not
fix the former create-before-write race.

`validate_attachment_fixture_ready.py --source <repository> --evidence-dir <new-dir>`
pauses the actual child halfway through writing pending metadata, checks the final
marker is absent, releases the writer and completes a real TCP login using public
seed credentials. It also injects one transient file-open denial and checks strict
malformed-JSON rejection and an expired deadline. It always releases and terminates only its owned fixture. This
is verification infrastructure acceptance; production server startup and desktop
presentation are unchanged. Actual/index Core and Qt staged download consumers
also exercise prepare/resume/legacy process and durable data boundaries.
