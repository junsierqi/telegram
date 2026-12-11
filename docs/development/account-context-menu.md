# Account context menu

The fixed Telegram Desktop 7.4.4 account menu offers Open in New Window for an
inactive account, copies the account's own identity, offers Activate for an
inactive account, and conditionally offers read-all.
The project service uses email as its primary identity, so its native action is
Copy email address. A legacy login alias is not a substitute for an email.

The menu reads the selected retained account's authenticated profile through the
existing private `profile_get` API. The operation captures its provider, UID, SID
and account scope. Only a successful matching profile with a nonempty email can
write the clipboard. Lock, retirement, shutdown, foreign profiles and failed
requests preserve the clipboard; another explicit action may retry. Copy does not
activate the selected account. Each runtime has one email-copy request in flight.

TASK-249 adds the first independent account-primary lifecycle. The application
domain retains connections and shared queues when an original primary closes;
visible accounts and resource owners are protected from capacity eviction.
Exact accepted-session checks fence retirement and late completion. The domain
owns the protection key, catalogue and global lock across primaries and archives.
Ordinary drafts follow the latest account presenter when a hidden primary reopens.
Scheduled, Forward and Stash state takeover is not accepted by this change.

The frozen Qt 6.11.3 v9 application and linked runtime/registry components passed;
an exact isolated candidate separately compiled application and test objects,
without an independently linked candidate application. Ten light/dark native
scenarios passed real TCP/SQLite checks for window open/reuse, original provider
and canonical identity, private drafts, close/reopen, delayed normal send, global
lock, target logout/revocation/deletion and local reset. The pending-call slot is
an explicit fixture; actual cross-account call busy/decline also uses the service.
Cold recovery manually reopens the second primary. The service remains running;
fresh SQLite object reload is not a service-process restart or power-loss test.

All 37 affected original regression commands passed a fresh run, followed by the
original overall 130/130 with required native audio and the unchanged 300-second
application limit. Runtime10/10, registry3/3, Store26/26 and passcode checks passed.
Eighteen current native frames were inspected; DPI/geometry varies, so this is
not normalized reference pixel or full-page acceptance. The earlier missing row
filter, closed-send gate, conference destroyed-panel ownership and video Cancel
lease failures remain recorded with their repairs. Initial v9 old-logout validation
failed during sign-in before logout; identical-binary standalone and full reruns
passed without changing assertions or deadlines. Its root cause remains open.

Independent source review identified a further unfinished boundary: conference
close stops media but its membership-release worker does not yet retain the Call
lease. Complete pending cleanup lifetime and active-call primary close remain
unaccepted and require the immediate held-release follow-up. Held Reply/Forward/
Stash completions, conference accept, physical capture/playback/RTP, Viewer/PiP,
automatic window restoration, offline presentation and actual 17-account stress
also remain open. Evidence: `artifacts/account-windows-final-review-v9.json` and
`artifacts/account-windows-source-review-v9.md`. Full desktop/service stages one
and two remain incomplete; mobile stage three and Wallet stage four follow them.

TASK-250 repairs the conference cleanup boundary identified above. The actual
conference receives its accepted Call lease through an optional typed options
field. Close, end, refresh, old-membership release and replacement operations hold
that lease through their worker and queued completion lifetimes. Panel destruction
still releases only its exact binding; the registry remains weak. The resource
does not strongly own its presenter or panel, and existing no-lease callers remain
valid.

The pre-repair native run reproduced the precise missing-lease failure after a
real Alice conference, panel destruction, primary close and a held real membership
release. The repaired run passes the same assertion in both themes: Bob cannot
start a call while cleanup is pending, then can create and leave his own conference
after the original release finishes. Original providers and credentials survive.
The native test explicitly delivers DeferredDelete only to each non-null targeted
conference; the earlier unexecuted test preparation omission remains recorded.
The declared 2.5-second service barrier changes timing only. Conference media in
this account scene is synthetic; it does not establish physical device or RTP
handoff acceptance.

The driver checks actual online membership before and after the authorized leave.
Room occupancy is intentionally ephemeral. Fresh SQLite object reload verifies
conference ownership/metadata and original authorizations, rather than claiming
persistent room membership or a service-process restart. No service API, authority
or persistence schema changed.

Actual Qt 6.11.3 full application and exact isolated candidate object compilation
passed separately. Ten two-theme window scenes, runtime10/10, registry3/3,
Store26/26, passcode, existing native three-peer encrypted conference media and
normal/failure SQLite/JSON replacement paths passed. All 37 affected original
account regression commands and the subsequent original overall130/130 passed,
with native audio required and the original 300-second application limit. Ten
current conference, draft and locked-window frames were inspected. The candidate
was not separately linked as a full application. Evidence is recorded in
`artifacts/conference-lifetime-final-review-after-v1.json`; independent work was
source-only review, while the main agent executed builds and runtime validation.

This closes the demonstrated conference operation lease loss. Held Reply/Forward/
Stash and conference accept, full active-call media continuity, physical media and
Viewer/PiP handoff, automatic restoration, offline presentation, actual 17-account
stress, general rollback, unresolved initial login reliability, full-page and CI
acceptance remain open. Stages one and two are still incomplete.

TASK-251 adds real acceptance coverage for the earlier closed Reply settlement.
The native scene sends a real private-group seed, chooses Reply from the actual
message context menu and clicks Send. A dedicated, bounded client-completion
fixture pauses the worker after its genuine service result returns and before the
original GUI completion is posted. The same original connection remains free for
another primary to adopt Alice and receive a newer ordinary draft ACK. This is a
client-completion timing fixture, not a held service TCP reply; no result, socket,
credential or protocol is substituted. Timeout still posts the real result and
fails validation.

Both themes verify duplicate-click protection, old primary/archive close, real
other-presenter handoff/draft ACK, original once-only Reply settlement, restored
message actions, old primary reopen and a successful follow-up Reply. Fresh SQLite
readback checks the newer draft before the follow-up can change its composer.
Exact RPC/request/message/target counts and original authorizations are checked.
The final draft is restored through actual close/flush/ACK/reopen and checked again
in SQLite. Existing Reply business settlement did not need another repair.

The first run's native scene exited normally but final SQLite validation failed:
its final same-text predicate could reuse an older runtime desired value before
the window's 350ms debounce queue flushed. That failed run is retained. The test
now exercises actual close flushing, and read-only driver logging verifies the
last real draft-save response in the final-close marker phase. The original final
SQLite assertion was preserved; Main and adapter header stayed byte-identical
between these attempts. This corrected validation evidence rather than inventing
a product Reply defect.

The actual Qt 6.11.3 application and exact isolated candidate object compilation
passed separately. The new light/dark scenes, seven component/check commands,
13 affected native regression commands and the existing protected desktop outbox's
four ordinary/scheduled/offline/cache-failure cases passed. The latter separately
checks owned client/service restart and Retry; the new Reply scene keeps its
service running and uses fresh SQLite object readback. Final original overall
130/130 passed with required native audio and the unchanged 300-second limit.
Eight current Reply/new-draft/account frames were inspected. Evidence is in
`artifacts/closed-reply-final-review-v2.json`; assigned independent work was source
review, and the main agent executed all builds and runtime.

Ordinary primary close/flush is accepted by this scene. Actual application Quit
with unflushed debounce or pending saves requires a separate genuine user-flow
audit, recorded in `artifacts/closed-reply-quit-carryover.md`. Forward, Stash and
complex cross-presenter merging remain mandatory, together with the other open
desktop/service requirements. This milestone does not complete stages one or two.

Activate and an ordinary account-row click focus the account's registered primary
when one exists; otherwise they rebind the requesting primary through retained
activation, including drawer dismissal, profile refresh, drafts and data isolation.
Ctrl-click, middle-click and Open in New Window open or focus one primary for that
account, sharing its accepted provider, session and canonical data. An archive
remains a separate presentation of its owning primary's account.
The current account has no Activate action. Copy stays available with zero ordinary
unread messages; read-all continues to use the shared executor documented in
`mark-all-read.md` and consumes no mention or media-contents receipts.
Disconnected retained rows keep their context menu so logout can reconnect;
identity copy and read-all wait for a connected provider. Cached offline identity
copy remains part of the complete account-domain review rather than this node's
online profile-copy acceptance.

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

TASK-244 inactive-account logout passed bounded validation. Its named attention confirmation
uses the existing durable session-end controller and captured account connection.
Cancel or an unconfirmed error preserves that account. The pending target cannot
be activated or replaced by recovery; an offline retained identity can use the
controller's existing reconnect path. Successful termination settles the original
account even while locked, with encrypted catalogue removal deferred through the
existing pending-forget mechanism until unlock. Other authorizations and accounts
remain independent. Temporary download/index cleanup and encrypted chat snapshot
retention follow the established current-account logout policy.

The new native `account-logout*` cases cover Cancel, actual termination, repeated
refusal/retry, a post-commit uncertain reply, lock/pending activation, reconnect and
cold restore. The same visible drawer must disable the pending target, re-enable
it after refusal and remove it after confirmed termination. Independent review
identified this live-row defect, and the original native failure is retained in
`artifacts/inactive-logout-native-before-row-fix-v1`; canonical row refresh is now
implemented and passed the same real path plus the held live-drawer cases.
Refusal and reply faults are explicit fixtures; successful session
termination and subsequent invalid-session confirmation use the real service.

Independent source review and focused re-review confirmed the repair; root
reconciled final runtime evidence. The actual Qt 6.11.3 application and separately
compiled candidate Root/native components passed. Ten light/dark logout scenarios,
the isolated candidate-service scene and seven existing account/menu/read/archive/
remote-revocation/cold-switch scenarios exited normally. All logout scenarios
confirmed target-only durable termination, another Alice authorization surviving,
Bob's original provider and acknowledged draft surviving, and client cold restart
recovering only the remaining saved account. The local-passcode and Store26/26
checks passed. Existing real TCP JSON/SQLite session-end and Qt-free SDK checks,
four current-account logout regressions and the original overall130/130 passed
with native audio and the unchanged300s application limit. Actual menu, named
confirmation, failure row, completed row and locked frames were inspected.
See `artifacts/inactive-logout-final-review-v3.json` and its referenced manifests.
The v1 assertion failure remains separate from final v2 evidence; no separately
linked candidate application or manual full-page pixel acceptance is claimed.

The original TASK-244 scenarios did not cover pending-runtime capacity eviction
or abrupt locked restart before the encrypted catalogue forget flush. The
bounded admission checks below add explicit coverage for the former; abrupt
pre-unlock restart remains open. Normal unlock followed by cold recovery must
not be described as covering that restart boundary.

Independent windows remain subsequent account-menu work.
Full-page visual, whole desktop and Python service acceptance remain open; native
Android/iOS are stage three and Wallet is stage four.

## TASK-246/247: Preserve logout ownership during account admission

A pending logout owner cannot be refreshed, replaced or chosen as a capacity
victim. The existing16-runtime retention bound remains unchanged; it is separate
from the remaining source account-count policy audit. Ordinary LRU eviction and
same-key replacement continue to work. When all eligible slots are protected,
admission refuses before taking ownership of the incoming provider.

The registry shares one selection function between capacity/pending eligibility
and authoritative adoption. Eligibility does not validate authentication binding
or guarantee against a later transport loss. Secondary and retained activation
check it before clearing the old view or retiring its archive. Refused secondary
sign-in keeps the form available for Retry and lets the existing prepared-session
cleanup end only a newly created candidate. The defensive primary entry protects
the current and every registered provider; an exact unregistered fresh candidate
uses the existing bounded signout controller. This relies on the inspected
private producers and is not a general ownership rule for arbitrary callers.

The original registry reproduced pending-owner eviction before repair. Six
persistent registry cases pass in both the actual and separately linked isolated
candidate programs. The first fixture initialization error and the incomplete
first candidate snapshot remain separate from the genuine product reproduction.
TASK-246 was explicitly replanned when source review found Root ignoring late
admission refusal after view mutation; it was not accepted from component tests
alone. TASK-247's initial optional-connection compile error was corrected, then
the full working-tree Qt6.11.3 application and isolated Root/native objects passed.

Four new light/dark admission scenarios passed: actual secondary sign-in and an
explicit direct-primary-entry fixture, both with genuine service authentication,
rejected-SID termination, encrypted-catalogue preservation, current draft/provider
and archive preservation, and successful actual Add Account retry. Capacity slots
use declared synthetic identities around real Alice/Bob; these are not17 real
service accounts. A repeated audit added only output/cache assertions through
main-thread tracing of the unchanged driver: native output and three client caches
contained none of the owned credentials/passwords. Existing settings/catalogue
checks also passed; no secret values were retained in audit reports.

The final23 existing commands, including Store26/26, passcode, ten logout theme
scenes, seven account/recovery/read scenes and four current-logout cases, passed.
The original overall130/130 exited normally with native audio and its original
300s limit. Actual light/dark refusal, preserved archive and primary draft/toast
frames were inspected. This is bounded acceptance, not full-page pixel or complete
desktop/service acceptance. No separately linked candidate application is claimed.
See `artifacts/account-admission-integration-final-review-v2.json`.

Actual17-account stress, independent account windows and
the full D/S/C/P/X queue remain open. A manually constructed authentication.ok=false
fast refresh and general late transport/adoption failure handling remain separate
source-audit candidates; the current capacity preflight does not establish
transactional rollback for those paths. Native mobile is stage three, Wallet four.

TASK-248 adds `account-logout-locked-restart` to the real native/service driver.
The original Alice credential remains in the encrypted catalogue after actual
server termination while the UI is locked. A hash taken before the held reply is
released matches the bytes after retirement and immediately before the owned
client is killed. Its PID, executable, evidence directory, original Bob binding,
settled draft, hidden feedback and actual locked frame are checked first.
The prepare phase retains its actual nonzero exit and explicitly records that a
normal exit was not verified. Missing proof, early exit or failure cleanup cannot
be promoted to a successful forced termination.

Normal restart uses the actual passcode UI, settles saved-account recovery and
decrypts a fresh on-disk catalogue containing only Bob with his original SID.
Exactly the captured expired Alice credential receives a real `invalid_session`;
restart makes no login or session-end request. Bob's acknowledged draft and a
different Alice authorization survive, including fresh SQLite object reload.
Light and dark cases passed. The service remains live between client phases:
this establishes neither service-process restart nor physical power-loss behavior.

The actual Qt 6.11.3 application and isolated changed native OBJECT compiled;
unchanged production Root/registry sources were checked by exact hashes against
the preceding independent build. No independently linked candidate application
is claimed. Registry 6/6, the 23 existing targeted commands and the original overall
130/130 with required native audio and unchanged 300s limit passed. Actual locked
and recovered frames were inspected in both themes. An initial fixture key-decoder
mistake was corrected before the new scenarios ran; a temporary wrapper's stale
overall-helper reference failed before launching the overall application and was
corrected separately. These are preserved as harness findings, not product bugs.
See `artifacts/locked-abrupt-restart-final-review-v1.json`. Complete desktop/service,
full-page layout, all CI routes and account-window restoration remain open.

### TASK-252 primary ordinary drafts across application Quit

Primary composers now stage ordinary drafts immediately in the shared Qt-free
account store, including empty clear tombstones, with revision-specific cloud
acknowledgement. The existing account-scoped encrypted cache retains unsaved
intent. Failed saves remain dirty for explicit retry; cloud refresh cannot replace
that intent. Clean drafts reconcile cloud changes and absence, while active Edit
and Forward presentation remain separate. Local data does not grant permissions
or replace Python service authority. Cache-disabled operation remains memory-only.

Actual Quit actions, application Quit events and last-window close save all owned
primary account drafts before a bounded cloud drain. A local write failure cancels
Quit with actionable feedback and keeps the input. Lock saves before clearing the
key. Callback ownership and exact provider identity are checked after hooks.
Independent Archive composers are excluded from primary draft staging: regression
testing caught archive input polluting the primary draft, including delayed sends.
Captured sender role and same-text negative cases protect that boundary; durable
Archive composer recovery remains unfinished mandatory work.

The original online Quit already saved both drafts. The actual product failure
was a refused save followed by cold restart losing the latest text. Final v8
validates 16 native cases across light/dark themes: ordinary, refused save,
offline, clear, locked, local cache failure, real cold list failure and last-window
close. Shortcut, application and configured native tray actions are covered;
this does not claim a physical OS tray click. Both original authorizations and
fresh SQLite reads are checked. These Quit cases keep the service process live.

Actual Qt 6.11.3 builds, eight component/check commands, 44 affected regression
commands including the original four protected Outbox cases, and the unchanged
overall 130/130 with required native audio and 300s bound passed. Fourteen final
frames were inspected. Isolated changed Qt OBJECT compilation is separate from
the actual full application build; isolated portable Core executables additionally
link and run with candidate Python over owned TCP/temporary SQLite, without Qt.
Only documentation changed after frozen runtime validation.

Earlier failures remain recorded. The v3 tray fixture lacked product initialization;
it now invokes the real owned initializer. The v5 Archive regression required the
role repair above. The v6/v7 Outbox checker kept its own QFile reader open after
the intended fault, extending Windows replacement denial. Closing that reader
preserves all original protected-byte, composer and toast assertions; no product
feedback-priority repair is claimed. The Outbox suite separately restarts owned
client and service processes; its no-effect assertion concerns message sends,
receipts and messages, not later ordinary draft autosave.

Evidence: `artifacts/quit-drafts-final-review-v8.json`. This is bounded ordinary
primary draft acceptance, not complete Quit, full-page or stages one/two acceptance.
Empty/blank Reply targets still require a Python API/list/durable-data repair;
formatting alone must not preserve a blank ordinary draft. Archive durability,
complex compose modes, remaining media/account/CI work and the historical first
login timeout root cause remain open before mobile stage three and Wallet four.

### TASK-253 empty and blank Reply drafts

The existing Python draft service now clears blank text only when it has no Reply
target. Empty or whitespace-only Reply text and its target survive save/list and
durable reload, with existing formatting validation, account membership and atomic
replacement unchanged. Formatting alone still cannot retain a blank ordinary
draft. Existing typed transport, Qt-free local state and native restore already
carry this representation; no Main implementation or adapter-header repair was
needed. Message-send validation and reply-target resolution policy are unchanged.

Before the repair, four real dispatch/fresh JSON/SQLite cases lost empty/blank
targets. The extended service suite passes 9/9, including exact text/formatting,
original-session reload, account/membership rejection, clear/save-as-clear rollback
and ordinary text after Reply cancellation. Its new fault cases do not separately
prove every Reply-to-Reply replacement combination. Existing formatted replacement
checks remain in place. Python/Qt whitespace classification across all Unicode
characters has not been fully accepted by these cases.

Sixteen actual native cases passed: empty/blank text, accepted/refused saves,
fresh-chat-cache cloud recovery and cancellation, each in light/dark. They use the
real message-menu Reply on exactly one submitted seed message, actual shortcut
Quit, original authorizations and cold native mode/target/exact-text assertions.
Cloud-only cases archive only the two owned encrypted chat cache files after the
prepare process exits, retaining hashed backups and the account catalogue.
Refused cases restore protected local intent before allowing real retry. Actual
Cancel preserves blank input, clears the target and settles server absence, checked
again by fresh SQLite. Nonempty input after cancellation has API coverage here;
it is not an additional native scenario. The service remains live across Quit.

The original sixteen Quit cases, nine component/check commands, ten affected
regression commands including the original protected Outbox four cases, and the
final original overall 130/130 passed with normal exit, required native audio and
unchanged 300s bound. Ten frames were inspected, eight from the final matrix and
two supplemental runs. Outbox separately restarts owned client/service processes.
Actual Qt 6.11.3 worktree validation and exact isolated candidate checks are
separate: the changed native scene compiles as an OBJECT, portable Core independently
links/runs with candidate Python TCP/SQLite SDK checks, and candidate draft 9/9
passes. Unchanged Root/header hashes match the earlier isolated build; no separately
linked candidate Qt app is claimed. Final documentation is the only post-QA delta.

See `artifacts/empty-reply-final-review-v1.json`. Archive composer durability,
complex compose/conflict rules, media/account/full-page/CI work and complete
desktop/service stages one and two remain open before native mobile three and
Wallet four.

## TASK-254: Shared ordinary Archive drafts and exact send associations

Normal ordinary navigation now reuses an accepted presenter for the same account
and history before changing the source selection. List actions use actual Qt row
events in validation; cross-window message anchors enter the production navigation
handler through the owned test adapter. New Archive views already started without
a selected peer before this change; no selection-copy constructor repair is claimed.
Unique Archive input now participates in the existing shared local revision model,
protected cache and domain draft synchronization through close, retirement and Quit.
Legacy forced same-peer views cannot overwrite a primary through an unconditional
Archive snapshot. Complex Forward/Viewer action transfer is still separate work.

An explicit local revision/original-request association controls consumption or
protection of independent ordinary input. Optional existing-version cache fields
preserve legacy decoding; malformed modes fail before publication and orphaned
associations lose authority. New content, ABA, Cancel and accepted cloud replacement
revoke old rights. Existing associations cannot change nonce or mode; a repeated
Send is refused before creating another pending row, with an accurate Retry prompt.
Matching outbox removal revokes its association without changing input/version/dirty
state. Removal has source UI-route inspection and two-mode portable counterexamples;
this milestone does not add a separately executed Archive Remove native scene.

The original Archive cold-loss failure, deterministic clean-primary legacy failures
and two new portable permission/deletion failures are retained. The corrected actual
Qt 6.11.3 working tree passed component/check9 including service draft9, legacy2,
Archive send14/ordinary Quit16/empty-or-blank Reply16, original primary Quit16/Reply16,
broad44 commands including original protected Outbox4, and final original overall
130/130 with required native audio and unchanged 300s application bound. Quit keeps
the owned service live and checks fresh SQLite objects; Outbox separately restarts
owned client/service processes. The new Archive sends use an owned one-member group
and its keep-until-ACK branch, while the distinct retained primary is private. This
is not independent acceptance of every private optimistic-send or media branch.

Eighteen actual current frames were inspected and hashed. Their differing display
pixel dimensions are workflow evidence rather than a controlled reference pixel
comparison. Before cold Retry, delivered-plus-failed-local duplicate presentation
remains unaccepted. The visible `1 members` header differs from the reference singular
form and remains tracked in `artifacts/fullpage-member-count-parity-gap.md`.

The exact isolated candidate independently compiled Root/native/conference/runtime/registry
OBJECTs and separate test objects. Portable Core independently linked and ran with
candidate Python TCP/temporary SQLite SDK checks, no Qt DLL dependency and candidate
draft9/9. This is separate from the actual full Qt application runtime; no independently
linked isolated Qt application is claimed. All ten sources were frozen during validation;
the final delta is documentation only and all seven code hashes match both snapshots.

At this checkpoint the Python text-send API still cleared drafts after a non-replayed successful
send. A preserving association therefore compensates with a new dirty revision and
upload; this is not complete reference `clearDraft` parity. The mandatory next
vertical adds explicit `clear_draft`, confirmed capability, immutable protected
outbox policy, compatible default-true receipts, strict Boolean parsing and real
TCP/durability checks. Shared media options must not silently ignore the policy.
Then continue Forward recipient and Viewer Draw/photo-editor complete payload
handoff, remaining peer/media/account/full-page/CI work, native mobile stage three
and Wallet stage four. Complete REQ-5/MB-7 and desktop/service stages one and two
remain open. Evidence: `artifacts/archive-drafts-final-review-v10.json`.

## TASK-255: Immutable text-send draft policy and visible refusal feedback

The text service now accepts strict `clear_draft`, defaults to the legacy true
behavior and advertises text-only support through the exact-user account features
response. Missing/explicit true keep existing receipt fingerprints; false is part
of the immutable original intent. Membership and Reply authorization remain in
Python. New independent Archive operations choose false only from the accepted
primary's provider/user/scope/session/generation cache; unique ordinary submissions
keep true. Retry reuses the protected original option and never falls back from
false to true when current support is unknown or withdrawn.

A supported false send preserves cloud input directly. Strict completion only
releases its matching association, keeping revision, dirty state and input intact
without a compensating save. The legacy true compensation remains separately
tested. Clean false input accepts confirmed full-list absence; dirty input retains
its ordinary precedence. This is not a cross-device CAS or cross-domain transaction.

Unsupported false retry now displays the existing native toast with a readable
reason. Only that request's own feedback is removed on success or a changed error;
later unrelated feedback is preserved. Manual inspection first exposed a hidden
status-bar-only error and then a stale refusal after successful Retry. Both before
sets are retained, without claiming an automated before-failure run. Native tests
now check visible text/opacity and immediate cleanup after data settlement.

Actual Qt 6.11.3 working-tree builds, portable components, service30, SDK27 and
native8 passed. Native8 covers supported false, original true after capability
upgrade, original false refusal/recovery and the original unknown-support true
scene in both themes. Version transitions are declared response fixtures; actual
Qt controls, TCP, protected cold cache and SQLite execute. The 64-command regression
chain includes original legacy2, twelve other original Archive sends and broad44
including protected Outbox4; the remaining original two Archive send cases are
the legacy scenes in native8, not duplicate executions. Original overall130 passed
with native audio and unchanged 300s. Earlier ordinary/Reply Quit matrices were
not rerun for this task and remain historical evidence.

Ten current frames were viewed and hashed in
`artifacts/send-clear-policy-manual-v3.json`. Supported and recovered sends retain
ordinary input with one canonical Reply; refusal explains the unsupported policy,
and the successful state has no obsolete error toast. The before-Retry uncertain
canonical-plus-local presentation, `1 members` grammar and full reference pixels
remain unaccepted. API false behavior also has formatted service coverage; native
Archive cases still use the one-member group, not every private/media branch.

Next complete media policy and Forward/Viewer complete action-payload handoff,
remaining peer/compose/account/full-page/CI work, then native mobile three and
Wallet four. REQ-5/MB-7 and complete desktop/service stages one and two remain open.
