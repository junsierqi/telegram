# Client Architecture

## Role

The client is a cross-platform desktop application written in `C++20`. It owns:

- UI rendering
- local session state
- network communication with the control-plane server
- local cache
- notifications
- file upload and download coordination
- future remote-control viewer and host capabilities

The remote-control direction is first-party. The desktop client is expected to grow its own host and viewer runtime instead of shelling out to an external tool.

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

- `Qt 6` for multi-platform UI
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

The current runnable desktop UI lives in the Qt Widgets `app_desktop` target. The earlier auth/chat/contacts controller paths above describe an intended decomposition and are not existing implementation modules. `DesktopChatStore` is the GUI-facing cache/state boundary for conversation sync, local search, read markers, message actions, attachments and selected-conversation rendering. The `app_desktop` shell owns the current Telegram Desktop reference surfaces, including the three-pane chat layout, side menu, settings dialogs, `BubbleListView` message timeline, composer controls and the right details panel variants for channel, one-to-one contact and group info states.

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
