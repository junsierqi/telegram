# Archive windows

The desktop supports a separate archive for the active account. Ctrl+Archive opens or reuses it; an ordinary Archive action activates an already open separate archive. Without an open separate archive, the ordinary action keeps the existing main-window folder navigation.

The primary DesktopWindow owns authentication, the backend connection, account cache, tray, incoming-call and notification controllers. The archive explicitly forks the same canonical ChatStore account data, retaining its own selected peer and composer. It neither logs in again nor loads/writes a second account cache. Pushes mutate the canonical model once; both views refresh from that data. Notification read visibility includes the archive.

Closing the archive hides its visible window and retains one private view for pending asynchronous operations. This allows a send acknowledgement to finish after close without dropping the pending intent or disconnecting the primary. A later Ctrl+Archive reuses the retained view. A closed retained view does not intercept an ordinary archive action. Owner replacement and sign-out invalidate, clear and delete that private view before the account can change. Global account/settings/security actions route to the primary. Outgoing calls also use the primary call owner while retaining the initiating archive peer context; the primary selection is not changed. Connection fields come from the live owner rather than startup arguments.

## Verification

`scripts/validate_archive_windows.py` runs the native executable against an owned TCP/SQLite Python service. It exercises folder navigation, reuse, independent selection and shared storage, a real composer send with a delayed acknowledgement after close, a remote production-protocol push, continued primary messaging, the single durable cache owner and real account replacement/sign-out invalidation. Remote-push capture waits for the corresponding timeline message row, not merely canonical model arrival. An independent SQLite reload verifies all three messages exactly once. Actual working-tree and full-index builds must be checked separately. Keep the user's preview executable untouched.

## Remaining acceptance

This increment covers the active account. Pinned Telegram Desktop 7.4.4 retains separate account windows when the main account changes and presents a lock layer. The current accepted-session core retains inactive providers, while the active-account Archive view is still retired when the primary account changes. Persistent per-account Archive views remain a separate frontend lifecycle requirement. The account-window lock lifecycle is coordinated below, while persistent per-account Archive views and complete native passcode geometry remain required follow-up work; this is not complete separate-window or desktop UI acceptance. Archive-specific call/media and notification interaction still need dedicated real multiwindow acceptance beyond the existing primary-window regression. Other auxiliary push-driven pages, whole-page themes/DPI, mobile stage three and Wallet stage four remain in the overall acceptance queue.

## Archive search service contract

The existing `message_search_request` accepts optional `archived_only`. Absent or false preserves global/conversation search behavior. True restricts the authenticated user's archive membership before pagination, alongside existing conversation visibility, per-user hidden history, deleted-message and scheduled-message exclusion. Nonboolean values return `invalid_input_payload`; archive membership never grants access to another user's private peer. Existing response fields and result order/offset semantics are unchanged. Only a successful archive-scoped response additionally confirms `archived_only: true`, using a typed response subclass; legacy unfiltered responses retain their original shape.

`client_core` preserves the existing `search_messages` API and adds the named `search_archived_messages` operation. Providers without that capability return `unsupported_provider`; the project SDK sends the optional true field and retains the legacy payload for old callers. Missing, false or mistyped scope confirmation produces an empty failed `archive_search_unavailable` result, preventing an older server that ignores the optional filter from silently returning global results. The owned portable probe and Python validator exercise real TCP, different actors, pagination and independent service-process/SQLite restart. This contract backs the native inline archive header/search integration below; it does not establish whole-client UI or service acceptance.

## Native archive header and inline search

The main archive has a Back button; a separate archive root does not. The three-dot
header menu offers Search, Archive Settings and How does it work. Search reuses the
sidebar input and renders scoped message pages inline. Archive-scoped search excludes the local peer-filter section, matching
`SearchState::filterChatsList()` in the pinned source. One Escape clears the query;
a second Escape restores the title. The archive row also exposes Open in New Window
using the unchanged 7.4.4 native mask at all three asset scales.

`validate_archive_windows.py` exercises this path over owned TCP/SQLite data,
including a cold history target, paging, transient failure retry, query replacement
and rejection of a response without confirmed archive scope. Theme captures remain
review evidence, not a claim of whole-client pixel parity. Inactive-account retention,
lock presentation and overall desktop acceptance remain separate open work.

## Device-local lock across account windows

The root owns local passcode verification, the encryption key and cache. Retained
archive windows own only lock presentation and transient input. Locking from either
window hides and disables private content in all account windows while retaining
their top-level visibility. A correct passcode restores all views; a window closed
while locked stays closed. Query generations are cancelled and selection/drafts
remain independent. Wrong credentials leave all views locked with one shared retry
lifecycle. Reset/sign-out invalidate retained views through the existing owner.

The owned native workflow uses real passcode settings, wrong and correct credential
verification from the archive, root unlock with a hidden archive and encrypted
cache reopening with the root key. This local device mechanism does not add Python
session authority or a second provider, key owner or cache.

The lock page reuses the existing native floating password input, intro round
button and link control. Its 225 by 61 input sits at one third of page height;
the 19 px header occupies the 80 px region above, and the 225 by 42 submit button
starts 40 px below the input. The logout link follows the source font-ascent gap.
The native palette updates the entire page while locked, including resized views.
Wrong passcodes stay masked and selected for replacement; edits clear the error.
These are transient view values; successful unlock destroys the lock forms.

The owned workflow checks both actual pages in light, dark and resized states,
then real wrong/correct credentials, root-only keys, cache and retained-window
behavior. Operating-system authentication and physical device/DPI acceptance
remain separate; no unsupported biometric action is shown.

## Shared downloads

The archive receives the primary's frontend DownloadRegistry, retaining one task
queue/stop-source table and one device-local history index. Both views receive
guarded refresh notifications, coalesce an ordinary attachment request and may
cancel its pending row. A hidden retained archive can finish a save; destroying
an obsolete view stops only its requests. Late GUI completion retires the shared
task even after that source view has gone, while provider/generation/actor/scope
and stop guards still prevent stale file/history publication. Registry state does
not replace the Python authority, canonical account model or sole cache owner.

The real transfer validator separately checks in-flight/final-progress native
Cancel and exact shared queue/history/file/SQLite/blob behavior, including
retained view and owner retirement. Existing archive search, profile naming and
passcode regressions remain required. External multi-process index writers,
inactive accounts and global download/library/bubble acceptance are not implied.

## Archive drawer and contextual feedback

The drawer uses the source's static Archived Chats label and archive-open mask;
unread totals remain in their actual counters. Conditional context actions retain
the source expand/collapse, move, read, manage and FAQ icons through the existing
menu palette renderer. Moving Archive into the main menu also explains how to
return it, using the original text and5000ms duration. The existing toast accepts
an optional364px preferred width, bounded to the current window; ordinary calls
keep their previous automatic width and1500ms default. Actor/scope/generation
checks continue to guard placement and feedback.

`scripts/import_desktop_archive_menu_assets.py --reference-root <pinned-checkout>
--verify-only` checks the scoped archive_menu.json, twelve unchanged PNG masks at
all three scales, source consumers and attribution. The base native asset archive
and existing chat/conference controls extension groups keep their original bytes
and provenance. The older base-only controls importer's directory-wide verification
already rejects these separate extension files; this scoped check does not claim
that unrelated full-directory recipe passed or remove its assertion.

Existing actual Main drawer checks cover the labels, action masks, exact feedback,
duration, bounded/narrow width, ordinary-toast defaults and previous placement,
stale-account, read, cancel and scale behavior. Preview checks exercise local UI
preferences and do not substitute for real service tests. The independent Archive
window driver, retained account/cold paths and overall desktop/service regression
remain required on the current build, followed by inspection of affected frames.
This subset does not finish the full drawer, per-account separate-window lifecycle,
global visual/provider/service acceptance, native mobile stage three or Wallet
stage four. Preserve the separately recorded intermittent exit failure.
