# Profile avatar refresh

The visible peer profile consumes the same account-scoped `UserAvatarImages`
cache as contact cards, message rows and the sidebar. Its `images_changed`
notification must repaint the current profile label as well as those other
consumers. A fetched image alone is not evidence that the widget updated.

The profile refresh checks that the panel is visible, its mode is Profile, its
captured account/info context is current, and its peer is a user. It renders
through the existing `avatar_pixmap_for` lookup. The lookup preserves the
provider, actor, SID, scope, generation and cache revision guards. It performs
no network work during paint and does not invalidate the cache recursively.

A tracked pending or private cache entry has an authoritative empty image.
It must suppress older manually fetched profile pixels. An untracked user is a
different state; this repair does not change that existing fallback contract.
Publication, revocation, account retirement and newer cache revisions continue
to be authorized by the Python service and accepted by the existing transport.

The overall native profile-photo workflow retains its original publication and
withdrawal assertions. An additional fixture-only ordering invalidates the
actually loaded peer cache while the separate profile metadata still has its
authorized image. The visible label must clear synchronously, then repaint
after actual metadata/attachment refetch. The fixture does not insert synthetic
images into the cache or bypass permissions. Both affected full-window frames
are retained by `validate_desktop_ui_workflows.py`.

TASK-239's original overall run completed its native operations but failed the
300-second exit bound in Qt WASAPI probe shutdown. Its unchanged retry failed
the real newly published peer-photo rendering assertion. Those two failures
remain separate; the latter is a product/UI regression requiring this repair.
Validation results for the repair are recorded after execution. The earlier
parallel service login/register timeouts also remain separate from later serial
JSON/SQLite user-avatar and photo-privacy passes; their cause is not established.


TASK-240 bounded verification: actual Qt6113 full worktree build/four units and independent candidate Root/components compiled. Serial JSON/SQLite user-avatar metadata and photo-privacy service regressions passed; initial concurrent login/register socket timeouts are retained, with cause still unestablished. The original native overall main-window sequence now completed every assertion, including the previously failed public peer photo, explicit cache invalidation/refetch ordering and real privacy withdrawal. Actual pending/restored full-window frames were inspected. Overall process exit still failed the original300s bound in captured Qt WASAPI probe shutdown. Parent post-process/130-scenario checks remain unaccepted, not a130/130 pass. No audio/deadline/assertion bypass, cache fallback/authority change or preview overwrite. Remaining menus, mentions, full desktop/service, mobile3 and Wallet4 continue.
