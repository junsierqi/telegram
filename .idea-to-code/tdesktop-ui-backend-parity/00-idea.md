# Idea

- Title: Telegram Desktop UI and backend parity improvement
- Slug: tdesktop-ui-backend-parity
- Created At (UTC): 2026-11-14T08:44:20+00:00

## Original Idea

User requests audit and improvement against D:/code/tdesktop official source: faithful UI and interactions, project-owned backend now, separate future official Telegram backend compatibility. Prior completed narrow session: desktop-offline-review. Preserve existing uncommitted fixes.

## Requirements































































































































































































































































































































- Target outcome: Faithful Telegram Desktop UI and real interactions with a project-owned backend and future isolated Telegram connector.
- Primary user: Desktop users; Windows reference baseline first.
- Main flow: Reference source to confirmed behavior gap, bounded implementation, runtime evidence.
- Success criteria: Real workflows and native tests pass; unimplemented or visually different surfaces remain explicit.
- Non-goals: Pretend Telegram connectivity; implementing external SMS/QR without provider support; modifying official source repository.
- Constraints: Preserve prior uncommitted offline fixes. No commit, push or deployment. Use serialized Debug build-codex-verify builds.
- Unknowns: Full exact UI coverage and official connector require continued work beyond confirmed gaps.
## Intake Gate

- Understanding: Audit official D:/code/tdesktop and repair our client UI, interaction and backend boundaries.
- Assumptions: User explicitly authorizes reversible improvements. Official connector is a future backend; custom protocol remains supported now.
- Acceptance Criteria: Confirmed defects repaired and verified against actual source; no falsely claimed visual or protocol parity.
- Need Confirmation: no
- Confirmation Reason: Scope and direction explicitly authorized; routine local implementation choices remain agent-owned.

## Controlled Exploration

- Exploration Needed: yes
- Exploration Mode: option-comparison
- Trigger: User explicitly corrects scope to complete feasible native UI details and makes backend verification nonblocking. Independent source/image inspection confirms modal2x leaks, font mismatch, approximation assets and incomplete frontend states.
- Constraints:
  - Reference D:/code/tdesktop stays read-only; preserve project-owned backend, prior four checkpoints, credentials isolation and real operation safety.
- Planned Scope:
  - Required Now: MB-5 TASK-5 REQ-5 all34 supplied visual states and current reachable desktop frontend controls; native assets/fonts, shell/composer/timeline, client overlay dialogs, info/contact/settings/auth visual flows, responsive behavior and persistent isolated preview.
  - Deferred: Actual backend-dependent validation, official Telegram/SMS/QR credentials, payment/media provider integrations and physical device matrix. Their frontend states remain in scope where source/current navigation exists.
  - What READY Will Cover: Root main/layout/styles/integration/tests/docs; ui_review new native asset module/resources; compat_review new desktop-only preview backend; ui_components new modal/composer components. Each owns disjoint files under oneTASK.
- Options Considered:
  - Option A: Reuse current typed backend interface with isolated desktop PreviewBackend plus shared native widgets/assets.
    - Hypothesis: Actual frontend controllers can exercise realistic state transitions without server dependency or production fake success.
    - Fit to user goal: Complete observable UI now and retain backend adapter boundary.
    - Cost: Typed preview methods and small shared widgets; one source integration path.
    - Risk: Mock state must remain explicitly isolated and never prove real provider behavior.
    - Verification path: Native compiled UI, preview interaction smoke and34state screenshots, source component trace.
    - Rejection condition: Preview leaks into production or requires canonical server protocol changes.
  - Option B: Add scattered fixture branches and resize captured images to resemble native screenshots.
    - Hypothesis: Lower initial change count but many duplicated states and invalid comparisons.
    - Fit to user goal: Insufficient interaction/state fidelity and weak backend replacement path.
    - Cost: Repeated hidden state in main.cpp.
    - Risk: Fake production success and wrong physical/logical units.
    - Verification path: Trace and screenshot/source audit.
    - Rejection condition: Already confirmed inaccurate geometry and unreachable forms.
- Role Sweep Findings:
  - Product: User sees unfinished frontend, not just backend gaps; all reference/current visible controls require concrete UI behavior.
  - Engineering: SourceFontsOpenSans pinnedlib_ui, native pattern/4colorSoftLight and shared typed adapter exist; disjoint modules reduce main.cpp duplication.
  - UX: Current oversized native windows, wrong composer order and horizontal info hero cannot match reference; use real client overlays and native densities.
  - Skeptic: No claim of official authorization, real voice/payment, or whole-image pixel equality with different mock data.
- Synthesis:
  - Accepted problems: All34 state inventory, actual modal2x unit leaks, incorrect font/icons/wallpaper, composer and direct-chat rendering, profile/info hierarchy, source responsive behavior and missing persistent local preview.
  - Deferred / unverified: Real backend/provider operations only per explicit user instruction; native display/DPI/mobile external matrix.
  - Rejected findings: Replacing custom protocol or importing entire official MTProto application is unnecessary for frontend parity.
- Decision:
  - Chosen option: Option A with project-native Qt Widgets, source-derived tokens/assets and explicit preview adapter.
  - Decision reason: One actual frontend/controller path supports local UI verification now while preserving production backend behavior.
  - Decision adequacy:
  - Alternatives checked: Full upstream application fork, scattered mocks, postcapture resampling and typed preview/component reuse.
  - Why selected path is better under current constraints: Existing canonical models and controls can be retained; focused shared widgets remove repeated visual/lifecycle defects.
  - Not-proven-optimal boundary: Backend integrations are not validated; screenshot data/images can differ, so acceptance uses source/component/state evidence without a fabricated UI completion percentage.

## Master Backlog

| ID | Candidate | Outcome | Requirement |
|---|---|---|---|
| MB-1 | Real desktop interaction parity | Investigate and repair confirmed login, groups, contacts and media bugs | REQ-1 |
| MB-2 | Backend domain and account isolation | Investigate connector seam, cache identity, typed models and credential state | Future requirement after MB-1 |
| MB-3 | Honest visual reference acceptance | Investigate intro geometry, strict comparison and uncovered reference states | REQ-3 |
| MB-4 | Correct main-window reference coordinates and responsiveness | Investigate physical reference scale, panel geometry, glyph icons and outgoing palette | REQ-4 |
| MB-5 | Complete feasible native desktop frontend | All34 referenced states, current reachable UI components, native assets/widgets and isolated interactive preview; backend verification nonblocking | REQ-5 |

## Task Classification

- File changes: yes
- Semantic impact: yes
- Tracking required: yes
- Reason: Confirmed cross-surface interaction defects require source and runtime evidence.

## Acceptance Matrix

| ID | User Goal Fit | Acceptance Examples | Counterexamples | Non-Goal Boundaries | Expected Path | Negative/Invalid Inputs | Boundary Cases | State/Persistence | Rollback/Cancellation | Error Reporting | Observability | Real Product Path | Validation Type |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| REQ-1 | MB-1 actual UI flows | Account form consumes visible inputs; group member selection; page append | Fake QR, repeated first page, response A paints B | Custom backend has no official QR/phone/channel implementation | Capability-aware auth; group members; media cursor | Empty name/member, failed request | Closed contacts and switched peers | No unsupported fake mutation | Closing dialog ignores response | Actionable failure and retry | UI workflow smoke and logs | Native desktop UI against local test server | real-product-path |



| REQ-2 | MB-2 backend replacement without account mixing | Scoped cache; typed backend API; explicit peer/snapshot/removal metadata | Account B inherits A; user title changes peer actions; old replies mutate new account | No installed official connector or reuse of custom version as official pts | Factory -> backend API -> canonical models; cache owner checked | Wrong owner, unsupported provider and legacy unscoped cache | Renamed peers, removed membership, stale session callbacks | Account/backend ownership and secret-free settings | Account switch resets scoped state | Unsupported mode/owner mismatch explicit | Native store and backend contract tests | Real custom backend plus compiled store/UI | real-product-path |

| REQ-3 | MB-3 honest 1:1 acceptance | Missing strict inputs fail; float metrics; trusted baseline preserved; normalized welcome matches source dimensions | PASS for zero comparisons; widening tolerances; arbitrary resize | No full UI claim from legacy drift gates | Explicit frame crop/DPR and source geometry | Missing/corrupt files, bad dimensions and partial baseline inputs | PNG/JPEG; decoder fallback; no optional libraries | Tracked map and capture provenance; no baseline overwrite during capture | Failed update preserves all trusted images | FAIL or UNVERIFIED with counts | JSON audit and native screenshots | Compiled intro plus actual original captures | real-product-path |

| REQ-4 | MB-4 valid logical main reference and readable classic light UI | PNG2x client crops and real native logical viewport; glyph icons render; light messages/meta readable | Physical screenshots compared to logical grabs, opaque label slabs, blue/light metadata mismatch | JPEG175percent family and clipped modal overlay fidelity unverified; no full UI claim | Map-driven native capture preparation then original comparison | Missing/invalid map viewport, stale data, unverified alignment | Odd client edges explicitly trimmed at most1px | User splitter choices separate from default dimensions; fixture map only used in gui_smoke | No effect on actual auth/backend; no trusted baseline update | Fail capture mismatched viewport and unverified coordinates | Current screenshots and layout contract test | Rebuilt native widgets plus actual original PNGs | real-product-path |

| REQ-5 | Complete feasible referenced desktop UI now | All34 state trace, native OpenSans/assets, client sheets and navigation, composer/info/settings/contact/channel frontend states, persistent preview | 2x unit leaks, giant OS dialogs, fake production auth, screenshot resampling, dead visible controls | Real backend/provider verification explicitly deferred; no fake success outside preview | Typed localpreview plus actualQt controllers and sourcegeometry | Invalidforms, empty/error/loading/unavailable states | 380/744/1144logical widths; PNG2x and measuredJPEG7/4 families | Preview settings/cache isolated; actual production credential boundary preserved | Escape/outside/back/cancel and nestedmodal focus restore | Inline validation/explicit unavailable feedback |34screenshots/UItrace/assetmanifest and native frontend smoke | Compiled project UI with isolated local mockdata | real-product-path |

## UI Design Brief

- Profile: design-to-code owns UI source analysis, trace, assets and visual/interaction verification using the existing idea-to-code foundation.
- Product: Qt Widgets desktop with project backend now and future isolated official connector.
- Source:34 local original screenshots, tdesktop690d9209ee source, pinnedlib_ui2485c73fa0d5bd387a218461467d048ba7203f6a styles/fonts/gradient.
- Interactivity: All current visible frontend controls navigate, mutate isolated preview state or expose explicit unavailable feedback; production unsupported endpoints remain honest.
- Target surfaces: Native desktop client content at source logical viewport; 380narrow,744standard,1144wide plus supplied screenshot variants; light/dark mode.
- Acceptance: Source-derived layout/typography/icons/overlays and observable interactions; backend-dependent validation skipped by user authorization, not counted as backend acceptance.
## Design















































- C-1/I-1/S-1: official intro_start/intro_phone/intro_qr navigation maps to current show_login_dialog. Default custom backend uses actual account form; fixture-only QR/phone visuals remain restricted to gui_smoke.
- I-2: New Group Next reveals a real member selection step; title required; channel description never becomes IDs. True broadcast-channel contract is unsupported and disabled, not mapped to group silently.
- I-3/S-2: Media next row stores exact next_offset, subsequent pages append/deduplicate and remove old continuation. Context/client/category generations reject stale responses.
- I-4/S-3: Contacts uses guarded dialog/list/status lifetimes and client identity; Close never issues refresh.
- Runtime verification uses existing local server and new UI workflow smoke; screenshot-only tests do not count as interaction evidence.
- Evidence-backed workflow observation: prior skill display/plan syntax caused unnecessary retries; use approved types and exact CLI-rendered brief, without changing installed skill.

- MB-2: Move canonical DTOs into backend/backend_models.h; keep transport aliases for compatibility. Add ChatBackend typed interface/capabilities and factory; custom TCP implements it, desktop stores the interface. No Telegram connector is fabricated; adapter owns future auth/update recovery and ID mapping.
- Cache scope is a canonical provider/endpoint/account identity, hashed for filename and stored as an ownership marker. Reject unscoped/wrong-owner caches; preserve legacy files untouched and re-sync. Changing users clears messages/cursors. Stale auth/push/result callbacks cannot enter another active client.
- Remember endpoint/account metadata only. Remove legacy plaintext auth/password and require re-entry after restart until protected session restoration exists; in-memory reconnect still works.
- Explicit peer_kind metadata flows from custom server descriptor to typed models/cache and UI. Custom groups are identified by roles/membership, never titles. Screenshot fixtures set kinds explicitly. Official peer IDs stay opaque strings and are namespaced by provider/account.
- Sync responses distinguish full snapshot and delta and include removed cursor conversations; authoritative state replaces/reconciles caches. Provider-specific recovery tokens remain adapter-owned, not Telegram pts aliases.

- MB-3 C-2/I-5/S-4: Intro uses official mask artwork (preserve supplied license/notice),208-logical-pixel cover,300x42 action and22/15 title/copy. The original welcome1408x1098 includes2px side/bottom frame and48px top chrome; declared content crop1404x1048 at DPR2 becomes702x524. A mapping may normalize only with declared crop/DPR, never silently resize to force a match.
- Visual tools retain dependency-free PNG fallback; optional Pillow/numpy accelerates exact RGBA decode/diff and enables JPEG/declared scaling where available. Float average and legacy summed-RGBA maximum remain explicit, not silently redefined as a channel metric.
- Strict mode fails on missing map/images/invalid data and incomplete comparisons. Report-only mode says UNVERIFIED/SKIP, never PASS for no work. Tight parity mode is separate from legacy broad map tolerances. Reports inventory all supplied originals, including uncovered reference05/26-34.
- Trusted baseline updates preflight/decode all sources, stage replacements and restore prior targets on failure. Normal GUI capture only writes current images/provenance, never promotes a baseline.
- Track a reproducible map in docs/architecture and capture binary/source/DPR/viewport metadata. Quantitative original-pixel differences remain visible even after intro improvement; full remaining UI restoration is not accepted by this TASK.

- MB-4 C-3/I-6/S-5: Original PNG01-25 client starts y48 at measured2x UI layout; explicit even-aligned crop normalizes by0.5. At most1px content alignment trim is recorded, not hidden. Main window19 is744x480 logical, reference12 is1144x730 and drawer274x730. User splitter widths are fixture metadata, not global defaults.
- Capture accepts an explicit reference-map path only in gui_smoke and prepares real widget viewport/details/splitter sizes before grabbing. No postcapture image resize or baseline promotion. Missing/invalid declared viewport fails; clipped popup surface contracts remain unverified rather than false quantitative evidence. JPEG26-34 scale remains separately unverified.
- Replace unsupported Unicode header controls with scalable painted line icons and explicit accessible names. QLabel backgrounds become transparent unless a component explicitly supplies a fill.
- Light outgoing bubbles use classic green/black/read-green colors; dark colors remain separate. Pass top/bottom, metadata and accent colors through DesktopBubblePalette rather than derive a blue gradient or hardcode white metadata.
- Correct historical full-map report interpretation: percentages from invalid crop/scale are coordinate diagnostics, not measured product fidelity. New report distinguishes comparable windows from unverified clipped modals and uncovered JPEGs.

### MB-5 Frontend design and ownership

- C-100 shell/sidebar/header: native54topbar,62dialogrows, source menu icons and hitareas, empty/selected/offline states; narrow back-navigation and user-resized splitters.
- C-101 timeline: private/service/channel versus group avatar/sender rules, native text bubble widths and inline footers/date/unread/reply/forward/pin/media states; true viewport geometry preserved.
- C-102 composer: ComposerField36minimum/224maximum,46action row, attach-left/field/emoji/voice-or-send-right, Enter/ShiftEnter/edit/reply/cancel and local preview states.
- C-103 information: centered80photo at24, name113/status134,52high responsive action buttons, typed peer-specific sections, members/media/contact controls and drill-in navigation.
- C-104 sheets: DesktopModalHost clientdim/nestedstack/focus/close/back; native364/392widths, profile392x401, group364x153, channel364x225, contacts364x460 and source proxy geometry.
- C-105 settings/login: native hub and current pages/forms,General/proxy/SOCKS fields, native login/QR/phone/code/password visual states with no fabricated production authorization.
- C-106 resources: pinnedOpenSans4faces, officialPNGmask icons1/2/3DPR, exact light pattern/4colorgradient composition and theme-aware dark handling; sources/licenses/assetmanifest retained.
- C-107 preview: Desktop-only PreviewBackend implements current typed API locally, separatefromproductionfactory; persistent --ui-preview with explicit title, in-memory conversations/contacts/settings and isolatedauth/cache.
- C-108 commoncontrols: native menus, inputs, switches, checkbox/radio, dividers, hover/focus/pressed/disabled, avatarpicker/contacteditor/channelsteps and accessible icon actions.
- Execution ownership: /root owns main.cpp/CMake/design_tokens/bubble view/QML shared tokens/scripts/docs/launcher; /root/ui_review owns only desktop_assets.h/.cpp and assets/native/; /root/compat_review owns only preview_backend.h/.cpp; /root/ui_components owns only desktop_widgets.h/.cpp. No overlapping writers, no parallel shared build directory mutation.
- Production safety: preview selection is args-only and explicit, normal factory and server/protocol untouched. Unknown previews return typed unavailable errors; UI mock success never crosses into real account state.
- Modal safety: do not disable hidden controller buttons via centralwidget ancestry; overlay intercepts pointer and ShortcutOverride and traps focus. QtQPointer/current-client guards remain valid for close/cancel callbacks.
- Frontend validation: all34 source states get native captures/geometry and manual source comparison. UI mock-only/backend-dependent results are labeled; whole-image deltas with different data are diagnostics rather than invented fidelity percentages.

### UI Trace

| ID | Type | Source Evidence | Expected UI / Behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-100 | component | refs08-20,25-28;window/dialogs styles | shell/sidebar/header/native density and responsive columns | client/src/app_desktop/main.cpp | native UI/source/capture | planned |
| C-101 | component | refs16-20,26-28;chat.style | native peer-specific timeline, bubble/time/date/pin/media states | client/src/app_desktop/bubble_list_view.h/.cpp | native UI/source/capture | planned |
| C-102 | component | refs19/20/26-28;chat_helpers.style1235/1241/1477 | 46action row and36-224multiline composer | client/src/app_desktop/desktop_widgets.h/.cpp + main.cpp | native UI/source/capture | planned |
| C-103 | component | refs09-12,17,29,31-34;info.style401-447 | centered cover, source actions/rows and drill-ins | client/src/app_desktop/main.cpp | native UI/source/capture | planned |
| C-104 | component | refs04-07,13,21-24,30 | client-internal dim/stack/focus and source popup geometry | client/src/app_desktop/desktop_widgets.h/.cpp + main.cpp | native UI/source/capture | planned |
| C-105 | component | refs01-07,13;intro/settings sources | native login/settings/proxy forms and navigation | client/src/app_desktop/main.cpp | native UI/source/capture | planned |
| C-106 | component | pinnedlib_ui fonts/image_prepare;localofficialPNG/SVG | licensed exact font/icon/pattern assets and DPR | client/src/app_desktop/desktop_assets.h/.cpp + assets/native | native UI/source/capture | planned |
| C-107 | component | ChatBackend/canonicalmodels/currentfrontendhandlers | isolated persistent frontend preview without server | client/src/app_desktop/preview_backend.h/.cpp + main.cpp | native UI/source/capture | planned |
| C-108 | component | native popup/menu/input styles and currentcontrols | consistent readable stateful common controls | client/src/app_desktop/main.cpp/design_tokens.h | native UI/source/capture | planned |
| I-100 | interaction | menu MyProfile,Wallet,NewGroup,NewChannel,Contacts,Calls,SavedMessages,Settings,NightMode,Accounts,EmojiStatus | every entry opens native UI, changes state or explicit backendunavailable | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-101 | interaction | header Search,Call,Info,More,Back | search/focus, callvisual, info/menus and narrowbacknavigation | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-102 | interaction | composer Attach,Emoji,Send,Voice,SendAs,TTL | editable controls, nativepopupstates, previewmutation or unavailablefeedback | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-103 | interaction | message Reply,Forward,Edit,Delete,React,Pin,Copy,Select,Save | context and inline state transitions with cancel/validation | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-104 | interaction | modal Close,Escape,outsideclick,Tab,Back,defaultbutton | focus bounded toactive sheet and previous stack restored | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-105 | interaction | contacts search/sort/add/edit/share/delete/doubleclick | frontend forms and navigation with previewstate | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-106 | interaction | group name/photo/memberselect/Next/Create/Cancel | native2step group flow and localmockcreate | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-107 | interaction | channel name/description/type/public/private/link/invite/Back | all frontendsteps and explicit realproviderboundary | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-108 | interaction | profile edit/photo/phone/username/QR/stories | native frontendforms/cancel and localstate or unavailablefeedback | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-109 | interaction | info Message,Mute,Manage,Leave,Gift,Report,Contact,Members,Media | typedpeer-specific rows and drill-ins | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-110 | interaction | settings hub/subpages/back/toggle/language/theme/privacy/devices | existing settings use native rows and localpreviewstate | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-111 | interaction | proxy mode/type/host/port/secret/save/delete/cancel | native forms, validation and localpreviewpreferences | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-112 | interaction | welcome/QR/phone/code/password/back/next/retry | authvisual state machine; realauthorization unverified | main.cpp + shared widgets/preview | native interaction smoke | planned |
| I-113 | interaction | preview launch/restart/account-switch and error/loading/empty states | explicit previewisolation and reachability without server | main.cpp + shared widgets/preview | native interaction smoke | planned |
| S-100 | state | reference-01 local original | login-welcome source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-101 | state | reference-02 local original | login-qr source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-102 | state | reference-03 local original | login-phone source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-103 | state | reference-04 local original | settings-general-cropped source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-104 | state | reference-05 local original | settings-general-full source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-105 | state | reference-06 local original | proxy-list source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-106 | state | reference-07 local original | proxy-edit source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-107 | state | reference-08 local original | main-empty-chat-list source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-108 | state | reference-09 local original | info-channel source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-109 | state | reference-10 local original | info-user source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-110 | state | reference-11 local original | info-group source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-111 | state | reference-12 local original | side-menu-overlay source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-112 | state | reference-13 local original | settings-modal source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-113 | state | reference-14 local original | side-menu-empty-scrolled source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-114 | state | reference-15 local original | side-menu-empty-full source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-115 | state | reference-16 local original | service-chat source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-116 | state | reference-17 local original | service-chat-info source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-117 | state | reference-18 local original | channel-pinned-unread source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-118 | state | reference-19 local original | main-window source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-119 | state | reference-20 local original | group-autodelete-empty source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-120 | state | reference-21 local original | profile-modal source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-121 | state | reference-22 local original | new-group-dialog source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-122 | state | reference-23 local original | new-channel-dialog source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-123 | state | reference-24 local original | contacts-dialog source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-124 | state | reference-25 local original | logined-no-network source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-125 | state | reference-26 local original | chat-user-wide source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-126 | state | reference-27 local original | chat-user-mid source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-127 | state | reference-28 local original | chat-user-narrow source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-128 | state | reference-29 local original | info-user-add-contact source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-129 | state | reference-30 local original | add-contact-dialog source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-130 | state | reference-31 local original | shared-links source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-131 | state | reference-32 local original | info-channel-current source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-132 | state | reference-33 local original | info-user-current source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-133 | state | reference-34 local original | info-group-current source layout and visible controls | native frontend/capture map | actual PNG capture + component/source comparison | planned |
| S-200 | state | required frontend resilience | loading/empty/error/success/validation/unavailable in contacts/forms/settings | main.cpp + preview | native state smoke | planned |
| R-100 | responsive | refs26-28 and native minimum column widths260/380/292 | narrow single/two-pane and desktop/wide; currentdata and primaryactions remain reachable | main.cpp | native resize/capture | planned |
| A-100 | accessibility | native controls/projectQt behavior | icon labels, visible focus, Tab/Enter/Escape, dialog focus return | shared widgets/main | native keyboard smoke | planned |
## Implementation Plan










































































































































































Gate Status: READY

### TASK-1: Repair confirmed desktop workflow gaps

Status: completed

Files:
- client/src/app_desktop/main.cpp
- docs/architecture/client.md
- scripts/validate_desktop_ui_workflows.py

Execution Details:
- Repair custom account login navigation and retry; restrict decorative QR and original phone fixtures to GUI capture; no ignored phone submissions.
- Implement group member selection and actual current-members action; separate unsupported channel description behavior from participant IDs.
- Repair media continuation offsets, append/dedup and stale-context rejection.
- Guard Contacts async dialog widgets and stale clients; remove Close refresh RPC.
- Add durable project-native runtime UI workflow validation and update client architecture flow notes.

Implementation Quality Contract:
- Existing Pattern Evidence: Inspected source file pattern: source file main.cpp existing QPointer create-dialog guard and typed RPCs; official intro_phone.cpp validates input and intro_qr.cpp exports real expiring tokens.
- Assumption Handling: source-only evidence confirms current custom protocol lacks phone-login and QR-token auth; runtime tests must verify account path; unsupported paths stay explicit.
- Scope Boundary: Scope: TASK-1 REQ-1 MB-1 only approved file scope; reject backend protocol expansion and visual completion claims here.
- Real Path / Mock Policy: Fixture-only validation: real-product-path local server and compiled GUI test; screenshot reference fixtures are fixture-only and cannot imply working QR authorization.
- Regression Surface: command cmake build-codex-verify app_desktop, static desktop scripts, network smoke and scripts/validate_desktop_ui_workflows.py; contacts-close and media pagination tests.
- Security/Safety Notes: Safety boundary: no fake server success, no secret output and no external side effects; keep prior disconnected action guards.
- Shortcut Risk Check: Shortcut risk: source token checks alone are insufficient; test visible controls and page accumulation, preserve fixture-only boundaries.
- Reviewer Must Verify: Review must verify: Review file diff and quality contract, no ignored inputs or description-to-ID conversion, stale-context/lifetime risks, obvious better alternative to full client rewrite, and honest deferred coverage.

Done Criteria:
- Visible account and group controls complete supported workflows or state unavailability clearly.
- Media continuation preserves unique rows and ignores late responses for another peer/client.
- Closed Contacts has no pending unsafe widget dereference or extra close-triggered RPC.
- Debug build, existing related checks and new UI workflow smoke pass; docs updated.

Planned Verification:
- source-only: existing desktop login/parity/account/button/right-panel validators and git diff --check.
- real-product-path: serialized app_desktop build, desktop network smoke, UI workflow runtime against disposable local server, GUI screenshot capture.
- manual-inspection: official-source comparison; callback identity and QPointer audit; unsupported capabilities and fixture policy.



### TASK-2: Isolate backend contracts and account state

Status: completed

Files:
- client/src/backend/backend_models.h
- client/src/backend/chat_backend.h
- client/src/transport/control_plane_client.h
- client/src/transport/control_plane_client.cpp
- client/src/app_desktop/desktop_chat_store.h
- client/src/app_desktop/desktop_chat_store.cpp
- client/src/app_desktop/store_test.cpp
- client/src/app_desktop/main.cpp
- server/server/protocol.py
- server/server/app.py
- server/server/services/chat.py
- scripts/validate_backend_contracts.py
- scripts/validate_typing_client.py
- docs/architecture/telegram-compatibility.md
- docs/architecture/client.md
- docs/architecture/current-state.md

Execution Details:
- Extract shared typed DTOs and introduce backend API/capabilities/factory while retaining transport aliases and custom implementation.
- Scope cache filenames and ownership by provider/endpoint/account; reject legacy cross-scope loads and reset store on identity change.
- Stop plaintext remembered password storage and guard superseded auth/push/result callbacks.
- Add explicit peer kind and snapshot/delta/removal metadata through custom server, adapter and cache; remove real-peer title heuristics.
- Add persistent native regression tests and backend contracts; align compatibility/client/current-state documentation with exact UI target and future official provider boundary.

Implementation Quality Contract:
- Existing Pattern Evidence: Inspected source file pattern: source file client/src/transport/control_plane_client.h ControlPlaneClient public typed RPCs and DesktopChatStore sync/cache consumers; official api.tl typed peers and independent update state.
- Assumption Handling: source-only evidence proves no current official connector; no unsupported compatibility claim. Runtime tests check custom factory, owner isolation, peer metadata and sync semantics.
- Scope Boundary: Scope: TASK-2 REQ-2 MB-2 file scope only listed paths; no external dependency installation, deployment or official server login.
- Real Path / Mock Policy: Fixture-only validation: real-product-path custom TCP/native store tests; abstract interface prepares another adapter but never labels it installed.
- Regression Surface: test command serialized cmake build, app_desktop_store_test, scripts/validate_backend_contracts.py, UI workflows 7/7 and existing incremental/history/chat validators.
- Security/Safety Notes: Safety boundary: secret storage safety: remove stored plaintext passwords, do not print secrets; preserve legacy cache files and prevent cross-account state writes.
- Shortcut Risk Check: Shortcut risk: a header alone does not prove a connector; desktop must use the interface and factory and tests must reject wrong owners and reconcile stale state.
- Reviewer Must Verify: Review must verify: review file diff, quality contract, source compatibility aliases, account/callback isolation, peer/snapshot consumer semantics, and obvious smaller/better alternative than replacing the backend.

Done Criteria:
- Desktop can use custom backend through typed interface; shared store header has no TCP client dependency.
- Different accounts/endpoints cannot share cached messages/cursors or late session updates.
- No plaintext password persists in QSettings; remembered metadata and retry remain usable.
- Peer metadata is explicit, snapshot/delta/removal tests pass and existing custom behavior remains compatible.
- Build and named regressions pass; docs distinguish exact UI goal from absent official network integration.

Planned Verification:
- real-product-path: native compile/store tests, custom backend contract tests, network and UI workflow smoke against exact rebuilt binary.
- source-only: desktop validators, no wire include in store header, no auth/password writes and scoped git diff check.
- manual-inspection: official peer/update contrast, adapter capability and ID namespace boundary, superseded callback audit.




### TASK-3: Correct visual evidence gates and restore source intro geometry

Status: pending

Files:
- scripts/validate_desktop_image_diff.py
- scripts/validate_desktop_reference_map.py
- scripts/validate_desktop_gui_smoke.py
- scripts/validate_desktop_login_reference_ui.py
- scripts/validate_desktop_visual_contracts.py
- client/src/app_desktop/main.cpp
- client/src/app_desktop/assets/intro/
- client/src/CMakeLists.txt
- docs/architecture/desktop-reference-map.json
- docs/architecture/tdesktop-parity-audit.md
- docs/architecture/client.md
- docs/architecture/current-state.md

Execution Details:
- Repair strict missing evidence, compared/skipped accounting, float precision, legacy pixel-delta naming and complete baseline preflight/staging.
- Add optional accelerated PNG/diff and explicit JPEG/scaling support without removing standard PNG fallback; add meaningful persistent tiny-image contract tests.
- Track reference map with explicit native frame/DPR normalization and uncovered-reference inventory; add machine-readable comparison report and tight parity mode.
- Restore intro welcome source masks/gradient/geometry and logical viewport while keeping account workflows usable and synthetic auth fixture-only.
- Add explicit exact-binary/current-output capture and binary/source/viewport provenance; never silently update trusted baselines.
- Record actual visual differences and remaining unimplemented UI/provider surfaces in audit docs; do not claim full parity.

Implementation Quality Contract:
- Existing Pattern Evidence: Inspected source file pattern: file intro/intro.style and intro_step.cpp constants/art layout, official intro mask PNG resources and observed original client frame; existing source validators and PNG helpers.
- Assumption Handling: source-only dimension evidence and real-product-path capture must agree; explicit declared normalization only. Optional acceleration is verified against fallback and does not alter thresholds to hide differences.
- Scope Boundary: Scope: TASK-3 REQ-3 MB-3 file scope only listed paths; preserve original screenshots and trusted baseline assets, custom backend and prior functional fixes.
- Real Path / Mock Policy: Fixture-only validation: real-product-path compiled UI capture/original references; generated tiny fixtures are fixture-only tests of gate semantics, not visual acceptance.
- Regression Surface: test command python scripts/validate_desktop_visual_contracts.py; exact GUI capture, strict JSON comparison, source login tests and native workflow regression.
- Security/Safety Notes: Safety boundary: file safety: preflight baseline set before mutation, stage and rollback; no external upload/deployment and preserve upstream resource notices.
- Shortcut Risk Check: Shortcut risk: risk check: no widening legacy tolerances or passing missing artifacts. Failed parity remains a reported gap, not accepted 1:1 delivery.
- Reviewer Must Verify: Review must verify: review quality contract, crop/DPR math and actual generated dimensions, decoder parity/float metrics, partial baseline rollback, honest coverage and obvious better alternative to silent resizing.

Done Criteria:
- Strict missing/corrupt/partial evidence fails and optional mode does not claim PASS without comparisons.
- Exact metrics and safe baseline update tests pass; optional acceleration matches standard fallback.
- Welcome uses source assets/geometry at declared logical viewport; captured dimensions match the normalized reference.
- Actual parity report states covered/uncovered/failed surfaces, binary provenance and remaining gaps without a full UI claim.
- Build, visual contract tests, source checks and prior UI workflow tests pass.

Planned Verification:
- fixture-only: tiny RGBA PNG/JPEG, missing map/images, dimension mismatch, fractional delta, decoder equivalence and incomplete baseline rollback cases.
- real-product-path: serialized desktop build, exact-binary25-state capture, welcome screenshot inspection, strict reference comparison report and7/7 UI workflow regression.
- source-only: source login/constants checks and scoped diff validation; original screenshots/baselines unchanged.

### TASK-4: Correct main reference coordinates and readable desktop rendering

Status: pending

Files:
- client/src/app_desktop/main.cpp
- client/src/app_desktop/design_tokens.h
- client/src/app_desktop/desktop_chat_store.h
- client/src/app_desktop/bubble_list_view.cpp
- scripts/validate_desktop_gui_smoke.py
- scripts/validate_desktop_reference_map.py
- scripts/validate_desktop_visual_contracts.py
- scripts/validate_desktop_layout_contracts.py
- scripts/validate_bubble_polish.py
- scripts/validate_theme_tokens.py
- client/src/app_mobile/qml/Theme.qml
- client/src/app_mobile/qml/ChatPage.qml
- docs/architecture/desktop-reference-map.json
- docs/architecture/tdesktop-parity-audit.md
- docs/architecture/client.md
- docs/architecture/current-state.md

Execution Details:
- Normalize measured PNG client/frame coordinates and declare logical capture viewports and source splitter hints; record odd-edge alignment trims and unverified modal/JPEG surfaces.
- Prepare actual native widgets from an explicit smoke map before capture; reject invalid metadata/dimension drift, preserve legacy standalone smoke behavior and baseline safety.
- Replace boxed Unicode main-header glyphs with vector controls/accessibility names; remove opaque QLabel slabs.
- Make outgoing fill/meta/accent colors explicitly theme-owned, restore classic green light bubbles and readable dark behavior without breaking message actions. Synchronize shared QML palette and metadata consumers so existing desktop/mobile token parity and contrast remain valid.
- Add persistent layout contract and invalid-alignment fixtures, update affected semantic validators and audit interpretation with actual rebuilt screenshots.

Implementation Quality Contract:
- Existing Pattern Evidence: Inspected source file pattern: file window.style mainMenuWidth274 and dialogs.style row62 match measured PNG2x landmarks; original19 no third panel at744logical; main.cpp QSplitter and line_icon already provide native layout/vector patterns.
- Assumption Handling: source-only fact evidence confirms PNG2x landmarks; JPEG175percent remains a hypothesis and unverified. Runtime test verifies actual viewport and capture dimensions; no arbitrary image resizing.
- Scope Boundary: Scope: TASK-4 REQ-4 MB-4 listed file scope; custom backend and prior functional fixes preserved; no external provider install, original screenshot edits or full UI acceptance claim.
- Real Path / Mock Policy: Fixture-only validation: real-product-path compiled Qt native layout/capture; fixture-only invalid map cases prove gates only, source splitter hints represent user-resized reference state.
- Regression Surface: command serialized cmake build, GUI25-state capture, layout contracts, visual contracts, bubble/theme validators, focused desktop source sweep and prior native UI workflow.
- Security/Safety Notes: Safety boundary: map input is a test-only local path, validate numeric bounds; maintain isolated temporary settings and no trusted baseline mutation.
- Shortcut Risk Check: Shortcut risk: risk check: test evidence cannot claim unsupported pixel parity or skip failed validation; no threshold widening, fake popup match or image resizing. Historical invalid-coordinate percentages are labeled unverified diagnostics.
- Reviewer Must Verify: Review must verify: review file diff/quality contract, reference frame math, live source viewport dimensions and metadata, icon accessibility and light/dark contrast; compare obvious smaller alternative against screenshot upscaling.

Done Criteria:
- Comparable PNG windows use declared native-client coordinates and actual logical widget captures; unknown modal/JPEG alignment cannot be accepted.
- Header controls render without font glyph dependency and have accessible names; text has transparent component backgrounds.
- Outgoing bubble text/meta have correct classic-light contrast and theme-defined gradient endpoints; dark remains readable.
- Build, meaningful contract/source checks and native workflows pass; actual parity failures remain explicit in audit docs.

Planned Verification:
- fixture-only: invalid alignment, bad viewport/crop and pixel gate regression tests.
- real-product-path: serialized native build, exact native logical viewport captures, layout contract dimensions, prior TCP UI7/7 and store23/23 regression.
- source-only: bubble/theme/QML parity validators, QML syntax check, focused desktop scripts and scoped git diff check; mobile runtime remains unverified.
- manual-inspection: official source/PNG frame landmarks, declared alignment trim, actual main header and light/dark bubble screenshots; no full pixel claim.

### TASK-5: Complete feasible native desktop frontend and interactive preview

Status: in_progress
Covers: REQ-5

Files:
- client/src/app_desktop/main.cpp
- client/src/app_desktop/desktop_chat_store.h
- client/src/app_desktop/desktop_chat_store.cpp
- client/src/app_desktop/store_test.cpp
- client/src/app_desktop/design_tokens.h
- client/src/app_desktop/bubble_list_view.cpp
- client/src/app_desktop/bubble_list_view.h
- client/src/app_desktop/desktop_assets.cpp
- client/src/app_desktop/desktop_assets.h
- client/src/app_desktop/desktop_widgets.cpp
- client/src/app_desktop/desktop_widgets.h
- client/src/app_desktop/preview_backend.cpp
- client/src/app_desktop/preview_backend.h
- client/src/app_desktop/assets/native/
- client/src/app_desktop/assets/application/
- client/src/app_mobile/qml/Theme.qml
- client/src/CMakeLists.txt
- scripts/
- scripts/validate_desktop_ui_expansion.py
- scripts/validate_desktop_popup_states.py
- scripts/validate_desktop_message_interactions.py
- scripts/validate_desktop_button_responses.py
- scripts/validate_desktop_tdesktop_parity_functions.py
- preview-ui.cmd
- docs/architecture/desktop-reference-map.json
- docs/architecture/desktop-ui-trace.md
- docs/architecture/desktop-ui-preview.md
- docs/architecture/tdesktop-parity-audit.md
- docs/architecture/client.md
- docs/architecture/current-state.md
- scripts/import_desktop_native_calls.py
- scripts/import_desktop_native_call_panel.py
- scripts/import_desktop_native_check_controls.py
- scripts/import_desktop_native_contact_icons.py
- scripts/import_desktop_native_emoji.py
- scripts/import_desktop_native_global_ttl.py
- scripts/import_desktop_native_group_options.py
- scripts/import_desktop_native_notifications.py
- scripts/import_desktop_native_photo_editor.py
- scripts/import_desktop_native_photo_tools.py
- scripts/import_desktop_native_poll.py
- scripts/import_desktop_native_poll_media.py
- scripts/import_desktop_native_reaction_settings.py
- scripts/import_desktop_native_schedule.py
- scripts/import_desktop_native_scheduled_pane.py
- scripts/import_desktop_native_settings_icons.py
- scripts/import_desktop_native_forward.py
- scripts/import_desktop_native_report.py
- scripts/desktop_preview_launcher.cpp

Execution Details:
- Current user clarification: replace generated taskbar/tray icon with byte-exact pinned official logo_256.png,logo_256_no_margin.png,icon256.ico and tray_monochrome.svg; preserve source notice/provenance. Add Windows RC template under application assets and wire both app and native preview launcher through client/src/CMakeLists.txt. Read Windows taskbar theme only for source monochrome contrast; no system setting changes. Package and reopen a fresh immutable preview after user closed earlier processes. Retain pending ordinary selection/bulk changes and all source/runtime checks.
- Continue source-derived Qt desktop UI alignment across supplied references and reachable user/group/channel/settings/message surfaces. Preserve completed native menus,dialogs,assets,selection and ordinary/scheduled draft behavior.
- Root owns execution and checking sequentially;no subagents or separate supervisor assigned. Current focus F737: correct duplicate photo information through shared bottom-info painting,source image padding/foreground/background and actual incoming/outgoing caption/bare render regression. Update the existing UI expansion source check to follow the renderer rather than a removed temporary variable name. Preserve F736: native ordinary message context menu ordering/masks/conditional pin and own-message actions,Copy Text/full-image Copy Image/Save As and immutable actor-peer-message callbacks. Refresh existing popup/message source checks to follow the extracted menu controller and actual handlers rather than obsolete debug-ID,simultaneous pin/unpin and line_icon shapes. Preserve Report320px/confirmation defaults and continue selection/pin-delete dialogs,remaining header pages and Forward options.
- Native asset importers and desktop preview launcher are explicit file paths for guarded edits. Import original pinned masks and retain provenance;source/backend-dependent capability results remain unavailable or unverified until supported.
- Preserve the two user-owned mobile QML modifications. Existing authorization permits coherent local commits and local preview packaging;no push,remote deployment,production factory/protocol rewrite or real-account migration.

Implementation Quality Contract:
- Existing Pattern Evidence: Inspected source file pattern: main.cpp Qt controllers/owned DesktopModalHost,NativeComposePreview,NativeConversationList/ContactsDelegate and existing backend forward_message API;TD690d9209 window_peer_menu/ChooseRecipientBoxController/ForwardPanel and pinned lib_ui styles are source targets.
- Assumption Handling: inspect constructors and actual source flow before using style tokens;separate fixture-only UI behavior from backend/hardware and original-pixel acceptance. Retain strict26failed9unverified until evidence actually changes.
- Scope Boundary: Scope: REQ-5 TASK-5 only listed desktop UI,preview,resource,regression and documentation paths. Preserve unrelated user edits and backend contract semantics;do not infer admin/send permissions from unrelated flags.
- Real Path / Mock Policy: Fixture-only validation: use the actual Qt frontend with isolated PreviewBackend for fixtures;normal mode retains custom provider behavior. Unsupported typed capabilities retain input and explicit feedback;never discard fields or fake delivery success.
- Regression Surface: test command python scripts/validate_desktop_preview_ui.py and validate_desktop_gui_smoke.py against the fresh Release;focused Windows/light/dark2 and TCP workflow checks,source/resource groups including native Forward and Report importers,compiled input hash proofs and relevant existing store tests. Serialize GUI checks and freeze compiled sources/resources/runners during final build/capture.
- Security/Safety Notes: Safety boundary: capture provider,actor,generation,peer and owner before nested UI/asynchronous work;recheck before dispatch and completion. Preserve drafts on Cancel/failure/newer edits and prevent old-account state from reappearing.
- Shortcut Risk Check: Shortcut risk: reuse native resources/components without approximating available assets or adding diagnostic IDs to product flows;do not widen image thresholds,crops or change fixtures to conceal differences.
- Reviewer Must Verify: Review must verify: same-agent disclosure,source/UI interaction and ownership counterexamples,actual selected destinations rather than silent current-chat mutation,resource/build/source coherence and explicit residual gaps. Check an obvious smaller/better reuse alternative.

Done Criteria:
- Reachable frontend controls and states follow measured native geometry,assets,typing/navigation/cancel/error behavior;no unexplained feasible UI omissions remain.
- Backend-dependent verification is nonblocking per user instruction,but unsupported outcomes are explicit and input is retained. Custom provider/official compatibility boundary remains honest.
- Build,appropriate functional/source/provenance checks and manual target inspection support each partial checkpoint. Overall visual acceptance is never inferred from source or dimensions alone;keep the full goal active while gaps remain.

Planned Verification:
- fixture-only: actual Qt handlers,recipient selection,forward draft/Cancel/send/failure/peer/actor cases,modal ownership and keyboard interactions using isolated PreviewBackend.
- source-only: native style/resource/importer checks,scoped diffs and working/index/export compiled input hashes.
- manual-inspection: raw native-scale light/dark/Windows target PNGs;original component pixels accepted only when a valid original comparison is established.
- real-product-path where available: localhost custom-provider TCP UI workflows;actual remote delivery,official provider,hardware and other-machine runtime remain unverified until tested.
