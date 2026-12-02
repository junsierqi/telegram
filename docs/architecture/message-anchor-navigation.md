# Desktop message anchor navigation

`MessageAnchorNavigator` owns desktop navigation lifetime and page progress.
The shared provider and `chat::ChatStore` retain protocol/data ownership. The
controller has no service mutation or invented message state. It first asks the
actual timeline to focus the target; if earlier history remains, it uses the
normal scoped history loader until the target becomes available or paging ends.
Repeated/empty cursors, failed loads and a 256-page budget stop the operation.
Loaded pages remain available for another attempt. Deleted and scheduled rows
are not successful ordinary-history targets.

Viewer and download-history Show in Chat actions use this route. Call-history
entries that already carry a conversation/message ID also use it. Real service
call-history message links are still pending; this does not create them.

Each navigation binds the provider, session generation, actor, account scope,
conversation, history-clear epoch and rendered route revision. Account changes,
conversation changes, scheduled-history transitions or replacement navigation
invalidate the old job. Duplicate and late page completions cannot advance a
newer page or job. Completion returns through the application's UI event loop;
a destroyed owner is never dereferenced. Page requests can join an existing
load for the same account/session instead of issuing parallel reads. A stale
account response is rejected before the shared store or cache is updated.

The Qt Core controller tests exercise paging, existing/missing anchors, read
failure, budget/stall guards, cancellation, supersession, duplicate/late/worker
completion, reentrant callbacks and owner destruction. The owned desktop case
opens an actual service image, evicts the older history, activates the viewer's
real More / Show in Chat action, and checks loading and visible target highlight.
It also injects a failed read, holds replies until route/account invalidation,
and removes the target through the service before the final navigation.

Both the actual working tree and complete indexed candidate passed the Qt Core
controller tests, all six owned viewer-menu cases, scoped-history contracts,
Calls deletion/retry/redial, shared-core recovery, and 130/130 overall desktop
workflows each. Logs use `artifacts/message-anchor-*-final-*`; navigation screenshots
show the loaded target and visible failed-read/deleted-target feedback. Existing
intermittent Business Hours issues are not considered resolved by these passes.
These checks do not establish complete desktop UI, Calls-page parity, mobile
behavior, or official Telegram provider compatibility.


## Fresh-window lifecycle regression

The first actual viewer-menu case reproduced native access violation
`0xc0000005` before issuing a history page. Windows application-error records
reported RVA `0x14c788b`; the owned link map resolves it to
`DesktopModalHost::dismissAll + 0x3b`. A fresh workflow window has not created a
modal host yet. The shared route now checks that optional host before dismissing
sheets and owns its conversation/message arguments across window changes.
Original logs and the original symbol map use
`artifacts/message-anchor-null-modal-*`. Both fresh-window menu cases now pass.
A later canceled-route fixture initially removed the replacement conversation
while trimming history; the fixture now retains its real service metadata, and
asserts the new context before releasing the delayed reply. The original failed
run is retained as `message-anchor-missing-replacement-context.log`.
