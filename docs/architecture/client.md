# Client Architecture

## Role

The current client uses a shared `C++20` core with separate Qt Widgets desktop and Qt Quick mobile applications. The accepted direction is a portable core with per-platform UI and system adapters; future Android/iOS UI is not required to use Qt. Desktop, shared core and Python service now advance together by feature, preserving the [architecture baseline and real vertical chain](core-boundaries.md). See the [monorepo agreement](monorepo.md) for current versus planned directories; desktop, complete Python service and mobile retain independent final acceptance. It owns:

- UI rendering
- local session state
- network communication with the control-plane server
- local cache
- notifications
- file upload and download coordination
- future remote-control viewer and host capabilities

The remote-control direction is first-party. The desktop client is expected to grow its own host and viewer runtime instead of shelling out to an external tool.

## Source, resource and build ownership

| Location | Responsibility | Dependency boundary |
| --- | --- | --- |
| `client/src/chat`, `media`, `backend`, `transport`, `net`, `app`, `remote_control` | Portable model, application coordination and protocol adapters | `client_core` stays Qt-free; service authority remains on the server |
| `client/src/text`, `emoji`, `downloads`, `presentation`, `countries` | Reusable frontend text, device preferences/local files and presentation values | QtCore; no Widgets or Quick pages |
| `client/src/storage` | Account-scoped local chat cache I/O | QtCore; independent of desktop widgets |
| `client/src/exports` | Portable selection policy and shared device-local preference storage | Policy stays Qt-free; optional storage target QtCore, no archive service or frontend pages |
| `client/src/files` | Immutable byte snapshots and open-reader ownership | QtCore; frontends own picker/document access and folder policy |
| `client/src/animation` | Shared image/animation decoding, frame geometry and account-scoped sticker playback | QtGui; frontends own view policy/callbacks; native engine does not establish device support |
| `client/src/app_desktop` | Widgets pages/controllers, native platform actions, desktop assets and interaction checks | Desktop-only; mobile does not link its UI |
| `client/src/app_mobile` | Quick bridge, QML pages/theme and mobile entry point | Qml/Quick/QuickControls2; independent device UI acceptance |
| `client/cmake/SharedQtFrontend.cmake` | Common Qt frontend targets | Independent of either application being enabled |
| `client/cmake/DesktopApplication.cmake` | Widgets target, desktop resources and host packaging | Excluded on Android/iOS |
| `client/cmake/MobileApplication.cmake` | Quick target, QML resources and device/host-preview packaging | Does not require Widgets or desktop deployment setup |
| `deploy/<platform>` | Native packaging templates | Separate desktop and device platform configuration |
| `server/server`, `shared/include` | Python service implementation and shared protocol declarations | Authoritative service data is separate from client device caches |

`client/src/CMakeLists.txt` dispatches the application modules and retains portable core/tool targets. Modules are included from the original source/binary context so QRC URLs, QML imports and existing executable output locations remain stable. `TELEGRAM_LIKE_BUILD_DESKTOP` and `TELEGRAM_LIKE_BUILD_MOBILE` independently control host targets; desktop defaults off on Android/iOS and remains excluded even if forced on there. Widgets and Quick components are discovered independently. Host Qt deployment tools are discovered outside the desktop target, so a mobile-only preview can still package its runtime.

Runtime data is not a source/resource module. Desktop chat snapshots now use platform AppLocalDataLocation/cache/chat and exact account-scoped filenames; the old working-directory cache is an eligible read-only migration source, not the default write location. Explicit cache paths and disabled-cache previews retain their separate semantics. Service runtime databases and attachment blobs belong under server/data, which is ignored except for its README. These locations do not establish service persistence acceptance.

Reusable QR source and its legal/provenance records live under third_party/qrcodegen. Desktop artwork generation projects live under tools/desktop_assets, their import/verification entry points under scripts, and packaged artwork remains under app_desktop/assets with stable resource aliases. The country table lives under client/src/countries. Runtime resources contain neither exporter C++ projects nor QR implementation sources.

DesktopPresentation.cmake owns chat_desktop_presentation and app_desktop_store_test. They are enabled only for a desktop-selected non-device build, independently of Qt availability so existing no-Qt desktop store tests remain usable. Explicit desktop-disabled and Android/iOS builds do not register these desktop targets; shared client core and mobile Quick link their own common targets.

## Main layers

### Presentation layer

- login and registration screens
- conversation list
- chat view with a Telegram-style painted bubble delegate, service/date chips,
  message bottom metadata, media/document surfaces and reaction affordances
- Telegram Desktop-style right details panel with distinct channel, contact and group info layouts
- Telegram Desktop-style side menu, folder/filter tabs, send-as / send options
  composer controls and attachment drop zones
- settings
- device management
- remote-session dialogs

Recommended direction:

- `Qt 6.11.3` for the current desktop UI; mobile UI technology is evaluated separately while preserving the existing Qt Quick frontend
- page and panel structure that can host both chat and remote-control surfaces later

### Application layer

- auth controller
- conversation controller
- message send pipeline
- attachment workflow
- presence and notification controller
- device session controller
- remote-session controller

This layer should coordinate UI and transport without knowing storage details.

### Domain layer

- `User`
- `Device`
- `Conversation`
- `Message`
- `Attachment`
- `SessionInvite`
- `RemoteControlSession`

### Infrastructure layer

- websocket or TCP client
- serializer
- local database
- file transfer worker
- logging
- platform adapters
- screen capture, encode/decode and input injection adapters for the future remote desktop stack

## Client modules

- `app_shell`
- `auth`
- `contacts`
- `chat`
- `attachments`
- `presence`
- `devices`
- `notifications`
- `remote_control`
- `platform`
- `transport`
- `storage`

## Current code scaffold

- `client/src/app/application.*`
- `client/src/app/app_shell.*`
- `client/src/auth/auth_controller.*`
- `client/src/chat/chat_controller.*`
- `client/src/contacts/contact_controller.*`
- `client/src/devices/device_controller.*`
- `client/src/remote_control/remote_session_controller.*`
- `client/src/transport/session_gateway_client.*`
- `client/src/app_desktop/main.cpp`
- `client/src/app_desktop/desktop_chat_store.*`

The current runnable desktop UI lives in the Qt Widgets `app_desktop` target. The earlier auth/chat/contacts controller paths above describe an intended decomposition and are not existing implementation modules. The `app_desktop` shell owns the current Telegram Desktop reference surfaces, including the three-pane chat layout, side menu, settings dialogs, `BubbleListView` message timeline, composer controls and the right details panel variants for channel, one-to-one contact and group info states.

### Shared client state and platform presentation

- `client/src/chat/chat_store.*` owns the canonical client `Message`, `Conversation`, search result and `ChatStore`. This C++20 component handles sync/push application, pending messages, read markers, tombstones, search and the existing account-scoped cache format. It has no Qt, desktop rendering or network client dependency. Delivery state and readers are typed common data; display wording belongs to adapters.
- `client_core` compiles this common state with the existing transport/infrastructure. `chat_store_core_test` links this target without desktop presentation. This is a client read model, not the server's authoritative database or an invented Telegram wire protocol.
- `client/src/app_desktop/desktop_chat_store.*`, compiled in `chat_desktop_presentation`, provides the compatible `DesktopChatStore` facade and desktop-only palette, transcript, HTML and summary rendering. Desktop message aliases refer to the common models rather than copying them.
- `client/src/app_mobile/mobile_chat_bridge.*` uses `chat::ChatStore` directly and links the common core. The Qt Quick adapter retains its current queued UI-thread updates. It does not import desktop headers or link the desktop presentation target.
- Desktop fixture providers stay under `app_desktop`; they are not shared service contracts. Public desktop view APIs accept presentation values rather than fixture providers. Future shared media catalogues and business rules should follow the same common-model/platform-adapter boundary.

Store access remains serialized by the owning adapter; borrowed message/conversation views expire on mutation. This split does not introduce concurrent access guarantees or replace authentication, transport, persistence or service authorization. Desktop Widgets and mobile Qt Quick keep separate navigation, layout and platform behavior; mobile UI acceptance and Python service integration remain independent required phases.

`client/src/emoji/keyword_index.*` is a separate QtCore frontend text module (`chat_client_emoji`). It owns language-pack versions, atomic keyword additions/deletions and prefix/exact matching. It does not depend on Widgets, Quick, desktop sprite resources or network clients; glyph resolution is supplied by the platform adapter. It keeps Qt dependencies out of `client_core` while allowing both Qt frontends to reuse Unicode text rules. Desktop input owners explicitly bind a scoped search callback to their existing selector. Fixture envelopes and account ownership remain in the desktop adapter; they are not Python or Telegram wire models. Remote dictionary fetching/cache and mobile UI consumption still require their own implementation and integration.

`client/src/media/document_media.h` defines portable optional document attributes. Unknown metadata preserves legacy behavior; a known animation flag distinguishes animated documents from ordinary MP4 video. The backend result/sync models and client chat read model use the same value. `transport/document_media_codec.*` owns optional JSON/cache conversion and numeric validation. Desktop rendering and mobile data projection consume the common value without depending on each other's UI. This currently covers regular/animation attributes, not the complete sticker, voice, round-video or music taxonomy.

`document_media_upload` is an explicit outbound capability. Advertising providers must preserve attributes in upload ACKs, sync, forwarding and persistence. Default typed upload methods report unavailable; desktop uses the existing ordinary upload path for non-advertising providers. The preview provider implements an isolated metadata roundtrip. The current project SDK also advertises this capability: Python validates document attributes and encoded bytes in its upload path and commits them with attachment/message data. Existing real attachment and desktop workflows exercise this path; each media kind, access rule and recovery case still needs its own acceptance evidence. The JSON member is the project's service/cache format; an official Telegram adapter must translate its document attributes separately.

The later remote-control build-out should follow an AnyDesk-like product goal with a RustDesk-like engineering decomposition:

- chat UI starts the session
- host and viewer runtime live inside the client codebase
- session negotiation is separate from streaming and input transport

## Key client states

- signed_out
- connecting
- signed_in
- syncing
- ready
- reconnecting
- degraded

The remote-control subsystem will later add:

- remote_idle
- remote_inviting
- remote_waiting_approval
- remote_streaming
- remote_controlling
- remote_disconnected

## Client design constraints

- multi-platform from the start at the interface boundary
- Windows first at runtime feature completeness
- UI must tolerate offline and reconnect states
- remote-control UI must stay isolated from normal chat rendering

## Disconnected desktop actions

Cached conversations and shared media remain available for read-only browsing
without a control-plane client. The shared-media fallback explicitly labels
its results as cached; an empty cache does not prove the server has no media.
Reporting, leaving a group/channel, account features, emoji status, stories,
gifts, and server-owned pin/archive/mute changes require a connection. These
actions must not write mock account settings, treat local archiving as leaving,
or claim server success while disconnected. No offline mutation replay queue
exists. A refused notification toggle is rendered again from stored state.
Connected operations keep their typed RPC success/error handling.

## Backend and account boundary

`backend/ChatBackend` is the live desktop service interface and
`backend/backend_models.h` holds its canonical models. The factory currently
provides only the custom `ControlPlaneClient` implementation. Unknown providers
are unavailable; there is no official Telegram network adapter yet. Shared
store declarations depend on models without importing the TCP implementation.
The legacy normalized JSON push path remains a transitional mapping surface.

Caches are scoped by provider, endpoint/TLS name and account, with both a hashed
filename and embedded ownership marker. Unscoped legacy caches are preserved
but not loaded into new scoped sessions. Switching account resets prior state;
late work is rejected against session/client identity. Remembered credentials
contain no plaintext password; account/server metadata is retained, and app
restart requires credential re-entry until protected session restoration exists.

Peer kind is explicit descriptor metadata, rather than a title heuristic. Full
snapshot, delta, authoritative peer fallback and removed-peer metadata determine
how local state is reconciled. Custom cursor versions remain independent of a
future official connector's recovery state.

## Supported desktop workflow states

The custom backend uses the account username/password form. The welcome action
opens that form before any network request. Original phone/QR screens and the
synthetic QR image are screenshot fixtures only (`--gui-smoke`); normal users
never receive a fake scannable login token or a phone field whose value is ignored.
Failed requests restore all visible retry buttons.

New Group requires a name, then opens contact selection with optional explicit
member IDs. The current-chat-members action fills actual IDs. Channel descriptions
are separate from member IDs; broadcast creation stays unavailable until the
backend supports a real channel contract. It must not silently create a group.

Shared-media continuation rows retain the server next offset. Later pages append
unique message IDs; stale requests from a former peer, client or superseded media
request cannot repaint the current list. Contacts callbacks guard deleted dialogs
and widgets and ignore former clients. Closing Contacts does not refresh it.

## Diagrams

- [Client module map](../diagrams/client-module-map.mmd)
- [Desktop navigation flow](../diagrams/client-navigation-flow.mmd)

## Original-reference visual acceptance

The tracked reference map and remaining parity gaps are documented in
[tdesktop-parity-audit.md](tdesktop-parity-audit.md). Intro assets retain upstream
license/notice and use source logical geometry. Windows offscreen capture loads
system fonts, isolates settings in a disposable test directory, and records binary/source/image fingerprints. Functional GUI smoke,
generated-baseline drift and strict original-reference parity are separate gates.
Strict parity currently fails; no complete 1:1 or official-connectivity claim is made.
Missing evidence is UNVERIFIED, not PASS, and baseline promotion preflights the
complete 25-state set before writing any trusted image.

Native GUI capture accepts an explicit reference map and renders the actual
logical window/splitter geometry before grabbing. It restores the preceding
layout afterward; it does not resize screenshots. PNG client/frame scale and
one-pixel alignment trims are declared per reference. Eight clipped/full-overlay
modal surfaces remain alignment-unverified; JPEG scale is a separate unresolved
family. Historical comparisons using physical frame coordinates are not product
fidelity scores. Capture provenance includes the map fingerprint. Header icons
use painter paths and accessible names; outgoing body/metadata/accent colors
are distinct palette inputs for classic light and readable dark themes.


## Desktop UI parity expansion (TASK-5 / REQ-5)

The actual Qt Widgets frontend now shares pinned Telegram Desktop artwork/fonts, a native-height multiline composer, an emoji popup, local-preview recording states, a dedicated call surface, client-layer sheets, and Windows caption/tray preferences. Contact/profile/group/channel forms and settings entry points use the same application controllers. Modern centered info covers and legacy horizontal JPEG-family covers are separate, declared capture variants. Media/contact rows follow source38px geometry; member rows use58px. Internal peer IDs are not substituted for missing phone/bio/public-link metadata.

`preview-ui.cmd` and `app_desktop_preview.exe` select the in-memory desktop-only provider explicitly. Production startup, provider selection, account/cache ownership and typed RPCs remain separate. Preview microphone paths generate sample WAV without device access. Provider authorization, call media, real audio devices, payment, server-side notification/folder/TTL settings and contact phone privacy are unverified. Local controls do not claim remote effects.

The reference map inventories34 supplied originals and35 actual capture states.26 PNG-family capture geometries are declared verified; nine JPEG-family alignments remain unverified. Source geometry, screenshot reachability and pixel acceptance are distinct. No original reference is promoted to a trusted baseline. See [UI trace](desktop-ui-trace.md), [preview guide](desktop-ui-preview.md) and [parity audit](tdesktop-parity-audit.md) for evidence and remaining differences.

TASK-5 frontend update (2026-11-14): native Settings hub now follows the96px source cover and40px icon/38px plain row styles, with search, profile QR, scroll, interface scale and native subpages. Country picker contains231 official fallback countries; folders filter actual chats and are scoped by provider/server/account. Notification geometry/privacy and preview voice capture/playback controls have isolated actualQt tests. Real media hardware, official auth/provider and enforced privacy remain unverified/unavailable. Reference coverage is35 captured states for34 originals,26 established PNG layout contracts plus9 inferredJPEG contracts. Strict pixel parity remains FAIL; see desktop-ui-trace.md and tdesktop-parity-audit.md for evidence and boundaries.

### Shared GIF catalogue boundary (TASK-46)

`media/gif_catalog.*` owns portable document-GIF values and per-selector query,
opaque cursor, atomic page validation, deduplication and stale-response state.
It has no Qt, desktop, mobile or network dependency. `backend/ChatBackend`
provides optional query/current-item/save contracts; the default returns
unavailable and performs no network calls. Attachment bytes remain in the
existing attachment API rather than the catalogue DTO.

`app_desktop/native_gif_panel.*` owns Widgets layout, asynchronous delivery,
visibility/context cancellation and visible-cell playback through the existing
`NativeCachedVideoPlayer`. The composer adapter reuses prepared attachments and
the existing caption dialog/upload path. The common Widgets header only sees
forward declarations for backend and catalogue types. Future Qt Quick code
must use the shared catalogue/backend contract with its own view and controller,
without importing the desktop panel or copying its domain rules.

The explicit preview adapter binds catalogues to an actor/provider/revision and
references existing in-memory attachments. Its two-result search pages are a
test fixture size. Saved GIFs are a full list; cursors stay opaque. This is not
an official Telegram RPC or a Python persistence implementation. Phase 2 must
implement authorization, current-item validation, persistent saved ordering,
search/provider result identity, attachment access, existing-document reference
sends/deduplication and revision/conflict/error semantics, then exercise real
client/service integration. Inline photo/bot
results, provider sections, all send modes, stickers/custom emoji, mobile UI and
whole-app visual acceptance remain open.

### Shared Lottie/TGS rendering boundary (TASK-47)

`client/src/animation/lottie_animation.*` is a separate QtGui frontend module.
Desktop Widgets and the mobile host link `chat_client_animation` separately;
`client_core`, document/catalogue data, transport and backend remain free
of Qt image/view dependencies. The renderer exposes image/value requests and
owns one serialized native instance. Views own playback clocks, visibility,
account/provider authorization and asynchronous-result lifetime checks.

`third_party/tlottie` contains the unmodified MIT engine source pinned by the
reference preparation script, with a file hash inventory in `UPSTREAM.json`.
`client/cmake/AnimationEngine.cmake` builds its dependency-free std/cpu/c-api
configuration directly with local rustc, without registry access, a second
vector engine, lib_ui or the Wallet Rust umbrella. Gzip uses the same private
Qt zlib export already required by prepared archives. Qt remains6.11.3.

The adapter follows source quality/frame limits and60fps default reduction,
natural versus fitted/even image sizes, premultiplied BGRA, aspect centering,
Fitz/color replacements and mirror/tint requests. Source partial tint blends
RGB and preserves the image's alpha; it is not a SourceIn opacity replacement.
Input/decompressed JSON and output pixels are bounded; gzip CRC and malformed
input fail without creating a usable renderer. External assets are not fetched.

Current verification is native Windows: immutable independent engine frame
goldens, real TGS/plain decode/render tests and desktop/mobile-host builds.
Device cross builds retain the existing path; Rust target/SDK/linker integration
and device proof are mandatory phase3 work. This prerequisite does not complete
sticker/custom-emoji catalogues, views, playback policy or server persistence.

### Shared transparent WebM rendering boundary (TASK-48)

`animation/webm_animation.*` belongs to the same QtGui animation target, outside
the Qt-free chat core. Its public API contains owned Qt images and value/error
types; FFmpeg types and generated configuration headers remain private.
`media/sticker_limits.h` contains portable source document limits, while
`animation/frame_geometry.h` shares aspect fitting with format-specific rounding.
Lottie retains its existing even-size rule; WebM images use integral pixels.

The WebM stream reads an owned memory buffer, accepts VP8/VP9 only, and binds
the existing Qt-deployed FFmpeg ABI through version-checked trusted app/Qt paths.
`third_party/ffmpeg` contains pinned7.1.5 public headers, licenses and hashes,
without codec sources or runtime binaries. Missing/incompatible libraries return
RuntimeUnavailable. There is no CLI runtime, network input or global codec/log
configuration change. The existing general video player remains separate.

The installed native VP9 decoder omits WebM BlockAdditional alpha; the adapter
decodes its ID1 bitstream separately, matches dimensions and8-bit alpha, merges
coverage and returns premultiplied owned images. Direct libvpx is used when
available. State, decoder contexts, timestamps and rewind belong to each
serialized instance. Encoded bytes, frame area, output pixels, queue size and
packet progress are bounded. A view still owns playback clocks, visibility,
authorization and callback lifetime.

Four independent pre-adapter libvpx reference frames verify exact alpha and
RGB within2 conversion levels, timestamps, duration, EOF, rewind and ownership.
Malformed/resource/unsupported inputs, concurrent cursors, opaque clips and an
actual isolated missing-runtime process are covered. Desktop/mobile host builds
pass; no physical device, whole-page UI or Python service acceptance follows
from decoder tests. Device ABI mapping and SDK/runtime integration remain phase3.

### Shared normalized sticker document data (TASK-49)

`media/sticker_document.h` holds portable Webp/Tgs/Webm format, regular/mask/
custom-emoji set kind, alt, opaque set identity and premium/text-color flags.
`DocumentMedia` owns the optional value under explicit Sticker kind. A known
sticker requires valid source-bounded dimensions and consistent kind/payload;
format/MIME compatibility is checked at upload/display boundaries. MIME alone
does not promote ordinary incoming files. Telegram attribute ordering, document
type inference and missing-dimension defaults belong to the official adapter.

The existing `transport/document_media_codec` extends only the own-service/cache
object with strict nested types/enums and escaped strings. Absent, Regular and
Animation retain their existing serialization. Models/store already copy the
whole common value: no parallel platform sticker field set, cache version or
special persistence path was introduced. Real sync, pending/failed/ACK, push,
history, cache, replacement, deletion and actor/provider isolation tests cover
the new data. Malformed attributes remain unknown while the file stays readable.

Preview typed uploads validate metadata, MIME and encoded size before writes;
their byte contents are still fixtures, not server-validated documents. This
historical TASK49 data step predates the current production typed upload path. The mobile bridge exposes
normalized values with deleted-document fields suppressed; QML and native
mobile acceptance remain separate. Current Python authorization, document-byte
validation, storage and sync paths are implemented; complete per-kind acceptance
including forwarding and recovery remains distinct from these fixtures. Native
sticker playback/catalogues/custom emoji consumers continue after this data step.

### Shared sticker frames and native message playback (TASK-50)

`animation/sticker_animation.*` composes the existing WebP image plugin,
Lottie/TGS and transparent WebM decoders behind an owned sequential frame cursor.
It has no Widgets, backend, actor or view clock dependency. Explicit WebP reading
disables per-reader format autodetection; global plugin/settings state is intact.
Lottie keeps its own canvas limits and even fitting: source document dimensions
and vector canvas dimensions are distinct, and source exempts Lottie canvases
from the bitmap sticker-area test. Pixel/input budgets and explicit errors remain.

`app_desktop/native_sticker_playback.*` owns native async fetch/decode, one frame
of lookahead and a presentation clock. Frames wait for their source PTS rather
than repeatedly adding packet DefaultDuration to callback arrival time. Pause
shifts the timeline origin; loop boundaries use decoded stream duration with an
explicit fallback when unknown. Once playback returns to frame zero; enabling
loop again resets a stopped clock. Static cursors release their decoded source
after producing the owned poster. Local budgets currently cap16 live entries and
four in-flight jobs, including retired work. Broader viewport/cache and device/DPR
performance acceptance remains part of the remaining application work.

Each owner supplies provider/account/actor/session/peer context and a dynamic
current-item predicate. Returned fetch identity/MIME/size are checked before
decode; publication additionally checks current generation, entry and owner.
Offscreen/type/attachment/metadata changes retire entries; hidden/minimized,
modal/viewer-covered and StickersChat power policy pause playback. Retired work
holds its own cursor and cannot access a deleted UI owner.

The bubble model owns separate sticker frames keyed by message, attachment and
exact document metadata. Appended roles do not change existing role values.
Known stickers ignore old GIF/image/video cache metadata and display transparent
aspect-preserved frames with the source224 logical bound. Their bottom-info
plate is below the image, rather than overlaying a photo rectangle. Full source
unwrapped surrounding layout, set/premium click paths, inline custom emoji,
effects, high-DPI rendering and complete selectors remain subsequent work.

Main only connects context, visible rows, power/visibility and model publication;
decoding, scheduling and fixture tests live outside that window implementation.
Independent Qt widget tests exercise actual upload/forward/sync, all three
decoders, fixed transparent pixels, clock timing, pause/loop and stale/closed
owners. Main wiring has source-scope validation; offscreen widget tests are not
physical Windows or real provider acceptance. Mobile reuses DTOs and frame
cursor through its own Quick presentation; device SDK/runtime integration and
Python authorization/content-validation/persistence remain mandatory phases.


### Shared sticker catalogue and desktop selector (TASK-51)

`media/sticker_catalog.*` is std-only and belongs to `client_core`.
It owns normalized sticker/group/request/page/action values and per-selector
request state. Favorites and Recent are group kinds, never fake provider set
IDs. Items carry explicit document metadata; byte data and decoded frames are
not copied into catalogue state. Canonical identity, regular-sticker type,
size/MIME, atomic page merge, opaque cursor cycles and stale requests are
validated here. Quick should reuse these values and validation through its own
presentation, rather than importing desktop widgets.

`backend/ChatBackend` exposes optional query/current-item/mutation operations.
Unimplemented providers return Unavailable. The desktop `PreviewBackend`
fixture requires actual existing bytes, validates actor/provider/revision before
writes and replaces state atomically. It provides local search/paging, favorite
and recent removal and set installation. Its 40-item page size is fixture
behavior, not an asserted Telegram search limit or a service wire protocol.

`native_sticker_panel.*` owns Widgets search/grid/footer/set-dialog interaction.
It reuses `NativeStickerPlayback` and the shared real decoders, uses explicit
physical output sizes and keeps logical hit regions. Chat retains the default
16-entry controller budget; this grid uses 96 with the same four in-flight jobs
including retired work. Whole application cache/DPR performance remains open.
The selector uses source400ms query debounce,64px minimum cell,3px hover radius,
36px footer,20 recent display limit and four-viewport near-end search loading.
Favorites/recent share the source clock footer entry. Original favorite masks
are in their own application/stickers resource with pinned provenance; the
older native asset manifest is unchanged.

Main only supplies current composer ownership, modal presentation and normal
prepared typed upload wiring. Actual selected sticker bytes/poster are used;
pending rows retain their decoded poster and are not fetched as attachment
`pending`. Typed ACK then uses the ordinary guarded timeline controller.
Replies/forwards remain explicitly unavailable in this path and preserve the
composer. Reference-document sends, silent/scheduled/retry modes, recording
recent use after send, featured/installed management, long-press preview and
remaining custom emoji/effects/global visual acceptance are still required.
No fixture, host build or offscreen widget check completes live service or
mobile acceptance.

Stage2 Python must implement authenticated provider/account/actor scope,
versioned canonical catalogues, query/set pagination tokens, favorite/recent
and installed-set persistence with conflicts/limits, authorized document byte
lookup, MIME/size/content validation, typed reference sends, push/sync and
restart persistence. Adapters map these normalized values to their own wire
formats; none of the fixture IDs/cursors are Telegram protocol attributes.
Stage3 Quick reuses this contract and decoder layer with separate native
mobile UI and SDK/device validation. Wallet remains last.


TASK-51 verification: the native grid reuses a bounded96-entry controller with
four jobs and first-poster/fair request ordering. Unordered animation work had
starved cells in an actual large viewport; the unchanged greater-than16 unique
visible decoded-item assertion now passes. Six separate painted animated cells
must move when panel animation policy allows it. Repeated items in Favorites,
Recent and packs receive the same accepted owned frame. Visible footer covers
also participate in the bounded player; a direct ID-to-footer map publishes
frames without periodically scanning every cell for each cover. Many installed
packs use a horizontal footer, including platform wheel scrolling, rather than
expanding the selector's minimum width. Original logical icon keys and all nine
existing PNG variants match the pinned7.4.4 bytes.

Set details retain the original immutable actor/peer/provider guard independently
of the floating selector's normal dismissal during modal presentation. Their
initial button is disabled until actual set metadata is ready. A deliberate
catalogue mutation supersedes a background page read and still undergoes the
provider's scope/revision validation. The ordinary selected-conversation upload
path scrolls its new outgoing row into view; tests identify the newly uploaded
ACK, rather than accepting any pre-seeded sticker row.

Eleven current portable/decoder/legacy/missing-runtime results and five actual
Qt offscreen runs pass on the same final desktop binary. Two drawer/account
boot states execute the new actual Main catalogue/normal-send suite and the
original aggregate. Separate Premium/template, selector hover/dock and power
modes remain green. The final synthetic catalogue capture was inspected after
all visible cells/covers decoded. This proves the tested functional subset;
physical Windows, the complete source layout/DPR and all remaining source
branches, authoritative service and actual mobile devices remain unaccepted.


### Shared Qt frontend document summaries (TASK-52, functional subset verified)

`presentation/message_media_summary.*` is a stateless QtCore frontend library,
`chat_client_presentation`. Both Widgets and Quick can link it; portable
`client_core` still has no Qt dependency. It reads the existing normalized
message/document values and does not load bytes, access backend/account state
or own widgets/resources. A present result covers source-confirmed Sticker,
alt-plus-Sticker and animation/GIF with optional comma-caption. Sticker captions
are ignored, caption hiding is explicit, deleted messages do not expose fields,
and MIME alone does not promote WebP/TGS/WebM into a sticker. An absent result
keeps the caller's existing fallback until other document attributes are mapped.
Localized formatting is evaluated on each call, not cached with stale locale.

Desktop notification, conversation-row, generic message/pinned, composer reply/
forward and bubble reply text roles use this shared function. Existing sample
marker provenance and notification privacy guards stay in their owners. Mobile
bridge projects `mediaSummary` using the same function; no Quick page changes
are included and no mobile UI/device acceptance follows from the host build.

Backend stage2 must deliver explicit canonical document attributes and alt with
versioned messages/sync/cache semantics; filenames or MIME cannot substitute
for missing sticker identity. Proper voice/song/video-note and remaining media
attributes, source thumbnails/formatting, all remaining UI functions/global
layouts/DPR and Python/mobile stages remain required. Wallet stays last.


TASK-52 evidence: the new formatter's fixed source-string, caption hiding,
owned-value, raw-literal, deleted and dynamic-translation tests pass along with
all eleven prior domain/decoder/legacy/missing-runtime checks. Five actual Qt
runs pass on desktop binary45110a4d9a076c319bb4d33d19918423305d49113418c759037ce1a1dc1c7142.
Two drawer/account boot states execute the actual notification widgets and
privacy settings, generic message-preview route, composer reply/forward/hidden
caption, conversation row and real bubble reply model. The separate source
captioned-GIF fixture is memory-only and explicitly rejects non-preview backend
use. Draft and notification settings are restored. Sticker/GIF notifications
and the full actual chat-list capture were manually inspected. Original
Premium/template, hover/dock selector and power modes remain green.

Source validation covers1621 frozen inputs and exact inverses for Main, CMake,
bubble model and mobile bridge; all old source outside the approved paths,
core/model/codec/players/workers/QML/assets/reference/preview are preserved.
Both apps link the same QtCore presenter; its unit consumer links no Gui,
Widgets, Quick or Qml. No core state/serialization changes were made. Mobile
projection is source/host-build evidence, not a Quick page/device result.
Full voice/song/video-note/other taxonomy, preview images and text styling,
all remaining functional/UI/layout/DPR work and independent Python/mobile
acceptance remain mandatory. Wallet remains last.


### S31 / TASK-53: download preferences and desktop chooser (functional subset verified)
Shared `client/src/downloads` owns device-local QtCore preferences, validation and pure directory resolution. It has no Widgets/Quick, service transport, account state, file transfer or directory creation. `app_desktop/settings/native_download_path_pane` owns the desktop draft and folder-choice interaction; Main supplies the existing modal host, current-session guard and platform picker. Quick should reuse the shared policy through its own bridge/dialog, not import Widgets. These device preferences are not server-synced data.
Pinned Telegram 7.4.4 `settings/sections/settings_advanced.cpp`, `boxes/download_path_box.cpp`, `core/core_settings.h`, `data/data_document.cpp::FileNameUnsafe` supply Download path, Ask=false, hidden row while Ask, Default/Temp/Custom, and independent Save/Cancel semantics. Folder artwork reuses the existing matching source asset. Search opens the chooser or locates Ask without toggling it.
This checkpoint covers settings and a pure resolver only. Required next: ordinary download integration, explicit Save As retaining a picker, session-owned temporary files and logout cleanup, transfer failure/cancel/manager behavior. No actual user download/physical permissions, backend service, mobile/device or whole-page visual acceptance is implied. Full desktop functional coverage precedes layout/DPR/Windows acceptance; independent Python service and mobile/shared-service work remain mandatory. Wallet stays deferred.

S31 validation: desktop and Windows Quick host builds passed; 13 preference/domain/renderer/legacy/runtime results and 5 actual Qt window runs on desktop SHA256 `82293a6fc616848554f7374e925a393093d714ddb679b8b9519c8988cbd381c1` passed. Two original menu-account boot states cover the real Advanced/chooser/search/persistence/late-owner interactions plus the retained aggregate; Premium/template, selector and power modes also pass. Source review protects 1,587 current frozen paths and 41 prior dependency headers, 1,628 in their union, with 1,617 earlier paths unchanged and exactly 11 approved paths added/modified. Main/CMake contain additions only; shared download target is QtCore-only; existing backend/core/media/mobile/QML/assets/reference and protected user preview remain unchanged. `artifacts/desktop-page-pass565-source-validation.json` records the evidence. Native folder picker is stubbed; physical folder permissions/default-unavailable native branch, final source geometry/theme changes/DPR, actual transfer behavior and service/device acceptance remain open. Initial macro/include-order build failure and misplaced Windows-only link were fixed; a long-path test expectation was corrected without changing source elision, and actual screenshot review corrected the link theme color. Mobile native document-provider URI permissions will require a platform adapter; desktop absolute paths are not assumed to work as Android SAF handles.


### S32 / TASK-54: actual ordinary file download and owned temp storage (functional subset verified)
New QtCore `downloads/download_storage` owns source filename normalization/Windows shortcut-device safeguards, exclusive ordinary file creation with duplicate suffixes, explicit selected-file atomic replacement, fetched attachment id/declared byte-size validation, and per-account temporary directories generated/owned by QTemporaryDir. Paths and native pickers remain platform responsibilities; device-local filesystem paths never become service account metadata. Main reuses its existing current-session/CSP guarded fetch worker and progress, distinguishes ordinary document signal from explicit SaveAs, and retires only the confirmed current logout account's own temp directories. Default downloads use this application's branded subfolder, not an upstream version number. No custom/default folder recursive cleanup.
Pinned source `core/file_utilities.cpp`, `data/data_document.cpp`, `lib_base/base_file_utilities.cpp` and Windows variant, and `storage/storage_account.cpp` define normal versus SaveAs, three directory modes, duplicate names, filename safeguards and account-owned logout temp lifetime. Actual local preview file writes/native-picker boundary and existing logout confirmation tests will validate integration; no production transfer/service/device claim yet. Viewer toolbar Download versus explicit SaveAs, rich file naming/default-prefix variants, transfer manager/streaming/cancel/retry/reopen/real progress, permissions/physical filesystem failure matrix remain required next work. Mobile SAF/document-provider handles require their own platform adapter. Whole desktop functional then layout/DPR/Windows acceptance, Python service and mobile/shared service remain mandatory; Wallet last.

S32 lifetime boundary: current generated temp directories are session-owned and also cleaned on orderly application destruction. Source persistent account temp reuse across restarts is not implemented by this session helper; durable temp indexing/crash recovery remains required with download-manager/cache persistence work. No claim of that source branch from logout tests.

S32 validation: desktop and Windows Quick host builds passed; 14 storage/preferences/domain/decoder/legacy/runtime results and 8 actual Qt runs passed on desktop SHA256 `84d65d7ad9e5d032198f57eb6028a809974184142795bb907a7ab4250b4d5509`. Both original menu-account boot states pass new actual ordinary bubble-signal-to-fetch/write/default-custom-owned-temp/Ask prompt-Cancel/explicit SaveAs prompt-replace-Cancel/duplicate-no-overwrite/binary bytes/stale native picker and drained fetch/error checks plus retained aggregate suites. Premium/template verifies actual confirmed/Cancel/stale logout temp marker behavior; original selector/power/files/sharing/photo suites pass. Shared tests also verify final user-edited shortcut masking and malformed response id/size rejection. Source verification protects 1,704 frozen inputs, 1,695 earlier paths unchanged and exactly 9 approved paths; Root/CMake exact inverses outside declared changes, QtCore-only shared storage, old preferences/pane/backend/core/media/mobile/QML/assets/third-party/reference and protected user preview remain intact. Details: `artifacts/desktop-page-pass566-source-validation.json`. Actual retained file-confirmation capture was inspected; no new global visual/progress/physical permission acceptance. Tests use only artifact-owned settings/files and a stub native picker; the strict PreviewBackend guard rejected the original non-preview test context and was preserved by adding an explicit isolated client/store/draft/generation harness. No production service writes.
Required download follow-up: toolbar Download versus menu SaveAs, local completed-file reuse/open and loaded/active download-manager UI/state, durable temp ownership/indexing across restarts and crash recovery, streaming/cancel/retry/actual byte progress, richer source default filename/type variants, all viewer owners and platform permissions. The session helper's orderly-shutdown cleanup is explicitly different from source persistent account temp reuse; it is not accepted as that durable branch. Python service must authorize attachment references for the actor (including valid forwarded references), supply exact requested attachment ID/byte size/original bytes or a typed error, and later provide real streaming/cancellation/resume semantics. Device directory paths and local downloaded-file indexes stay client-side. These service requirements are recorded, not implemented or validated by the local preview. Mobile SAF/native handles remain separate platform adapters. Whole desktop functional coverage still precedes layout/DPR/Windows acceptance, then mandatory Python service and mobile/shared-service stages; Wallet last.


### S33 / TASK-55: viewer ordinary Download versus explicit SaveAs (functional subset verified)
Pinned 7.4.4 OverlayWidget OverSave pointer release invokes downloadMedia, which delegates to saveAs only when Ask is enabled. Explicit menu SaveAs and QKeySequence Save/SaveAs both invoke saveAs. The native viewer now separates toolbar download from explicit save callbacks and preserves keyboard SaveAs in static/streaming branches. All3 NativePhotoViewer production owners (conversation, own photo gallery, local own photo) are bound; the separate Stories viewer remains required follow-up. Conversation originals reuse the same current-account/CSP guarded fetch path; cached video original bytes reuse QtCore storage. Two profile owners share one loaded-image save helper with post-picker item/image/account checks, current-viewer native dialog parenting, atomic explicit save and device-local directory policy; the platform directory adapter is extracted once for all consumers. Shared QtCore downloads code and portable core remain unchanged.
Own profile metadata supplies decoded QImage without original encoded bytes, so ordinary fallback exports lossless PNG pixels; original encoding requires additional media data/API. Source generated filename/date policy remains unfinished client work (gallery upload dates already exist), not a server blocker. Download index/existing-file open and reuse/save-button local state, manager UI/persistence and cross-restart temp retention/crash recovery/streaming/cancel-retry/real progress remain mandatory next; no completion claim from toolbar separation. Actual viewer toolbar/menu/key/Ask-three-path/byte-pixel/owner checks and original regressions will verify this subset. Desktop functional coverage then layout/DPR/Windows, independent Python service and mobile/shared-service remain open; Wallet last.

S33 validation: desktop and Windows Quick host builds pass. Fourteen prior storage/preferences/domain/decoder/legacy/runtime results are retained on identical unit executable hashes and unchanged shared source. Nine final actual Qt runs pass on desktop SHA256 `edb576bd0d31fdc348b92be5f3c3df808bf51c5c7a06423d84493bc466a3f091`: both original menu-account boot states exercise all3 viewer owners and full aggregate; Premium/template/selector/power/files/sharing/photo/shortcuts regressions pass. Actual toolbar/menu/static-and-streaming Save-SaveAs keys verify default/custom/owned temp/Ask-Cancel, original PNG/MP4/GIF bytes, profile alpha/pixel-preserving fallback, stale account/protected media/replaced profile pixels, arrow-key current-media change during picker and retained closed commands. Cached video explicit SaveAs now uses the shared selected writer and verifies final `.LNK.download` masking. Existing fetch worker/payload/owner/CSP guards remain byte-for-byte unchanged; one Root platform directory adapter serves originals and loaded image exports. Preview fixtures clear/restore media caches as well as client/store/draft/generation/local-photo state. Source verification protects 1,706 frozen inputs with 1,700 prior paths unchanged and exactly 6 approved paths; Main/CMake inverses, all3 owner bindings, shared code/core/backend/models/renderers/mobile/QML/assets/third-party/reference and protected user preview pass. `artifacts/desktop-page-pass567-source-validation.json` records details. Actual toolbar and More-menu captures were inspected; no global geometry/DPR/physical OS acceptance is implied.
Required next remains local download index/existing-document reuse and open, document loaded/loading button state and saved-folder feedback, manager UI/state/persistence, durable account temp across restarts/crash recovery, full client filename generation, separate Stories viewer and real streaming/cancel-retry/progress. Source `computeSaveButtonVisible` explicitly keeps loaded photo save available; only document save depends on missing local path and not loading, so do not indiscriminately hide photo buttons. Source launch resolution warns for executable/unknown types, forces OpenWith for extensionless paths and treats SVG IP exposure separately; native open adapters must preserve those branches and tests must stub OS launch. No backend blocker is invented for local index/naming tasks. Original profile media and animated profile metadata, remaining complete UI functions/layout/Windows, Python service and mobile/shared service remain open; Wallet last.


### S34 / TASK-56: file-open policy and conditional Privacy flow (functional subset verified)
Before local download index/existing-file integration, shared QtCore `downloads/file_launch_policy` supplies source extension categories/platform priorities, IP-revealing MIME/name flags, extensionless ChooseApplication intent, warning/remember decision values and device-local trusted-extension/IP settings. It has no Widget/Quick/account/process launcher. Native settings pane owns only the multiline draft and descriptions; Root supplies its existing native IP toggle row rather than duplicate switch painting. Config and warning shells reuse the modal host/native buttons and actor/lifetime checks. Warning invocation accepts an explicit operation callback and checks file readability/size/modified before and after confirmation; this TASK never executes or launches fixture files. Actual platform open/OpenWith callback and local download index remain required next work.
Pinned `core/mime_type.cpp`, `data/data_document_resolver.cpp`, `settings/sections/settings_privacy_security.cpp` and exact language strings define behavior. Privacy's File open confirmations / Extensions whitelist subsection and search exist only when trusted extensions are nonempty or IP warning is disabled. Defaults hide it. The editor parses at most10,240characters/1,024 space-separated tokens and preserves source case semantics, sorts/deduplicates and saves only on explicit Save; remember merges the displayed warning kind into live settings. Executable/unknown/IP prompts and remember hint/checkbox reproduce source branches; no new blanket warning. Verified-peer bypass is an explicit policy input; current production peer models lack authoritative verified metadata and must not infer it from display names or service-looking IDs. Non-Windows branch source inspection does not imply mobile/Linux/physical OS acceptance.
UI/native controls and persistence will be checked with artifact-owned files/settings and a non-launching operation adapter. The fake .exe is only a byte fixture. Existing shared download/storage/preferences/core/backend/models/renderers/mobile/QML/widgets/assets/reference/user preview stay unchanged. Whole desktop functional coverage, local index/existing file reuse/source photo-vs-document button state/saved-folder feedback/manager/persistent temp/client filename generation/Stories/streaming remain required. Then global layouts/DPR/Windows, Python service and mobile/shared service; Wallet last.

S34 validation: desktop and Windows Quick host builds pass; 15 policy/storage/preferences/domain/decoder/legacy/runtime results and 9 actual Qt runs pass on desktop SHA256 `0db0a4fb85237be945e3176b7606aa3ff2275be6487cc749b23b3873171b6dca`. Both original menu-account boot states test actual conditional Privacy/search/multiline Save-Cancel/IP/reopen/limits/native executable-unknown-IP confirmation/remember hints/extensionless OpenWith intent/explicit verified input and closed-stale-changed-file guards/callback failure; Premium/selector/power/files/sharing/photo/shortcuts regressions pass. All native operation callbacks are non-launching; fake executables are artifact-owned byte files only. Manual inspection covers actual config and executable-warning captures, not full geometry/physical OS. Source verification protects 1,713 frozen inputs with 1,702 prior paths unchanged and exactly11 approved paths; Main changes are additions only, CMake inverse and common prior downloads/storage/preferences/core/backend/models/media/mobile/QML/assets/third-party/reference/user preview pass. Details: `artifacts/desktop-page-pass568-source-validation.json`. Current production peer models have no authoritative verified flag: explicit policy input tests do not grant privilege to sample IDs or names. Shared MIME Windows branches tested; Linux/Mac source branches and physical default-app selection are unaccepted.
Required next: actual local index/existing-file reuse/queued platform Open-OpenWith adapter, document loaded-loading controls/saved-folder feedback/manager/multiple file records/persistence, durable temp across restarts/crash recovery, client filename/date generation, Stories and real streaming/cancel-retry/progress. Independent Python APIs/data/persistence/integration then mobile/shared service remain mandatory after desktop functions/layout/DPR/Windows; Wallet last.


### S35 / TASK-57: shared local download index and desktop document open (functional subset verified)
QtCore downloads/local_download_index owns device-only atomic JSON metadata keyed by stable account scope/actor, peer and attachment, multiple physical copies, newest valid lookup and metadata-only account retirement. Source FileLocation validity compares readable regular file/max4,000MiB/size/exact modification time; this is not a content hash or server authorization. Same pathname updates invalidate old associations, including other objects saved over it. Versioned/bounded parsing and exact integer strings preserve the prior snapshot on malformed input; failed commit does not mutate live state. Device paths never become backend fields. App data supplies the metadata location; automated output/index/files stay under artifacts. An invalid existing metadata file is not silently overwritten.
Desktop app_desktop/platform/local_file_actions isolates native Windows Open/OpenWith and best-effort downloaded-file Internet-zone postprocess respecting the current-user attachment policy. Shared code has no launcher, Widgets, Quick or network. Root ordinary document bubble first checks scoped local record and reuses existing native source warning; queued operation rechecks file/account/provider/generation/CSP. Missing/changed files fall back to ordinary download. Successful original attachment saves, including explicit SaveAs, record the actual written path after postprocess. Verified identity is not guessed from source IDs or display names. Native preview/smoke operations cannot execute files; tests supply explicit collecting adapter. Confirmed current logout clears only current-account metadata and retains existing separate owned-temp cleanup. Session-owned temp still deletes at orderly shutdown; durable temp/restart/crash recovery remains required, stale index paths do not establish acceptance.
Existing storage smoke explicitly forgets only fixture account metadata between independent writer/directory branches; separate new actual bubble checks persistent reuse and fallback. Manager UI/state/loaded-loading bubble and viewer state/saved-folder feedback, durable temp/crash recovery, generated client names/date policy, separate Stories and streaming/cancel-retry/progress remain mandatory immediately following work. Actual platform invocation/default-app UI/NTFS policy and all non-Windows platform choosers are not accepted from build or intercepted intent tests. Whole desktop functions then layout/DPR/Windows, independent Python service and mobile/shared service remain mandatory; Wallet last.

S35 validation: explicit final build return0 for desktop, Windows Quick host and new local index unit;16 unit/runtime results and9 actual Qt runs pass on desktop SHA256 `b37576a32c7d0853acefa350e4606e9937b4ebf6e2ac51a89cd2177750a856c4`. Both original drawer account boot states test actual ordinary document download/persisted index/fresh helper reload/reuse without duplicate/multiple-copy fallback/missing-modified file redownload/explicit SaveAs, queued file-owner-CSP invalidation, native executable warning Cancel/stale/protected-no-remember/confirmed intent, extensionless ChooseApplication, operation failure and defensive preview default no-launch. Premium/selector/power/files/sharing/photo/shortcuts regressions pass. Every fixture file/index/settings and operation callback is isolated/non-launching; the .exe is plain byte data. Source verification protects1,720 frozen inputs/1,707 prior paths unchanged/exact13 approved paths, with Main/CMake/old storage-smoke exact inverses and protected prior downloads/core/backend/models/media/mobile/QML/assets/third-party/reference/user preview. Details: `artifacts/desktop-page-pass569-source-validation.json`. Actual downloaded-file warning capture inspected, no global geometry/physical shell/default-app/NTFS policy/mobile/service acceptance.
Backend contract recorded for later mandatory Python integration: attachment references must be immutable within their account/provider scope, or expose a content revision to invalidate client cached copies; fetch authorization and typed revoked/not-found errors remain server responsibilities. Authoritative peer verified/content-protection state must come from real server data, never display names or sample IDs. Current actual reuse/permission tests use the isolated preview backend; no production authorization claim. Local filesystem paths/indexes never become server account metadata. Shared filesystem index can serve app-owned native paths; Android SAF/provider URI persistence and native choosers require mobile platform adapters, not desktop Widgets reuse.
Required immediate follow-up: persistent proof-owned account temp across restarts/process crash/current logout cleanup, then manager/page/document loaded-loading controls/saved-folder feedback, client name/date generation, Stories/real streaming/cancel-retry/progress. Whole desktop functional coverage then layout/DPR/Windows, independent Python service and mobile/shared service remain open; Wallet last.


### S36 / TASK-58: durable owned account temporary files (functional subset verified)
The existing QtCore TemporaryDownloads helper now preserves files on helper/process shutdown. Full SHA256 of the opaque account scope/actor key names a stable directory under the platform-supplied parent; versioned ownership proof is atomically staged before publishing the directory. Reopen verifies exact basename/canonical parent/non-link root and marker rather than adopting any preexisting folder. Explicit retirement supports a fresh instance using the supplied parent, so confirmed current logout can remove its own temp even before a new download. Root supplies one CacheLocation parent adapter and rejects unavailable cache paths instead of constructing a relative fallback.
Cleanup validates canonical containment at each traversal and never follows symlinks/junctions. It retains the root proof until payload cleanup succeeds, supports retry after a locked payload, and restores proof if final empty-directory removal fails. No parent/default/custom/other-account/unattributed legacy session folder is removed. Same-instance original parent stays authoritative; a caller cannot retarget a cached account entry by changing parent. Missing owned directories can be recreated; corrupt/unowned existing directories fail closed. Account temp durability is separate from local download metadata and from server persistence. Existing filename/payload/ordinary and selected writer functions remain byte-for-byte unchanged.
Shared tests will verify normal destructor retention, fresh helper reopen/retirement, abrupt termination of the test executable itself and recovery, account separation, marker corruption/unowned target refusal, missing directory recreation and Windows locked-payload retry. Downloaded fixture files are never executed. Actual Root Temp downloads and confirmed/Cancel/stale logout remain part of existing Qt checks; the Temp smoke now verifies an independent helper sees the same physical saved bytes and its destruction retains them. This is helper/process lifecycle evidence, not full GUI restart, power-loss durability, every filesystem permission matrix or physical mobile acceptance. Staged initialization orphans and old unattributed session folders are deliberately not blindly deleted; incomplete initialization cleanup remains a bounded maintenance follow-up.
Required next: source download manager/page/state, document loaded/loading controls and saved-folder feedback, full client generated filename/date policy, separate Stories, real streaming/cancel-retry/progress and other whole desktop functions. Then layout/DPR/physical Windows, independent Python service APIs/data/persistence/integration and mobile/shared service; Wallet last.

S36 validation: desktop/Windows Quick host/updated storage unit build return0;16 unit/runtime results and4 relevant actual Qt runs pass on desktop SHA256 `1d756ff3c4048ac07b00ec355f65e6c0338aec17b6b8c053c2b07a80fce4fb3a`. Updated unit proves normal destructor preservation, own test-process abrupt exit/recovery, fresh instance retirement without lookup, two-account separation, corrupt/unowned target refusal, missing-directory recreation and Windows locked-payload ownership-marker retention followed by successful retry. The own unit binary is intentionally executed; downloaded byte fixtures never execute. Both original drawer account boot states retain full current aggregate including actual Temp download and independent helper reopen/bytes, file reuse/native warning/three viewer owners and all older suites; Premium actual logout Cancel/stale/confirmed and Photo pass. Source verification protects1,720 frozen inputs/1,712 prior paths unchanged/exact8 paths, Main and old smoke inverses, original filename/payload/ordinary-selected writer bodies byte-for-byte unchanged, QtCore-only common storage and protected CMake/index/file policy/preferences/core/backend/media/mobile/QML/assets/third-party/reference/user preview. Details: `artifacts/desktop-page-pass570-source-validation.json`. No UI geometry changed; prior settings source capture remains applicable, no new pixel/DPR/physical restart claim.
Remaining lifecycle boundaries: own process exits after a complete file write, so this is not power-loss or every mid-write crash acceptance. Staged initialization orphans, partial unindexed payloads and old unattributed session directories are left untouched rather than guessed/removed; bounded cache-maintenance work remains. Windows symlink/junction source checks are implemented, but the full physical filesystem/link/permission/device matrix is not accepted from the locked-file test alone. Source Advanced has an actual Downloads entry/search route and dedicated manager, still missing here; implement next with complete page/state/context/selection rather than inventing menu items. The source manager explicitly disallows SaveAs in its context menu, groups multiple copies per item, uses prefix-word search and no floating date headers. Native registered-application dropdown before fallback OpenWith and non-Windows choosers also remain client work. Whole desktop functions/layout/DPR/Windows, independent Python service and mobile/shared service remain mandatory; Wallet last.


### S37 / TASK-59: completed Downloads manager (functional subset verified)
`chat_client_text` (`client/src/text`) is QtCore-only string policy: pinned695 accent mappings, exact source diacritic/lowercase/split and all-token prefix search. `chat_client_downloads` owns device-local preferences, filesystem/index/history; `chat_desktop_downloads` (`app_desktop/downloads`) owns only the Widgets page. Main supplies native header/menu/modal/color adapters and current actor/service guards; `app_desktop/platform` owns native open/folder integration. No Widgets/Quick/network in common text/history; mobile may reuse these values/rules through its own bridge, not the Widgets page.
Index reads legacy v1 and writes v2 with explicit Attachment/GeneratedFile provenance plus optional real source-message/name/MIME/start time. Unknown old dates/messages stay unknown; decoded profile exports are local-generated objects, never fake backend attachment IDs. Path lookup is cached with filesystem-appropriate comparison, exact metadata forgetting is indexed, and failed restore cannot override a newer path association. Saved copies group per source item/object, newest download time remains stable even if a valid older copy is used, prefix search indexes original and actual saved names. Metadata failure prevents deletion; timer batches unlink specific fingerprint-checked files without recursive directory or chat-message deletion, and unchanged failures may restore records.
Actual source Advanced Downloads/search opens a dedicated page with source392px/56px header/70px file thumbnail intent, exact3 empty-file assets, native header/context menus, search/no-results, selection100/keyboard, row safe-open and conditional source navigation/forward, Show in Folder, local disk selection/DeleteAll confirmation. Source explicitly has no manager SaveAs or floating date headers. Native operations are intercepted in preview/tests, including default no-adapter paths. Original attachment saves/cached video/both loaded profile export owners record real bytes/provenance; original fetch/owner/CSP/current-image/writer behavior remains. Cloud-recovery hint is not invented because the provider supplies no authoritative guarantee.
This is the completed-file management slice: in-flight queue/cancel/pause/streaming/real byte progress, mixed-peer forwarding controller and unresolved original-message resolution remain required client work. Source narrow width<420 switches from layer to a central section; current native modal host is functional but that section conversion, full back-stack/geometry/DPR/thumbnail styling and physical Windows app/folder acceptance remain required. Rich source client filename generation, Stories and registered-application chooser dropdown remain open. Confirmed file deletion is batched while the window exists; a process exit during cleanup may leave unindexed files and does not establish crash/power-loss recovery. Whole desktop functions then layouts/Windows, independent Python service and mobile/shared service remain mandatory; Wallet last.


S37 validation: Qt6.11.3 desktop and Windows Quick host builds pass;18 unit/runtime results and9 actual Qt runs pass on desktop SHA256 `134d33f3d2913053b6e19f858a350e57c73793a82a4e991656eb82756aea0bd5`. Actual Root Advanced/search completed-file page, empty/error, source accent-prefix/actual saved filename search, keyboard/selection100, exact original-message focus, Forward chooser Cancel, real attachment copies and generated profile whole ARGB32 image preservation, native open/folder intent guards, confirmation Cancel/stale/failed metadata/all-copy/DeleteAll deletion and no chat/foreign-account deletion verified. Prior drawer two account boot states and premium/selector/power/files/sharing/photo/shortcuts pass. Source-only1734 frozen inputs/1711 prior unchanged/exact23 paths, original save payload writer unchanged,695 source accent pairs and3 source empty PNGs exact; common QtCore versus desktop Widgets/platform boundaries preserved. Empty/list/selection/metadata-error captures inspected. Initial nonexistent menu type compile errors fixed with existing configured QMenu; pointer fields initialized; QColor precision diagnostic corrected to entire standard ARGB32 image comparison without changing exporter pixels. No physical Windows folder/app launch, device/global geometry/DPR or full in-flight acceptance.
Latest user additionally requires correcting demonstrably unreasonable code/resource/runtime-data placement across shared/desktop/mobile. Audit confirms combined Widgets/Quick build gate, iOS desktop inclusion and mobile deployment discovery coupled to desktop; CWD desktop cache default; source QR library/artwork exporter code under runtime asset trees; incomplete server runtime-data ignore coverage. Next split frontend build ownership, then address verified resource/code and guarded runtime-data migration in separate scoped batches. Existing source/UI/assets/data and old preview are preserved until each migration has compatibility proof. Desktop functions then layouts/Windows, independent mandatory Python service and mobile/shared service, Wallet last.


S38 validation:4 real host configurations pass(normal dual frontend, QuickControls2-disabled desktop, Widgets-disabled mobile, Qt-disabled core).3 builds pass(normal desktop/mobile, Widgets-disabled mobile including its own deployment, Qt-disabled core).4 newly built portable core/document/sticker/JSON tests pass;18 existing shared unit/runtime results retained with identical executable hashes. Both actual Windows Quick hosts load the real initial disconnected QML root; owned test children are then terminated after4seconds. One complete actual Qt desktop drawer aggregate passes on `7271cc7444c20c3d499c91cfe3efb8ccb17871bc148af9cb7e258749358359f7`, including completed Downloads and prior source settings/media/save/warning controls.17 generated QRC files and213 source/resource path expressions remain exact;1737 frozen inputs/1731 prior unchanged/exact6 files, runtime C++/headers/QML/assets/deploy/thirdparty/data/ref/old preview unchanged. Dependency XML checks inspect actual compile/include/link/project-reference fields rather than global CMake reconfigure metadata. These are host build/runtime checks, not native mobile SDK/device or global UI acceptance. Windows Quick native style currently warns unsupported custom control backgrounds/contentItems; mobile phase must explicitly resolve customizable style and review async bridge owner lifetime.


### S39 / TASK-61: dedicated runtime-data source-control boundary
The dedicated `server/data` tree is ignored recursively, including JSON state, SQLite and transaction sidecars, nested attachment blobs and local backups. Its explicit README remains source documentation. Root-local `.tmp_*.sqlite` examples and only their SQLite WAL/SHM/journal sidecars are ignored; SQLite fixtures elsewhere remain visible to Git. Existing private files are neither read into logs, moved nor deleted. No tracked source files existed in the data tree before this change. Ignore rules do not provide encryption/backups or untrack previously committed files. Server paths/persistence behavior and client UI/cache behavior remain unchanged. This is ownership metadata, not completion of the independent Python service phase.
Next: account-validated desktop cache relocation and licensed QR/artwork-tool/runtime-resource separation with importer compatibility, while continuing remaining desktop functional coverage/layouts, then mandatory Python service and mobile/shared service. Wallet last.

S39 validation:21 source-only Git ignore positive/negative probes pass with synthetic paths;1739 frozen inputs/1735 prior unchanged/exact4 paths. Dedicated runtime data remains untouched; current desktop and protected old preview hashes unchanged. No application build/runtime tests repeated for this metadata-only change.


### S40 / TASK-62: source/tool ownership and retained selector state (verified subset)
The pinned MIT QR encoder is an ordinary Qt-free `client_qrcode` target under `third_party/qrcodegen`; desktop includes its header and links the target, without including a vendor implementation file. Its four upstream/license/provenance files are unchanged. The generated QtCore country table lives under `client/src/countries`, and the Windows desktop preview launcher belongs to `app_desktop`. Sixteen unchanged exporter/recipe files live under `tools/desktop_assets`, outside packaged artwork and mobile/server runtime dependencies.
One explicit development path resolver, `scripts/desktop_asset_paths.py`, maps stable logical source-catalog identifiers to physical source/tool locations. Twenty-five importers retain their renderer, frame/PNG/hash/selection behavior and source-catalog788/22 inventory; source/support inventory is distinct from runtime packaging. Native metadata records relocated physical sources. Two application catalog completeness checks account for their relocated source inputs. GUI validation tracks actual compiled QR/country/CMake inputs after relocation, without treating build-only exporters as runtime sources.
Runtime PNG/SVG/TGS/font/theme bytes and aliases remain protected. Source/recipe files are excluded from the native runtime bundle, while the QR MIT license/provenance are explicitly bundled under their previous aliases. No backend/mobile QML/Wallet/data behavior changes or cache migration in this task. Validate all22 file hashes, importer path/AST/catalog consistency, actual resource payload aliases/builds and native QR/profile/sharing/drawer controls before accepting. Then continue guarded client cache relocation and remaining desktop functions/layouts/DPR/Windows, mandatory independent Python service and mobile/shared service; Wallet last.

Source-validation compatibility repair:10 legacy source-check consumers now collect the actual quoted client/cmake includes through `scripts/client_build_sources.py`, preserving every existing assertion. The reader is source-only and rejects includes outside the client build-module directory; it neither evaluates platforms nor replaces the real build matrix. Both GUI preview evidence scripts track compiled QR/country/CMake inputs after relocation. This repairs the root-only declaration lookup exposed by the native icon check after the build-module split. No runtime C++/QML/resource changes accompany this repair.


S40 validation:22 contained file moves preserve every byte;1744 frozen inputs/1670 prior unchanged/exact96 paths. Main and desktop asset files restore exactly by include-path inverses; desktop_widgets restores exactly by two refresh-call inverses.25 importer AST path-only inverses and CLI imports pass;788 source-catalog entries/22 support hashes resolve correctly.10 source checks pass through actual CMake modules;9 preserve all original assertion ASTs, while the proven obsolete inline-typing/alpha assumptions now check native painter integration and authoritative test registration. Independent original1026 rasters and actual existing native typing raster/widget/power/lifetime suite pass on Qt6.11.3. Normal desktop/preview/Quick host, Widgets-disabled mobile and Qt-disabled encoder/core builds pass. Final desktop `d01a1e27b451189f36c1cd99a71fff48c194dcb8b666e5a5031adb789deb179e` passes6 actual native Main runs:profile/selector/premium/QR/sharing/full drawer;18 prior shared unit/runtime results retained on identical executables.1175 artwork/legal resource payloads and1 QML directory alias exact;13 source-only resource URIs removed and3 declared metadata payloads changed.
The actual profile regression exposed an existing retained gift-selector bug: show/recents force-refresh deleted identical result cells and reset keyboard selection. Only those2 calls now use existing response-equality checks; query/provider/scope/revision/stale-selection handling and the original failing profile assertion are unchanged, and the complete profile suite now passes. Initial failed run and source-check failures remain recorded. Unsynchronized QR snapshots are not full pixel-acceptance evidence. No native artwork replacement, runtime private data access/migration/deletion, physical OS/device/global UI or independent service completion claim. Next shared cache storage/default path migration must preserve pre-auth exact scope, explicit path/empty override and preview isolation; original cache data stays intact. Continue all remaining desktop functions/layouts, independent Python service and mobile/shared service; Wallet last.


### S41 / TASK-63: shared cache ownership and sticker context recovery (verified subset)
`client/src/chat` retains the Qt-free snapshot codec via stream APIs and compatible legacy file wrappers. `client/src/storage` owns QtCore native Unicode filesystem IO, atomic snapshot replacement and shared cache-path policy; it has no Widgets/Quick/network dependency. Desktop supplies its AppLocalDataLocation. Mobile may adopt this storage through its own application-data root/bridge in its independent phase; no mobile QML/SDK acceptance is implied.
Default desktop snapshots use `<AppLocalDataLocation>/cache/chat/<full account-scope SHA256>.json`, independent of launch directory. The unchanged pre-auth scope includes provider/transport/host/port/TLS name/entered account; cached opaque authenticated IDs are not guessed from usernames. Explicit `--cache-file BASE` retains BASE.hash.json semantics (relative to launch directory), and an explicitly empty argument disables IO. Unavailable platform roots disable default caching rather than falling back to the project. Preview/workflow/smoke modes remain isolated.
An exact-scope valid legacy default snapshot is copied byte-for-byte through a staged no-overwrite publication only when canonical destination is absent; source remains untouched. Existing canonical caches win. Malformed/foreign/unscoped legacy files are rejected. Failed native writes retain prior destination; failed loads retain the live model. This provides neither encryption nor a power-loss/concurrent-writer guarantee. Legacy Qt-free file wrappers retain their original behavior; frontend uses the shared atomic adapter.
The dedicated actual DesktopWindow cache check uses its own artifact app-data, legacy and INI roots, no connection/auto-login/native file launch, and exercises real constructor/default/custom/disabled/migration/account/preview paths. It never imports from the real launch directory or reads user cache data. Mandatory Python server persistence is a separate phase; server/data remains dedicated runtime data. Remaining desktop functional coverage/layouts/Windows then Python service then mobile/shared service remain open; Wallet last.

S41 cache-clear review: retaining legacy backups while deleting canonical cache would reimport cleared messages on the next load. Explicit Clear Local Cache now atomically writes a minimal valid empty exact-scope snapshot using the shared storage helper; no cached messages or current-user ID remain; the existing account scope is retained, live messages stay untouched, legacy backup stays intact and the existing canonical file blocks reimport. Failed clear retains prior bytes. Actual Root and common clear/reopen/no-resurrection/failure checks are required before acceptance; this does not prevent a later normal live-state snapshot or define server deletion.

S41 actual UI regression extension (verification pending): two full native runs failed the unchanged delayed sticker-search assertion, while one same-binary profile recheck passed; original intermittent cause remains unproven. A new dedicated existing Root sticker route and independent valid-owner/temporarily covered400ms debounce fixture deterministically prove original NativeStickerPanel remains Loading with zero cells after restore within the unchanged8s deadline. Preserve that failing baseline and original assertions. The repair retires covered work, marks context inactive and reloads on recovery; all three queued completion paths retire an invalid context rather than leave busy/action flags stuck. Permanent actor/owner checks, query, decoder, nested set dialog and reference assets stay intact. Scope extended by2 existing files to14, original1744 baseline preserved. Final focused/profile/drawer/selector/cache/common/boundary/source acceptance required before checkpoint.

S41 test-event-loop investigation: temporary diagnostics showed running watch timer but no new callback during repeated short nested waits; no request backlog (pool0-1/32) and no early loop exit. With identical production inputs, changing only the sticker fixture wait helper to one continuous event loop made the complete drawer pass. Poll remains10ms; a precise8000ms deadline preserves the original8s limit and every original assertion. This is an observed harness liveness correction, not an asserted Qt implementation defect. All temporary production diagnostic properties were removed. Crucially, the exact original production panel still fails the covered-query regression with this final continuous helper within8s, independently proving the production recovery fix remains necessary. Both failing baselines and controlled comparison are retained. See Qt6.11.3 QTimer timer-type contract: https://doc.qt.io/qt-6.11/qtimer.html and QEventLoop: https://doc.qt.io/qt-6.11/qeventloop.html. Final clean code must pass focused/profile/drawer/selector/cache/boundary checks before acceptance.

S41 final validation: normal Qt6.11.3 desktop/Quick host/cache/core builds, Widgets-disabled mobile/common storage and Qt-disabled core builds pass. Final desktop SHA256 `5f2b8efe6ec0efde4f9a5611c556c1d20c59087eaddd2c1f17f25614bd66d358` passes5 actual offscreen Main runs: cache, dedicated stickers, full profile, selector and full drawer.2 cache/core units and4 separately built boundary units pass;18 prior shared test records checked on exact executable hashes with changed binaries rerun, including one explicitly unavailable-runtime fixture scenario. Actual Root validates pre-auth/default/Unicode custom/empty disable/raw exact-scope import/no overwrite/account switch/clear-reopen no legacy resurrection/live memory unchanged/preview isolation/no network. Common cache covers native Unicode own-process reopen, locked atomic save/clear failure preserving bytes, malformed/foreign/unscoped read/import/model atomicity.1749 frozen inputs/1735 prior unchanged/exact14 file paths; entire original codec/Main narrow inverse and original whole sticker test restored by provider/new-block/include and continuous wait-helper inverses, original8s deadline/assertions unchanged,6 small panel source regions reviewed.10 source guards pass, Qt-free core/QtCore no UI-network boundaries and protected assets/Wallet/mobile QML/ref/old preview retained. No physical OS/global layout/DPR/service/device/power-loss acceptance.
Original full profile and drawer each failed the original delayed sticker search assertion; independent profile passed unchanged. Failed logs are retained, exact original transient events were not conclusively traced. Separately, a new actual-widget valid-owner/temporarily covered debounce fixture deterministically failed on exact original production panel (visible1/owner1/uncovered1/cells0/Loading after restore) within unchanged8s and passes after minimal recovery. The fix retires invalid context work, resets active/busy and reloads current query on restore; all3 queued completion paths use the same guard. Final focused/profile/drawer exercise search, favorite/recent/set modal/install/remove/real preview send/ACK/timeline. A controlled same-production comparison additionally proved fixture event-pump liveness: repeated short nested waits stopped watch callbacks despite running timer, no early loop exit and pool0-1/32; continuous event processing passes complete drawer with same10ms poll/precise8000ms deadline/all original assertions. Exact original panel still fails with final helper, independently proving production repair. All temporary properties removed. This repairs a proven reproducible defect and fixture liveness without asserting a Qt internal bug or tracing every earlier transient event. The first focused harness used an unwritable default peer; corrected existing explicit fixture conversation CLI, no backend permission bypass. An unapplied edit/build attempt was retained separately and not accepted.
Clear-cache review also caught retained-backup resurrection before checkpoint: atomic minimal empty exact-scope snapshot preserves live messages and original backup while blocking reimport; a later ordinary live-state save may repopulate cache as before. This is local client policy, not cloud deletion or mandatory Python server persistence completion. Continue source-confirmed whole desktop media saved-file feedback/link, mixed-peer forwarding, in-flight queue and remaining workflows before full layouts/DPR/Windows; independent mandatory Python service then mobile/shared service/device (Quick style/async owner), Wallet last.


### S42 / TASK-64: source image quick-save feedback (verified subset)
The saved-image feedback widget belongs to desktop `app_desktop/media`; original22x18/44x36/66x54 check masks and their pinned source/style/license manifest are runtime component assets under `assets/application/media_saved`. The byte-copy/verify importer lives under `scripts`, with no development source in packaged artwork. Existing native788 catalog/icon map/support/source locations and existing resource payloads remain unchanged. Shared core/storage and mobile/server modules are untouched.
Pinned7.4.4 `downloadMedia()` sends Ask to `saveAs()`; the image quick-download branch shows the saved toast, while the corresponding explicit SaveAs branch does not. This subset adds feedback only after real successful ordinary image writes in message-photo and both loaded-profile export owners. It does not generalize the image phrase to video/GIF/Stories or change explicit/Ask paths. Source16px text, white/source toast color,22x18 check at23/21,55/19/29/20 padding, radius9,200ms/2000ms/2500ms phases and Downloads link are used with existing Interface animation policy. Current-owner/image guards, viewer lifetime/resize, no native popup/focus steal and exact committed path routing are required.
The folder link uses existing safe platform reveal and current actor guards; preview/tests require intercepted intent and cannot default to OS launch. Attachment fetch/validation/writers/provenance and generated-profile pixel semantics stay unchanged; a UI-only success callback receives the committed path. Existing3-owner real Qt smoke extends mouse/keyboard/repeated/default-custom-temp/expiry/close/stale/failure/negative Ask-SaveAs-video-GIF coverage. Full page geometry/DPR/physical OS acceptance remains separate and open.
Server requirements remain authoritative scoped original attachment ID/name/MIME/size/bytes/errors, with real stream/progress/cancel and original profile-byte metadata still required independent work. Local filesystem paths stay client-only; decoded PNG profile exports do not prove remote original-byte support. Continue whole desktop functions then layouts/Windows, independent mandatory Python service then mobile/shared service/device; Wallet last.

S42 validation: Qt6.11.3 normal desktop/mobile and independent Widgets-disabled mobile/Qt-disabled core builds pass. Final desktop `91d628f403e18667e729032e17d558394381d27370e90048e889276de1e80af6` passes3 actual offscreen1x Main runs:full drawer/profile/selector. New actual3-owner source image feedback verifies committed-only success/original22x18 check/16px/source text and local link, real mouse and Tab-selected-anchor/Return exact-file intents, actual duplicate/custom/temp names, no native popup/focus steal, resize/repeated/expiry/queued close/stale account/failed-write and default preview no-OS failure handling; Ask/explicit SaveAs/Cancel/video/GIF remain distinct. All50 original PNG/video/GIF/profile full-pixel/actor/CSP/picker assertions are retained exactly.1756 frozen inputs/1743 prior unchanged/exact13 paths/7 new, entire Main and old CMake restore by narrow inverses,3 pinned mask hashes and existing native788 catalog/old resource bytes/source declarations unchanged. Shared core/storage/backend/mobile QML/Wallet/ref/protected old preview remain intact.17 prior shared executables checked by exact hash plus1 explicitly unavailable-runtime fixture record retained.10 source guards pass.
First UI failure was keyboard test pressing Enter without choosing the anchor; actual mouse worked. Qt6.11.3 source confirms Return requires a selected link: https://raw.githubusercontent.com/qt/qtbase/v6.11.3/src/widgets/widgets/qwidgettextcontrol.cpp . Fixture now exercises real Tab selection/Return and asserts selected Downloads, with no shortcut signal activation for the positive path. Failed runs retained, temporary logs removed. Direct opacity-effect child grab was empty despite correct viewer; final evidence captures real parent composition,409x61/check72white pixels at23,21, inspected source-intent appearance. This is not global/DPR/physical pixel acceptance. Remaining whole desktop functions/loaded-loading controls/in-flight queue/mixed-peer forwarding/video-Stories/original profile bytes and layouts/Windows, independent mandatory Python service then mobile/shared service/device remain open; Wallet last.


### S43 / TASK-65: desktop presentation build ownership
The existing desktop facade and original store-test declarations were extracted unchanged into client/cmake/DesktopPresentation.cmake. The client dispatcher includes this module after platform/options resolution, only for desktop-enabled non-device builds. This closes the remaining unconditional desktop target registration in mobile-only configurations. Existing source paths, target names, outputs and default no-Qt desktop-test compatibility remain stable. Verified generated CMake graphs retain both targets in default and no-Qt desktop builds, and omit them in explicit desktop-off, Android and iOS condition configurations. Normal desktop/mobile, desktop-off mobile and no-Qt core/facade builds pass; all3 original facade/core executable checks pass with the required isolated core cache path. Host graphs and builds do not substitute for physical device or full UI acceptance.

S43 scope proof:1756 frozen inputs,1753 existing paths unchanged,exact4 edited/new paths including1 new CMake module; entire old client source CMake restores by declaration-extraction inverse. No application sources, QML, assets, server, runtime data or protected preview edits. Initial core-unit invocation omitted its mandatory isolated path and failed before running its scenarios; corrected invocation passes, failure log retained. Initial source audit normalized Windows path separators and deferred binary hashing until linker completion. Final diff whitespace check passes.


### S44 / TASK-66: ordinary document availability (verified subset)
Pinned history_view_document.cpp selects historyFileDocument after loaded and download otherwise. Desktop Root projects valid current-account/peer LocalDownloadIndex attachment records into an appended DocumentAvailableRole. The existing ordinary unthumbed document painter switches only this glyph, using original32/64/96px masks in application/documents; importer stays scripts. Existing788 native catalog and all old aliases/artwork stay unchanged. Role numbers remain stable; no filesystem I/O in paint/model data, shared core/server loaded flag or optimistic transfer completion. Root recomputes on render/index/save/manager changes and bubble click; external filesystem changes are observed there, not by an always-on watcher. Actor/scope/peer changes clear local projection. Existing payload/write/guarded open/index behavior and original smoke assertions are preserved; new actual viewport download/open/missing-modified/reopen/owner checks and captures required. Server original bytes/identity/errors remain authoritative and local paths stay client-only; real streaming/cancel/progress, remaining whole desktop functions/layouts/Windows, mandatory independent Python service then mobile/shared service/device remain open, Wallet last.

S44 verified subset: normal Qt6.11.3 desktop/mobile and independent desktop-disabled mobile/Qt-disabled core builds pass. Current desktop 8aa21b61162f15cbab8a4f937a09d31141b3df28be646a88795912a7f3ee6b5d passes actual full drawer and selector offscreen1x runs. New real viewport event tests prove undownloaded arrow to source loaded glyph after successful write, exact original bytes, persistent index reload, real safe-open intent, missing/modified file invalidation and actual redownload, actor/account-scope/peer isolation. Account-scope test reloads same attachment data so an empty model cannot satisfy the negative case. Two actual delegate row captures were inspected and show the source download/document glyph transition; this is intent/interaction evidence, not whole-page/DPR/physical acceptance. All original local reuse/warning/payload assertions remain unchanged by full inverse.1757 frozen inputs/1749 prior unchanged/exact13 paths/5 new, original Main/model/CMake/smoke inverse,3 pinned raw masks and unchanged native788 catalogs/artwork/resource aliases/QML/shared/backend/Wallet/ref/protected preview.17 prior shared executable hashes retained plus1 explicit historical unavailable-runtime fixture.10 source guards pass.
Initial build failed on the new glyph helper call signature; corrected to the existing resource-base/color API with no extension or extra size argument, then final build and both GUI suites pass. Artifact source inverse audit corrected cancellation of an intermediate enum insertion/removal and reading actual saved baselines; old role numbers and original full sources restore exactly. Failures retained; no assertion weakened or installed skill changed. External file changes are detected on existing render/index/click refresh, not by an always-on watcher. Real in-flight/cancel/stream/progress, coherent mixed-peer forwarding and remaining whole desktop functions/layouts/Windows remain required, then independent mandatory Python service auth/APIs/data/persistence/integration and mobile/shared service/device; Wallet last.


### S45 / TASK-67: concurrent ordinary download and internal progress (verified subset)
An actual Root fixture on unchanged production Main reproduced two ordinary requests before GUI event processing writing overlap.txt plus overlap (2).txt. Baseline preserved with exact original Main hash. Active ordinary downloads now use the existing request QObject lifetime and a provider/generation/account/actor/peer/attachment identity. Matching active requests coalesce; completion clears identity before DeferredDelete. Explicit SaveAs is not coalesced. Existing fetch/validation/writers/payload/provenance/open/CSP/owner guards remain intact. Actual overlap, distinct attachments, completed retry, failed-write retry and concurrent explicit SaveAs tests required.
The existing transfer_wrap is hidden, so this subset does not establish visible native transfer UI parity. Its artificial35/75 percent values are replaced by unknown/busy state; committed100 and failure0 return to determinate range. Real upload byte callback unchanged. Qt6.11.3 QProgressBar min/max0 behavior: https://doc.qt.io/qt-6.11/qprogressbar.html . No backend streaming API or true queue/cancel capability is asserted. Exact6 existing desktop/docs files; shared storage/core/backend/mobile/assets/Wallet remain unchanged. Whole desktop functions/layouts/Windows, independent mandatory Python auth/APIs/data/persistence/integration then mobile/shared service/device remain open; Wallet last.

S45 verified subset: original production Main SHA6971d48c507a499ceffc8f4e9a1dd915e4dd7fcd60d2c37f11d1058b2246cc48 with only overlap regression added deterministically failed by writing overlap.txt and overlap (2).txt; original baseline binary/log retained. Final normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. Desktop f4ffa9f0613c8573b3f4b9ef0253ecd05cd55bc5049e6b40de6345ae731789ab passes actual full drawer and selector Qt offscreen1x suites. Actual same-attachment concurrent ordinary requests yield one original-byte file; distinct attachment concurrency, completed re-download, write-error then successful same-attachment retry and two explicit concurrent SaveAs files all pass. Actual hidden progress widget starts busy before queued callback processing, committed success resets determinate100, failed fetch and failed write reset determinate0; real upload-byte callbacks remain unchanged. Original tests/assertions/write/payload/open/provenance/owner/CSP semantics retained by entire Main and smoke/header inverses.1762 frozen inputs/1756 prior unchanged/exact6 existing paths/no new,10 source guards/diff check pass,17 exact shared executables retained plus1 explicit unavailable-runtime historical fixture. Assets/native788/source resource aliases/QML/common/backend/server/Wallet/ref/protected preview unchanged. No source edits during builds/GUI.
This is a proven concurrent-request repair and hidden internal state correction, not visible native transfer manager/queue/cancel/stream completion. Current request identity is transient QObject GUI ownership; no server schema, credential or persistent data changes. Native pending/cancel/real progress, mixed-peer forwarding and all remaining desktop functions/layouts/Windows remain open, followed by independent mandatory Python service auth/APIs/data/persistence/integration then mobile/shared service/device; Wallet last.


### S46 / TASK-68: selector/shared playback ownership (verified subset)
Desktop-only GIF and sticker selector panel pairs now live under app_desktop/emoji. The previous desktop sticker playback controller is GUI-neutral: QObject/timers/thread-pool/QImage/shared backend and decoder, with no Widgets/Quick/view types. It now lives under shared animation/sticker_playback with animation::StickerPlayback, StickerPlaybackScope and StickerPlaybackItem names. This is a mechanical path/namespace/type-token relocation; all playback logic and original test conditions remain unchanged. Shared chat_client_sticker_playback links common core/animation/QtGui, desktop and host-mobile can link it independently; each frontend owns view policy/callbacks and rendering. Existing native animation engine cross-compilation boundary remains, so device SDK/engine/QML use and mobile acceptance are still separate pending work.
Six explicit in-workspace file renames and actual include/CMake consumers, no forwarding shims or duplicate code. Existing runtime asset URLs/bytes/manifests (consumer basename still correct), common decoder/backend/model/QML/server/runtime data/Wallet/protected preview remain unchanged. Validate whole original source/test bodies by path/type/namespace inverse plus real graph/builds and original playback/catalogue/full drawer/selector suites. Whole desktop functions/layouts/Windows, independent mandatory Python service then mobile/shared service/device remain open, Wallet last.

S46 verified subset: Qt6.11.3 shared playback target and normal desktop/mobile builds, independent desktop-off Widgets-disabled mobile/common target and Qt-disabled core builds pass. Generated normal/mobile CMake target graphs prove common playback depends only on shared core/decoder and QtGui (no desktop/Widgets/Quick includes or target dependencies), host-mobile links common playback, and desktop no longer compiles its own playback copy.3 actual current Main offscreen1x runs pass: full drawer (including original WebP/TGS/WebM playback and catalogue), selector and dedicated sticker route with explicit writable fixture peer. Desktop SHA256 17d4bda701138e686fe3f8e51dea3061e439954b07626026e228247f1c5820bb. All original test conditions and playback behavior bodies restore byte-for-byte after mechanical include/type/namespace inverses.1762 frozen inputs/1748 prior unchanged/exact20 old-new-consumer paths/6 moves, old files absent and no shims/duplicates, original CMake declarations restored except explicit ownership/link changes. Runtime resource aliases/payload/catalogs/native788, decoder/backend/model/QML/server/runtime data/Wallet/reference/protected preview unchanged.10 source guards/diff check pass;17 exact shared executables retained plus1 explicitly historical unavailable-runtime fixture record.
Desktop selector panels remain Widgets-only under app_desktop/emoji. Shared animation::StickerPlayback owns neutral timers/decoding coordination while frontends own view callbacks/policy; no mobile QML feature or device runtime acceptance is implied. Native engine cross-compilation boundary is unchanged. Remaining desktop whole functions including sticker reference/reply/send modes/recents and native download pending/cancel/queue/mixed-peer forwarding, then layouts/DPR/Windows still required. Independent mandatory Python auth/APIs/data/persistence/integration then mobile/shared service/device remain required; Wallet last. Source gate initially required explicit source-only/fixture-only boundary words, corrected before edits; no installed skill changes.


### S47 / TASK-69: portable media send intent prerequisite (verified)
backend/message_send_options.h defines Qt-free reply ID/silent/scheduled timestamp intent shared by desktop/mobile. ChatBackend adds opt-in attachment_send_options capability (formal adapters remain false) and non-pure plain/chunked methods: default options delegate old ordinary/typed methods; unsupported non-default options return an explicit error before transport or progress, never silently downgrade. Negative timestamps reject before mutation. Opaque reply identity, actor/peer authorization and time policy belong to providers. Common pending attachment creation accepts a defaulted final options argument and populates existing reply/silent/schedule fields; existing cache codec stays unchanged.
Only isolated PreviewBackend currently implements the new contract, sharing the original payload writer and existing text reply/schedule semantics. Portable unit and isolated3-format plain/chunked ACK/sync/history/bytes/invalid atomicity tests required; existing assertions remain. This is a prerequisite, not completed frontend wiring: next task must bind actual sticker/media menu/send flows and preserve draft/owner/cancel/ACK semantics. Reference send, recents, repeat/TTL/rich-caption and native download queue remain separate required work. Source api_sending.cpp715 increments sticker use after SendExistingMedia call; do not invent server-ACK timing for source recents.
Mandatory Python phase must implement advertised media options in authenticated transport/service, validate account/peer/reply/media permissions and time, preserve typed metadata and options in canonical ACK/event/history, persist and execute scheduled sends with idempotency/errors/cancel/retry; no client field authorizes an action. No new RPC schema/production capability or server persistence is claimed here. Mobile Qt Quick UI/device and shared-service integration remain independent required phase; Wallet last.

S47 verified prerequisite: normal portable unit/shared targets/desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. New options unit passes in both normal and explicitly Qt-disabled builds, covering default false/unsupported no-downgrade/no progress, negative atomicity, legacy pending defaults, reply-silent-scheduled pending fields, existing stream cache and canonical ACK merge. Native shared cache unit passes.3 actual current Main Qt offscreen1x runs pass: full drawer, selector and dedicated stickers on 9d00b2149f97ea8ca573a8bd599000289fd5d1c3963a4b7dbe33f38729697d2a. Independent preview contract checks24 valid3-format/plain-chunked/default-silent-reply-scheduled sends with original bytes and canonical ACK/sync/history, plus negative schedule/missing reply/invalid attributes without partial message or completion. Original full UI/assertions preserved.1762 frozen inputs/1754 prior unchanged/exact10 paths/2 new, whole old common/backend/preview/test/CMake restoration by narrow inverse, cache codec and Main/UI/QML/resources/decoder/Wallet/ref/protected preview unchanged.17 existing shared targets rebuilt;10 changed executables rerun successfully and7 unchanged executables retained by exact SHA, plus1 explicit historical unavailable-runtime fixture record.10 source guards and2 existing in-memory server/connector regression scripts pass; these do not validate the new Python service operation.
Initial new portable fixture selected a nonexistent room and failed before model checks; added explicit fixture sync room, same assertions then pass. Failure log retained; no production rule altered. Per-task shared test classification strips inherited historical markers so10 reruns/7 exact retentions are explicit. Backend options remain false for formal providers and no real RPC/schema/authorization/persistence is added. This is shared intent and isolated preview proof only. Continue actual sticker/media menu/send/draft/owner/ACK integration next; do not count this prerequisite as completed UI. Reference send, recents/source attempt timing, repeat/TTL/rich captions, native transfer queue/cancel/stream/mixed forwarding and remaining whole desktop functions/layouts/Windows remain required. Independent mandatory Python service then mobile/shared service/device; Wallet last.


### S48 / TASK-70: prepared media stash UI options (verified subset)
Existing native stash menu Send without sound, reply snapshot and native schedule dialog now use shared MessageSendOptions with current ordinary/typed/chunked worker and pending fields. Default worker branch remains intact. Failed owned files retain quiet/time flags and effective per-file captions for retry; existing request IDs protect newer stash/composer state. Source candidate was confirmed on unchanged production upload/stash function hashes: failed first file plus successful last left retained draft caption empty. Baseline actual files run failed with the specific caption assertion, logs/function hashes retained. Fixture grouping was made explicitly independent before baseline execution; no production changes in baseline.
Fix stores each failed file effective transmitted caption and chooses the remaining final caption for retry. Per-stash immutable identity now guards both old menus and date forms against sending replacement content. Native date form reopens retained valid time; unsupported/invalid/expired/repeating/rich/group/cover/encode/edit/forward states remain explicit and keep data. Preview-only atomic capability switch tests unsupported providers; formal backend contract/capability remains unchanged false. Actual UI test helper lives under desktop/tests, operates real menu mouse/date submit/pending/canonical/failure/owner paths, no new product widget.
Subset is prepared-file stash integration. Ordinary send-files sheet and sticker menu wiring, full failed-bubble retry identity/idempotency/persistent outbox, reference/recents, source repeat/TTL/rich captions and native transfer queue/mixed forwarding remain required. Mandatory independent Python authorization/persistence/scheduled dispatch/idempotency/integration then mobile/shared service/device; Wallet last. No real server scheduling or global/DPR/physical acceptance claimed.

S48 pre-build review: rejected unsupported options leave the prior stash payload/caption/flags unchanged; an unsupported schedule form keeps its visible choice. Only accepted queued operations stamp prepared quiet/time flags, and failed queued operations retain those exact flags for retry. A synchronous queue refusal restores the previous file snapshot. This preserves legacy normal-send recovery after a rejected optional command.

S48 verified subset: five actual Main Qt offscreen1x suites pass (files, stash, full drawer, selector, stickers), all on 40fd06ff40f3233a2aee1762cba6aa33743d59e092ef86b0a12f87efb382860e. Normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. Original production functions plus regression deterministically reproduced failed-first/successful-last caption loss; repaired effective retained captions now pass with original assertions intact. Actual menu mouse and native date submit tests cover reply/silent/schedule, Cancel/reopen, pending/canonical ACK metadata and bytes, unsupported capability data retention, failed-read intent retention/payload repair/retry, stale actor/menu/date replacement and late ACK safety. Schedule screenshot visually inspected in actual Main composition.1764 frozen inputs/1758 prior unchanged/exact8 paths/2 desktop test-only new files; whole prior Main/preview/header/CMake restore by narrow inverse.10 source guards pass,17 exact shared executable hashes retained plus1 historical unavailable-runtime fixture explicitly recorded. Shared contracts/core/cache codec/QML/resources/Wallet/reference/protected preview unchanged. These are isolated preview checks, not real server authorization/scheduling/persistence, physical Windows/global/DPR or mobile device acceptance. Ordinary send-files sheet/sticker send menu integration, failed-bubble retry identity/durable outbox, reference/recents, repeat/TTL/rich modes and native transfer queue remain required. Continue whole desktop functional coverage before whole layouts, then independent mandatory Python service and mobile phases; Wallet last.


### S49 / TASK-71: ordinary prepared file sheet options (verified subset)
Existing native sheet Reply/silent/schedule now routes common MessageSendOptions through verified ordinary/typed/chunked worker and pending/canonical fields. Existing date form and Send button reused, optional capability false preserves files/caption/date. Forward/edit/rich/group/TTL/spoiler/quality/cover/encoded/as-document/repeat rejection unchanged. Desktop-only actual UI helper lives under app_desktop/tests; no new shared flags or mobile view dependency. Test actual mouse/date submit, Cancel/reopen, unsupported data/choice retention, pending/canonical original bytes and newer composer/stale actor. General failed-row retry/durable outbox remains separate; existing upload worker behavior unchanged. Sticker options/reference/recents and all remaining desktop functional/layout/Windows acceptance remain required, followed by independent mandatory Python auth/APIs/data/persistence/scheduling/idempotency/integration then mobile/shared service/device; Wallet last.

S49 verified subset: five actual Main Qt offscreen1x suites pass (files, stash, full drawer, selector, stickers) on 94be6000e925309b10859df7cc721ef9b9835dbeb3ab984997d1f47c0ff0e2f8. Normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. Actual ordinary sheet menu mouse and native date buttons verify reply/silent/schedule pending/canonical metadata and original bytes, Cancel/reopen, capability-false file/caption/date retention with capability-restored submit, newer live composer preservation and stale actor menu/date rejection. Actual schedule composition screenshot inspected.1766 frozen inputs/1762 prior unchanged/exact6 paths/2 desktop test-only new, whole prior Main/CMake restores by narrow inverse, all original assertions intact.10 source guards pass;17 exact shared executable hashes retained plus1 explicit historical unavailable-runtime fixture. Read-only common-directory audit found no desktop/Quick page includes across scanned shared C++ modules. Shared/core/backend/provider implementations/QML/resources/Wallet/reference/protected preview unchanged.
The original unsupported-media fixture assumed silent sending was always unavailable; after this feature its raw page pointer was read following successful page closure, causing its first run to crash. Kept every original assertion and explicitly revoked optional capability for that retention-only fixture block, restoring it by scope guard. Added supported-path tests remain independent. Failure log retained; no production fallback or assertion weakened. Source-edit script initially replayed two insertion prefixes, caught by full-source inverse before accepted GUI; duplicates removed. Planning replay appended duplicate task sections, corrected before edit gates; future resume tails avoid replay. These are execution corrections, not installed skill changes.
This is ordinary prepared-file sheet option wiring only, not full media functional parity or delivery persistence. Failed-row retry/durable owned outbox, sticker option menus/reference/recents, repeat/TTL/rich/group/encoded variants and native transfer queue remain required. Continue desktop functional coverage then layouts/DPR/physical Windows; independent mandatory Python authorization/APIs/data/persistence/scheduled dispatch/idempotency/integration then mobile/shared service/device; Wallet last.


### S50 / TASK-72: native sticker send menus and reply intent (verified subset)
Pinned stickers_list_widget.cpp FillSendMenu precedes favorite/set/recent actions. Native desktop sticker menu adds silent/schedule/reminder as source peer permits; actual selected intent captures existing shared reply/silent/time fields and an accepted-queue callback before asynchronous byte fetch. Newer composer state is compared before clearing accepted reply. Owned original payload reaches Root before native date covers selector, preserving original suspension/generation guards. Optional generic media callback reuses original date/repeat/silent controls; text/stash/file-sheet branches retained. No shared protocol duplicate, new backend/service capability, or mobile view dependency. Desktop tests live app_desktop/tests; existing catalogue/playback/favorite/set/recent assertions untouched. Reference sending/recents source-attempt policy/durable owned failed-row retry/outbox and all remaining whole desktop/layout/Windows remain required, followed by independent mandatory Python authorization/APIs/data/persistence/scheduled dispatch/idempotency/integration then mobile/shared service/device; Wallet last.

S50 verified subset: five actual Main Qt offscreen1x suites pass (files including new native sticker send actions, stash, full drawer, selector, dedicated stickers), all on 5fb304cc30b1e670be05498478f2548c8990dacf9c056b323daef1e93c0f3d26. Normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. Actual sticker cell and context menu mouse events verify source action order and original icons, Reply/silent/schedule canonical typed bytes and pending model metadata; native date Cancel/reopen/unsupported retained choice then accepted retry, immutable pre-fetch intent/newer reply draft retention and stale actor date rejection. Menu and date composition screenshots inspected.1768 frozen inputs/1762 prior unchanged/exact8 paths/2 desktop test-only new files; full prior Main/panel/header/CMake restore by narrow inverse and original assertions intact.10 source guards pass,17 exact shared executable hashes retained plus1 explicit historical unavailable-runtime fixture. Common/core/providers/server/mobile/QML/assets/Wallet/reference/protected preview unchanged.
Initial new menu fixture used synthetic mouse events without moving the physical cursor, while hover hiding still read QCursor; its quiet-send ACK check failed. Aligned this fixture with existing catalogue tests by disabling hover automation in that fixture only; the same actual mouse/menu/canonical assertions then pass. Original hover/selector tests remain unchanged, no product hover/owner guard relaxed and no deadline/assertion weakened. Failure log and first binary hash retained. This is a fixture correction, not a claimed production hover repair. Whole-source inverse artifact initially selected a duplicate GIF/sticker construction anchor; corrected the inverse proof to the unique sticker capability branch, with product source unchanged.
Native intent belongs to desktop selector, reuses common backend options and owns only a queued UI callback; byte fetch precedes schedule modal so selector retains its covered-view suspension/generation guards. Original native date/repeat/silent controls are shared through optional media callback, with text/stash/file-sheet defaults retained. Only accepted queue clears an unchanged captured reply; newer text/reply remains. Formal options capability remains false, and real server operation is not implemented here. Reference document sends, source recents-attempt policy, failed-row retry/durable owned outbox, repeat/TTL/rich/group/encoded media variants/native queue and remaining whole desktop functions/layouts/DPR/Windows remain required. Independent mandatory Python auth/APIs/data/persistence/scheduled dispatch/idempotency/integration then mobile/shared service/device; Wallet last.


### S51 / TASK-73: native in-flight Downloads and local Cancel (verified subset)
Shared QtCore downloads/download_tasks keeps transient exact-owner request IDs and canceled publication tombstones separate from completed filesystem history. Desktop NativeDownloadsPane renders active requests separately, names/search, original pinned Cancel masks and unknown animated busy state; no fabricated byte percentage or LocalDownloadCopy/path. Root adapts actual already-threaded fetch lifetimes, retains original provider/generation/actor/scope/CSP/payload checks, and cancellation clears only that ordinary key and rejects late response before writer/index/onSaved. A new request has a distinct ID; explicit SaveAs remains independent. Old completed actions/selection remain, active records excluded from completed batch selection. Existing byte writers, NewOnly/selected semantics and persistent index unchanged.
Desktop view/assets live app_desktop/downloads and assets/application/downloads;6 exact1x/2x/3x source history_file_cancel/menu/cancel masks plus existing3 empty masks have deterministic importer/provenance, native788/icon-map unchanged. Common task model has no Widgets/Quick/network/filesystem dependency and links existing host-mobile common target. Preview-only fetch hook copies callback under separate mutex and invokes before storage lock, allowing deterministic held responses with scope-released condition variable; formal providers/transport unchanged. Actual native UI tests must prove Cancel/no publication/late-new identity/coalescing/independent SaveAs/existing-output preservation/original bytes/index/callback/stale owner, with every old assertion retained.
This is local cancellation before publication. Current full-body fetch cannot interrupt server I/O, report streaming byte counts, pause/dispatch full native queue or complete in-flight forwarding/selection; these remain required frontend/API and mandatory Python transport integration work, not fulfilled by busy animation. Failed-media upload retry/owned outbox/reference sticker sends/recents and remaining whole desktop functional/layout/DPR/physical Windows remain open. Independent mandatory Python auth/APIs/data/persistence/scheduled dispatch/idempotency/stream-cancel/integration then mobile/shared service/device; Wallet last.

S51 transport requirements (mandatory phase2, not implemented API): authenticated attachment reads need an opaque request ID, authorized attachment/message identity, validated byte ranges or continuation tokens and payload ID/MIME/name/total/checksum metadata. Actual progress events must report received bytes and total when known; never derive percent from elapsed time. Cancellation must identify the authenticated request and distinguish aborted/completed/unknown, with actor/media/CSP permission enforced on the server, bounded concurrency/backpressure and tested connection-loss/retry behavior. Client filesystem destinations remain device-local and must never become server authorization or required server input. Local task IDs currently identify only in-process UI requests, not a shipped RPC schema or idempotency guarantee. Mobile must consume the same lifecycle/service contract through its own Quick projection.

S51 verified subset: five actual Main Qt offscreen1x suites pass (files including new pending download UI, stash, full drawer, selector, dedicated stickers), all on 417deb48f70f5c1c40877c47538af5288db3e4fbdd032b29877a33f3ac65ce8c. Normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. New shared download tasks unit passes in normal and independently built desktop-off QtCore configurations; actual link/include/source/project-reference graph of unit, common downloads and common text contains no Widgets/Quick/desktop dependency.17 pre-existing shared executable hashes retained plus1 explicit historical unavailable-runtime fixture.10 source guards/diff check and pinned9-mask importer verification pass.1770 frozen inputs/1760 prior unchanged/exact22 paths/12 new; full old Main/pane/header/preview/CMake restore by narrow inverse, all original assertions and writers/storage/history/transport/core/QML/prior assets/Wallet/ref/protected preview unchanged. Original3 empty masks/manifest entries retained,6 cancel masks exact source bytes at1x/2x/3x.
Actual native pending window and context/menu mouse events pass: unknown busy animation, name search, close/reopen retains request, ordinary coalescing, Cancel clears only original key, immediate replacement while old body held, late old response cannot publish or consume new request, exactly one original-byte file and callback/index entry, cancellation preserves existing SaveAs file, independent SaveAs cancellation and successful original bytes, pending rows excluded from completed batch selection, stale owner and failed fetch no publication/callback/history with native failure feedback. Pending composition screenshot inspected. Common model test separately proves canceled-publication tombstones, exact owner/ID isolation, noncanonical identity rejection, late duplicate completion safety and replacement request lifetime.
Initial14-file common work used r519 pre-edit; source inspection confirmed missing original cancel masks, refreshed22-file gates at r522 before native/asset extension and preserved original1770 baseline. A pre-runtime fixture used one attachment for two expected history groups; changed second independent SaveAs fixture to the second seeded attachment, preserving original grouped-by-attachment history invariant and all assertions. No production change for that fixture correction. Mobile dependency check initially scanned whole MSBuild project including CMake regeneration inputs, falsely flagging package metadata as dependencies; corrected artifact to actual XML link/include/source/project-reference graph (excluding ZERO_CHECK regeneration), with actual unit success retained and graph proof. XML metadata nodes without Include attribute filtered. No product dependency fix or installed skill change claimed.
The shared model is frontend-thread-owned transient state, not filesystem records or authorization. Desktop view remains Widgets-only, common task model QtCore-only and reusable by mobile. Cancellation blocks local publication before the original writer; existing full-body request may still finish remotely. No invented byte percentages, server abort, pause/full queue, durable task recovery or active forwarding-selection completion. Mandatory authenticated range/progress/cancel/backpressure interfaces and real Python integration are recorded, not implemented or accepted by this UI fixture. Failed-media retry/owned outbox/reference sticker sends/recents and remaining whole desktop functions/layouts/DPR/physical Windows remain open. Independent mandatory Python auth/APIs/data/persistence/scheduling/idempotency/stream-cancel/integration then mobile/shared service/device; Wallet last.


### S52 / TASK-74: whole full-account export settings form (verified subset)
Replaces generic six-checkbox/disabled Export stub with source full-account form: paired account information/profile pictures, contacts/story archive/profile music,6 chat types/4 dependent Only-my controls with public constraints,7 media flags, media visibility including profile music,100 nonlinear1..4000 MiB values/default8 MiB, sessions/other, local output link and HTML/JSON/Both, source Cancel-only footer for no data. Source export.style364x480 inner content and option/suboption/header/about padding, existing NativeCheckBox/NativeRadioButton/native footer/theme controls reused. Export opens a separate normal Qt Window, not Popup or Main client layer, and is reactivated as singleton. The existing single-chat/date form is present; its complete source/ownership/persistence audit and topic handling remain separate work. Real export request/progress/result states remain required.
Portable selection/validation/size mapping is header-only C++ under client/src/exports; desktop Widgets panel under app_desktop/exports and actual UI helper under desktop/tests. Device directory stays local, scoped prefs bind provider/generation/actor/full account scope, async picker validates before and after with QPointer/serial guards. No folder/file generation during preferences. Three UI formats are preserved; source per-output process validation is not used to remove Both from the UI. Legacy account_export returns summary counts, not an archive. Native Export request deliberately reports unavailable and keeps choices; no fake archive/job/progress or production capability is introduced.
Mandatory Python archive interface must authenticate actor and data permissions, accept validated data/full-chat/media/size/format selection, resolve a snapshot and durable request/job identity, stream real stage/item/byte progress, generate escaped HTML/JSON/Both archive bundles and authenticated downloads with cancellation/retry/idempotency/security. Client directories never authorize or become server-required paths. Implement real full data payloads instead of summary counts, with persistence/integration; mobile may share selection/service through its own UI, no desktop QWidget import. Whole desktop functional/layout/DPR/physical Windows, archive/single-chat/topic/date/progress pipeline and independent Python/mobile/device remain open; Wallet last.

S52 verified subset: five actual Main Qt offscreen1x suites pass (files including the new whole full-account Export settings form, stash, full drawer, selector, dedicated stickers), all on 84f3df5808b3599e6c5329ba7e4b152519415be6b87a5aa5c8b03a76e2dd53fe. Normal desktop/mobile and independent desktop-off mobile/Qt-disabled core builds pass. New portable export_options_test passes normally and independently with Qt disabled; actual include/link dependencies contain no Qt or desktop dependencies.18 pre-existing shared executable hashes retained plus1 explicit historical unavailable-runtime fixture.10 source guards and diff check pass.1782 frozen inputs/1777 prior unchanged/exact11 paths/6 new; old Main/root-CMake/Desktop-CMake fully restored by narrow inverse, original assertions and other sources/assets/QML/backend/Wallet/ref/protected preview unchanged.
Actual Advanced Export Data entry mouse opens a separate nonmodal native Window, outside the Main layer, with source default selections,12 data controls/7 media/4 OnlyMy, public-only constraints, private hidden-state preservation, profile-music media visibility,100 nonlinear1..4000MiB values, Files-independent limit, HTML/JSON/Both, owned folder picker Cancel/stale callback rejection, escaped path, retained preferences on Cancel/reopen, zero-selection Cancel-only footer, and unavailable Export feedback with exact intent retention. No account/messages/composer mutation, filesystem output directory/archive creation, count-summary RPC or fake job/progress. Actual top/chat/media/format/empty panel screenshots inspected. Read-only directory audit confirms10 shared modules have no app-desktop/mobile UI includes, packaged assets no generator C++/CMake, mobile actual source/direct links no Widgets, runtime data and skill ledger untracked (README remains eligible source). Pinned scrollBarBg alpha preserved in QSS (HexArgb); source section/about padding uses parent layouts through hide/show, screenshots wait250ms only for native checkbox/radio animations.
First new fixture incorrectly compared the existing normalized directory (trailing slash) with a slash-free expectation. Corrected new fixture comparisons to clean both paths; existing shared normalization and all original assertions unchanged. Original failed log/binary hash retained. No production folder-path defect claimed. Service count-summary endpoint is not an archive. Shared std-only options exclude device destination/Qt/transport; desktop Widgets panel/picker/preferences stay under app_desktop/exports, UI checks under app_desktop/tests.
The existing separate single-chat/date form is present; its full source/ownership/persistence audit and topic handling remain unaccepted. Archive request/verification/progress/result still require implementation. Real Python authenticated export jobs, data snapshot, permissions/media collection, HTML/JSON/bundle outputs, persistence/idempotency/progress/cancel/error handling and integration are mandatory phase2; local output paths must never become service authority or server filesystem paths. Full desktop functional coverage/layouts/DPR/physical Windows, transfers/stream/cancel, failed-media outbox/reference/recents remain open, followed by independent real Python auth/APIs/data/persistence/integration and mobile UI/shared service/device. Wallet last.

### S53 / TASK-75: shared export preference storage (verified subset)
Export preference parsing, strict numeric/model/path validation and transactional QSettings writes move out of desktop Main to common exports/export_preferences (QtCore and existing shared downloads path policy). The portable export_options model remains Qt-free. Native panel/picker and runtime provider/generation/actor/scope/QPointer checks remain desktop-owned. Mobile may reuse the common module through its own UI; no mobile page or service acceptance is implied.
An isolated actual Qt QSettings baseline proves that distinct canonical JSON owners containing a double slash versus a single slash alias as settings paths. New preference keys use the full SHA256 digest of canonical scope+actor JSON, preserving exact local identity without exposing opaque IDs as settings path syntax. No ambiguous old raw-key import or deletion; old values lack independently verifiable ownership. This local namespace is never service authorization. Save validates all input before mutation and restores the prior in-memory value (or absence) on atomic sync failure. Read preserves source defaults and valid zero-selection drafts, with normalized local paths; it creates no export folder/file.
Mandatory real authenticated Python archive job/data/media/progress/persistence/idempotency/cancel and integration remain phase2, followed by mobile/shared service/device. Whole desktop functional/layout/DPR/Windows acceptance and existing separate single-chat/date audit remain open; Wallet last.

S53 verified subset: five actual Main Qt offscreen suites (files including native whole Export settings, stash, full drawer, selector, dedicated stickers) pass on d1c496438e078b0360eaf3455524a10611d3bf16e9e69bcce5b4a2a66901147f. Normal desktop/mobile and independent mobile/core builds0. New common export_preferences_test passes normally and independently in desktop-off QtCore build, actual unit/common exports/downloads/text link/include/source/reference graph excludes Widgets/Quick/desktop.19 prior exact executable hashes retained plus1 explicit historical unavailable-runtime fixture; these retentions are not new executions.10 guards/diff and directory audit pass.1788 frozen/1783 prior unchanged/exact8 files/3 new/full prior Main and both CMake inverses, all original assertions and other source/model/panel/QML/assets/providers/transport/Wallet/ref/protected preview unchanged. Actual panel screenshots inspected.
Shared exports/export_preferences now owns validated device-local option/path codec and QSettings storage; Root owns only native panel/picker and unchanged provider/generation/actor/scope/QPointer guards. Actual prior Qt QSettings baseline proved distinct raw canonical JSON scope names with double/single slashes alias as settings keys. Full SHA256 of exact canonical scope+actor avoids interpreting opaque IDs as settings paths. Stable across repeated calls, actors/scopes remain separate in actual file read/write/reopen. No ambiguous legacy-key import/deletion or service authority. Strict numeric masks/format/size validation, source defaults, zero-selection draft and normalized local path retained.
Actual custom QSettings read/write format proves refused atomic writer reports failure and restores original existing or absent in-memory value plus unchanged original disk bytes and unrelated sentinel. Invalid saves perform no mutation, malformed stored options recover source defaults independently of valid directory; no export folder or archive generated. Custom writer fixture is not real OS permission/remote service acceptance. Initial reverse-proof artifact used a too-short unchanged context; narrowed to unique original provider block, no production code or original assertion changes for that proof correction. No installed skill changes.
Whole desktop functional/layout/DPR/physical Windows and real export/archive/progress/request/result remain open; existing single-chat/date form is present and separate full audit/topic handling remain unaccepted. Independent mandatory real Python auth/APIs/data/persistence/media/jobs/idempotency/progress-cancel/integration then mobile/shared service/SDK/device remain required; Wallet last.

### S54 / TASK-76: shared immutable prepared file content (verified subset)
Immutable prepared file content and its unchanged lifecycle assertions move from app_desktop/prepared_files to common files/prepared_file_content, namespace files and independent QtCore chat_client_files target. Small byte arrays, bounded-block large snapshots, original source independence, shared copy/open reader ownership, last-release cleanup, size/error behavior and all assertions are preserved. The new common prepared_file_content_test replaces the former desktop-named content test; affected desktop archive test now links common content rather than recompiling its implementation.8 desktop consumers update includes/type qualifications. A desktop-only local type alias beside the original ordinary-video worker preserves that worker byte-for-byte while using the same shared content type; no duplicate class or desktop dependency in common headers.
Common content is reusable by a mobile platform picker/document adapter; desktop file selection, folder traversal/archive construction and Widgets/Story/composer policy remain desktop-owned. New temporary snapshots use a neutral telegram-prepared basename in the existing platform temp directory. Existing runtime files or old snapshots are neither moved nor cleaned. Source changes are exactly3 backed-up source/test moves plus mechanical consumers/CMake, with complete positional inverses. No resources/QRC paths, provider/protocol/cache serialization, mobile QML, Wallet or protected preview changes.
This structural sharing does not establish mobile UI/SDK/device or real server acceptance. Whole remaining desktop functional/layout/DPR/physical Windows then independent mandatory real Python auth/APIs/data/persistence/integration and mobile/shared service remain required; Wallet last.

S54 verified subset: five actual Main Qt offscreen suites files/stash/full drawer/selector/dedicated stickers pass on adf15fe9b3bb8f7a136075f0bc12e2faa54fd1ba808fef0af0ee7b25fcd10cd9. Normal desktop/mobile and independent mobile/core builds0. Original moved prepared_file_content_test passes normally and independently desktop-off QtCore, original affected app_desktop_prepared_archive_test passes freshly. Actual common file unit/library link/include/source/project-reference graph has no Widgets/Quick/desktop.20 unaffected exact current executable hashes retained plus1 explicit historical unavailable-runtime fixture (previous19 plus fresh prior export preferences); former content/archive unit were not in that prior retention list and are counted only as fresh evidence. Planned18 was conservative; actual list audit confirms20 unaffected.10 guards/diff and11-module ownership audit pass.1791 frozen/1776 prior unchanged/exact18 paths/3 moves, complete positional inverses for moved source/header/unit,8 consumers and both CMake modules; all original assertions/body bytes outside namespace/include/temp-basename adaptation preserved. Other source/assets/providers/transport/cache/QML/Wallet/ref/protected preview unchanged.
Common files/prepared_file_content (namespace files, chat_client_files QtCore) owns immutable original byte backing,256KiB in-memory threshold/bounded64KiB large copies, source removal independence, shared copies/open reader lifetime/last release and unchanged errors/limits. Desktop folder traversal/archive/picker/story/composer behavior stays desktop and archive unit links common rather than duplicate source. New temporary files use neutral telegram-prepared basename in same platform temp directory; no existing runtime files moved/deleted. A desktop-only local alias before ordinary-video worker preserves its exact e9a2cdf7591bad71f2c34fcf6785e70bf7cc7c2fa94475768bc9292ef03264b0 body while referencing the common type; common public headers contain no desktop dependency or compatibility class.
Initial mechanical move retained a qualified class forward declaration in the desktop header without introducing common declaration, caught by compilation. Stopped only the verified own build wrapper process tree, saved first failure and source snapshot; fixed by directly including common content header/removing obsolete declaration, with complete inverse and no original assertion changes. First inverse artifact normalized new paths differently from original keys on Windows; corrected artifact keys only before accepted build. Original protected worker raw hash audit also caught namespace qualification touching its text; desktop-local alias restored exact bytes before first build. No product defect or installed skill change claimed for artifact corrections.
Original lifecycle assertions prove small/large original bytes after selected source mutation/removal, bounded memory, copied content/open-reader retained backing, last reader removal, too-large/empty/missing/directory rejection and damaged snapshot failure with cleanup. Original ZIP/folder assertions and actual Main send/stash/archive/original-media flows pass on current binary. Initial archive-unit invocation omitted its required output directory; corrected harness to existing validate_desktop_prepared_archive.py without source/assertion changes, retained rejection log, independent Python ZIP/CRC validation passes3 archives/13 entries. This structural sharing is not mobile picker/document-provider integration or SDK/device acceptance. Whole desktop functional/layout/DPR/physical Windows and independent mandatory real Python auth/APIs/data/persistence/integration then mobile/shared service/device remain open, Wallet last.

### S55 / TASK-77: Bio and Saved Music privacy controls (verified subset)
Pinned Privacy source unconditionally registers About/Bio and Saved Music controllers; both were absent from parent entries, editor whitelist and Settings search. Desktop profile_privacy_rules holds source English title/question/exception captions/picker title/explanation/search terms, distinct from shared data or server/mobile policy. New forms reuse existing native radio/exception/scoped preview-draft machinery. Parent rows follow source relative phone/last seen/photo/forwards/calls/birthday/bio/music/groups order; source voice/messages/gifts and remaining Privacy sections remain separately required. Per-kind optional picker title leaves existing callers unchanged; search locates the row without modifying it.
Actual UI validation must cover source texts and three choices, dependent exception rows/owned picker, picker Save versus parent Cancel, parent Save/reopen/independent kind/scope, stale owner/unsupported provider, closed-covered actions and message/composer preservation. Actual Qt negative fixture confirmed that a covered rule form's retained Save could persist state and close its exception picker. Save is now limited to the visible/enabled active dialog after original context checks; picker updates to the covered parent's draft remain allowed. Dedicated existing security route and full drawer include the new helper; other test assertions/deadlines remain intact.
Preview QSettings store is isolated fixture state, not server privacy or official default values. Mandatory Python profile privacy read/update must authenticate actor, validate kind/option/exception identities and group membership, resolve revisions/concurrent edits, persist changes/events and actually filter profile bio/music reads according to effective rules; clients do not authorize by supplied actor/scope. Official provider adapter maps Bio to About and SavedMusic appropriately. Whole Privacy/desktop functional/layout/DPR/physical Windows, then real Python data/persistence/enforcement/integration and mobile UI/shared service/device remain open, Wallet last.

S55 verified subset: dedicated actual security/profile and original five Main Qt offscreen suites (files, stash, full drawer, selector, dedicated stickers) all0 same b06a94efbbf06d6cc4df34a7a49bf8853203e7364ca4c98b0c35662e8c7950ba. Normal desktop/mobile and independent mobile/core builds0,22 unaffected exact prior shared executable hashes retained plus1 explicit historical unavailable-runtime fixture; retained units are not fresh executions.10 guards/diff/11-module ownership audit0.1791 frozen/1787 prior unchanged/exact7 paths/3 new/full Main and Desktop-CMake inverse/all original assertions/deadlines preserved; other sources/common modules/panel/assets/providers/transport/cache/QML/Wallet/ref/protected preview/ordinary-video worker unchanged.
Source-specific Bio/About and Saved Music native parent/editor/search routes now expose exact source question, explanation, exception row and distinct picker titles,3 radio options and dependent exception visibility. Actual parent/radio Space/mouse/picker/search/person selection, picker Save versus parent Cancel, exception list exclusion, Save/reopen/independent kinds/scopes, stale editor/picker, Cancel/Escape/covered retained actions, unsupported formal provider and no actor/message/composer mutation pass. Real Settings search locates/highlights only, Back retains query. Both new forms and four current screenshots inspected; whole footer/layout/font/DPR/physical Windows visual acceptance remains open. Desktop presentation descriptors stay desktop, never shared server/mobile permission policy.
Actual baseline focused Qt fixture 0bc088fbd0f5509ef6eeeb6aa1f2eea6455e5a3803a6a354d774003f4032fbe3 failed because a covered rule form retained an actionable Save, persisted local preview settings and closed its exception picker. Added only visible/enabled/current active-dialog checks after existing context/preview validation in shared rule Save; normal owned picker still updates covered-parent draft without committing it. Same original assertions/deadlines plus new negative regression pass after fix; original security and other privacy rules continue to pass. Failure log/inputs/binary SHA retained; no guessed hidden-page bug claim beyond observed covered action and verified final Cancel/Escape guards. Initial quality-plan Scope Boundary wording lacked literal file scope check; clarified scope/rejection rule via CLI and resumed tail without duplicating task. No installed skill change.
Loaded-peer picker/isolated preview values are not real remote privacy directory, official defaults or production privacy enforcement. Python actor-authorized read/update/typed kinds/options/exception identities/membership/revision-conflict/persistence/events and actual bio-music visibility filtering remain mandatory phase2, then mobile/shared service/device. Voice/messages/gifts and full Privacy/archive/bots-payment/inactivity sections plus whole remaining desktop functions/layout/DPR/Windows remain open, Wallet last.

### S56 / TASK-79: Voice messages privacy (verified subset)
Pinned controller and source radio-lock helper confirm Voice messages parent/form/search, non-Premium Everyone and locked restricted choices, actionable Premium toast and subscription section. Existing packaged info_rights_lock is the exact source mask. Desktop-only presentation and opt-in native radio lock reuse existing editor/picker/Premium paths; optional Qt helpers/core/mobile/service remain unchanged. Account-feature cache is actor/provider/generation bound; actual current feature changes update the open form and Premium loss closes its owned editor/picker without persisting. Unknown subscription remains restricted; formal unsupported privacy Save remains disabled.
These are local preview UI semantics, not official current rules or server enforcement. Mandatory Python voice privacy read/update requires authenticated actor, typed options and exception identities/membership, revision/concurrency handling, persistence/events and actual admission enforcement for incoming voice and video messages. Account subscription changes must arrive via authoritative account events. Mobile implements its own platform UI against the shared contract. Whole Privacy/desktop functional/layout/DPR/physical Windows and independent mandatory Python/mobile phases remain open, Wallet last.

S56 verified subset: dedicated actual security/profile and original five Qt Main suites files/stash/full drawer/selector/stickers all0 on 285a3a4d7274f888ac5db1256d90d7458efca8cb19ccb9374fc3e432ac7557d3. Normal desktop/mobile and independent mobile/core builds0;10 source guards/diff and11-module directory ownership audit pass.1795 frozen/1787 prior unchanged/exact8 existing paths/no new, full narrow source inverse restores original Main/widgets/descriptor/helper bodies and every old assertion.22 exact unchanged prior unit executable hashes retained plus1 explicitly historical unavailable-runtime fixture, not fresh unit runs. Other core/provider/transport/assets/CMake/QML/Wallet/reference/protected preview/ordinary-video worker unchanged.
Voice messages parent, specific form question/explanation and exception caption case, native locked restriction mouse-Space behavior, linked Premium toast and Subscribe routes/Back, normal choices/Save/reopen/Cancel, cache Premium upgrade and loss including covered owned picker, stale owner/search locate-not-toggle/unsupported/no account-message-composer mutation pass. Two final actual screenshots inspected. Source lock uses already-packaged info/info_rights_lock; other radios opt out and preserve old painting/check behavior. Existing owner-bound account feature cache supplies eligibility; test changes this cache explicitly, not real subscription/server state. Authoritative account feature events and Python entitlement checks/read-update/revision/persistence/effective incoming voice-video admission still mandatory. Full directory and whole Privacy/page visual/footer/offer icon/Premium parent badge/DPR/physical Windows acceptance remain open.
Initial six functional Qt suites passed on aa5b0299706cae1ff05abf1c7cca95481f0ddcfd2c937054fcbac6d0e5375b03. Screenshot review found newly added toast link inherited unreadable default blue; only its HTML now uses existing native toastLinkFg/no underline, and all six suites pass again on final binary. First functional logs/inputs/SHA/screenshots retained. Final media harness initially reused old dynamically-composed output name and refused mkdir before running GUI; fixed only artifact directory suffix and resumed remaining suites, keeping product/assertions unchanged. Initial source edit guard also refused an ambiguous wrapper restoration match before replacement; narrowed to the one helper block and retained full inverse. No installed skill changes. Whole remaining desktop functions then layouts/DPR/physical Windows, independent mandatory real Python service then per-platform mobile UI/shared service/device remain open, Wallet last.

### S57 / TASK-80: Account inactivity settings (verified subset)
Portable privacy/account_inactivity defines source account-days choices30/90/180/365/548/720 and nearest-preloaded/tie behavior with typed actor/provider-scope/revision/current-days snapshot/result. Backend opt-in read/update defaults unsupported and capability false for formal providers; existing providers do not silently claim persistence. Preview provider owns explicit365-day fixture and atomic actor/scope/revision/choice validation, never actual deletion. Desktop-only pane and existing native sheet/footer, parent Delete my account / If away for... and search consume this shared contract; mobile can supply its own UI without Qt dependency in this model. Account days remain separate from message seconds and session-termination choices.
Mandatory Python phase implements authenticated read/update, server-derived actor/scope and allowed periods, optimistic revision/error semantics, persistence/events, durable last-active timestamps, retention processing and races against new activity/account updates. Actual account/group/message/contact deletion policy must match the displayed warning and be separately integrated/verified; no client timer or preview field counts as enforcement. Source manual immediate-delete action is conditional on test mode plus cloud password and is not exposed for unknown capabilities. Native/whole-page visual/DPR/physical Windows, other Privacy/desktop functional gaps and independent mandatory Python service then per-platform mobile/shared service/device remain open, Wallet last.

S57 verified subset:6 actual current Main Qt offscreen security/profile/inactivity, files, stash, full drawer, selector and stickers suites all0 on 8b15d045c8be362f550a7d76d2cce108f819661de5773005ac3f7673b407b5ea. Normal desktop/mobile/new portable unit and22 prior unit targets rebuild0; public Backend interface change prompted fresh shared classification:18 current unit executions0 (16 changed prior plus new inactivity and explicit message-options),6 exact unchanged executables retained,1 historical unavailable-runtime fixture explicit. Independent mobile/core builds0, new inactivity and old send-options unit execute in actual Qt-disabled build0; recursive active unit/core project source/include/link/reference graph contains no Qt or desktop/mobile UI dependencies.10 guards/diff/12-module ownership and CI YAML portable job checks pass. Hosted CI not run.1796 baseline/1787 unchanged/exact15 paths/6 new/full old-source/CMake/workflow inverse/all original assertions preserved; protected preview/QML/ordinary-video and assets/Wallet/reference/server remain unchanged.
Actual source six periods and month labels/order, loaded choice, mouse/Space, Save/canonical revision/parent summary/reopen, draft Cancel/retained closed and covered Save, actor/scope/invalid/revision atomic refusal with no foreign snapshot disclosure, concurrent update conflict preserves choice and fresh-revision retry, service failure preserves choice and retry, old generation/provider rejection, distinct provider state, search locate-not-toggle/Back query and unavailable no selection/disabled Save all pass. Three actual screenshots inspected; disabled footer ink and full page typography/geometry/theme-DPR/physical Windows still need global visual acceptance. No actual account/message/group/contact deletion or real service retention performed.
Portable provider contract is usable by non-Qt clients; production methods remain default unsupported with false capability and no wire implementation. Fixture365-day initial value is not an official default. Python authenticated policy persistence/last-active clocks/retention processing/transaction races/events and actual deletion semantics remain mandatory. Scope/inverse artifact initially compared forward-slash workflow path against normalized Windows keys; fixed artifact canonicalization only. CI run-step replacement guard refused duplicate block before replacement; narrowed to linux-cpp. No old assertion or installed skill changes.
User has now approved architecture-first priority: finish this already-started change, then establish module/contract/lifecycle/build boundaries and verify a real auth-chat-persistence-restart-sync chain before adding more UI pages. Existing C++ core, ChatStore and Python auth/chat/SQLite/optional PostgreSQL code are to be verified and reused, not assumed absent or rewritten wholesale. Whole desktop and mobile UI plus independent real Python service remain required; Wallet last.
