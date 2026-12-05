# Archive windows

The desktop supports a separate archive for the active account. Ctrl+Archive opens or reuses it; an ordinary Archive action activates an already open separate archive. Without an open separate archive, the ordinary action keeps the existing main-window folder navigation.

The primary DesktopWindow owns authentication, the backend connection, account cache, tray, incoming-call and notification controllers. The archive explicitly forks the same canonical ChatStore account data, retaining its own selected peer and composer. It neither logs in again nor loads/writes a second account cache. Pushes mutate the canonical model once; both views refresh from that data. Notification read visibility includes the archive.

Closing the archive hides its visible window and retains one private view for pending asynchronous operations. This allows a send acknowledgement to finish after close without dropping the pending intent or disconnecting the primary. A later Ctrl+Archive reuses the retained view. A closed retained view does not intercept an ordinary archive action. Owner replacement and sign-out invalidate, clear and delete that private view before the account can change. Global account/settings/security actions route to the primary. Outgoing calls also use the primary call owner while retaining the initiating archive peer context; the primary selection is not changed. Connection fields come from the live owner rather than startup arguments.

## Verification

`scripts/validate_archive_windows.py` runs the native executable against an owned TCP/SQLite Python service. It exercises folder navigation, reuse, independent selection and shared storage, a real composer send with a delayed acknowledgement after close, a remote production-protocol push, continued primary messaging, the single durable cache owner and real account replacement/sign-out invalidation. Remote-push capture waits for the corresponding timeline message row, not merely canonical model arrival. An independent SQLite reload verifies all three messages exactly once. Actual working-tree and full-index builds must be checked separately. Keep the user's preview executable untouched.

## Remaining acceptance

This increment covers the active account. Pinned Telegram Desktop 7.4.4 retains separate account windows when the main account changes and presents a lock layer. The current client disconnects the old active account on switching; its archive is invalidated. Its existing primary lock flow closes owned secondary windows. Those lifetime/presentation differences remain required follow-up work; this is not complete separate-window or desktop UI acceptance. Archive-specific call/media and notification interaction still need dedicated real multiwindow acceptance beyond the existing primary-window regression. Other auxiliary push-driven pages, whole-page themes/DPI, mobile stage three and Wallet stage four remain in the overall acceptance queue.
