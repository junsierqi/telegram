# Independent chat views over shared account data

ChatStore remains a Qt-free value model in the static client_core library.
Ordinary copy construction and assignment produce independent snapshots. An
explicit fork_view() opts into shared canonical account data and starts with no
selected conversation and inactive read visibility. Move assignment remains
nonthrow; move construction retains the standard library's allocation/exception
behavior. Fork allocates its owner before transferring canonical data. A moved-from
store remains safe to clear or reuse. Promotion invalidates borrowed container
views, as other mutations do; message storage moves without copying history.

The shared data contains account scope/user, conversations/messages, deletion
tombstones and pending-message ID allocation. Selected conversation and read
activity remain local to each view. A successful cache decode replaces account
data contents in place, preserving existing forks and updating only the loading
view's selection. Rejected input changes neither view. The cache format and
protocol names are unchanged. The optional Qt cache adapter finishes checked
device reads before calling the atomic Core decoder directly; it does not copy
and value-replace the entire model. Explicit ordinary value assignment replaces and
detaches the assigned view; it does not rebind other existing views.

As before, adapters serialize access and mutations invalidate borrowed views.
Sharing is an ownership contract, not a thread-safety or permission mechanism.
Mutations use the invoking view's read context. Native frontend integration must
apply read-sensitive updates through the active readable view, or reconcile all
active readers before publishing cache/tray/notifications and read ACKs. The
model does not contain a platform-window visibility registry.

Python retains service permissions and durable authority. The frontend must own
one provider/session and one account cache writer, close or invalidate secondary
windows before replacing the account owner, and reject stale callbacks after
account transitions. A view can retain model data beyond another view's lifetime;
that alone does not keep an authenticated network session alive.

This primitive does not implement native archive windows. Required next work is
an account-owned window registry and view lifecycle, source-compatible archive
create/reuse/Back routing, independent history/composer, one tray/notification/
call/auth/heartbeat owner, child close without disconnecting the primary, and
account switch/sign-out/lock invalidation. Test real send and incoming push in
both windows, including incoming messages while the secondary is active and the
primary selects another peer. Do not accept windows from model tests alone.

Portable tests cover shared history reference identity, independent selection/
read policy, cross-view pending/ACK/edit/delete, global local IDs, independent
snapshots and assignment, moves and original-view destruction, valid/rejected
cache loads, deletion protection and account-scope reset. Existing SDK/Python/
SQLite/outbox recovery and all frontend consumers require separate regression.
