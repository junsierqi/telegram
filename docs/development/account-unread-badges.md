# Account unread badges

The desktop drawer projects the existing authenticated account models. Python
owns conversation unread counts, private manual marks, read markers and
notification rules. The static Qt-free `client_core` retains and orders these
models; the desktop only aggregates and paints their accepted state.

The fixed reference is Telegram Desktop 7.4.4, `window_main_menu.cpp`
`ToggleAccountsButton` and `settings_information.cpp` `Settings::Badge`.
The collapsed toggle excludes the active provider and hides a zero or all-muted
other-account badge. Expanded other-account rows show their ordinary unread
count, using the muted palette when appropriate. The active account row has no
unread badge (`MakeAccountButton` passes `hasUnread = !active`). Expanding hides the aggregate
badge. Account keys, rather than display names, bind retained runtime data to
rows. Saved credentials without an authenticated owning runtime provide no
invented count.

Tray and drawer share the same per-conversation mute classification and unread
aggregation. The existing include-muted and count-messages preferences apply;
a marked-only chat contributes one. Unknown notification policy remains muted.
Pushes, accepted reads, rules changes and the existing timer update an open
drawer, including timed mute expiry. No top-level popup is recreated to refresh
the badge. The header reserves measured badge space and preserves full names
separately from elided presentation.

The source uses an 18-pixel badge with an 11-pixel bold font. The collapsed badge
ends 48 pixels from the right and begins at y=11 in the 50-pixel toggle. Its name
reserve is 42 pixels plus 12 pixels and badge width when visible. Counts remain
plain below 10000 and truncate to decimal K/M/B above that threshold. Unsigned
saturated aggregates remain representable.

## Remaining service requirement

This ordinary unread presentation does **not** complete source mention parity.
`Data::Session::unreadWithMentionsBadge()` also incorporates viewer-specific
unread mentions. The current service and portable conversation model do not
have that durable projection. A subsequent vertical feature must define target
and mention-read semantics, preserve account privacy, implement persistence and
typed transport/store handling, then connect notification and drawer consumers.
It must not infer authoritative mentions from the loaded message tail, reinterpret
manual marks, or unmute a peer to simulate an exception. Ordinary unread inputs
already supported by the service do not require another badge endpoint.

## Verification entry points

`validate_desktop_account_runtime.py` cases `badge`, `badge-policy` and
`remote-read` exercise real TCP/SQLite account ownership and native drawer
controls. The probe retains collapsed and expanded frames, checks dynamic header
bounds and account-key ownership, and keeps the same open drawer across actual
pushes and policy/read changes. Numeric limit examples are fixture-only.
`switch` and the original overall desktop/native-audio workflow remain regression
checks. Service regressions are `validate_conversation_unread_state.py` and
`validate_conversation_unread_mark.py`.

Process completion, workflow assertions and durable readback are separate
acceptance facts. A native audio/WASAPI exit timeout is not a successful process
even if UI operations finished. Full desktop pixel parity, unread mentions,
PostgreSQL runtime, physical device acceptance, native mobile clients and Wallet
remain separate work.


TASK-239 verification: actual Qt 6.11.3 full working-tree executable and four related units passed; an isolated candidate independently compiled the full Root translation unit and both other modified desktop translation units. Five actual TCP/SQLite native scenarios passed: light/dark ordinary badges, light mute policy/expiry, dark other-device read and light account switch. Cold restart recovery is specifically covered by badge-policy and switch, not every scenario. New native checks cover current-account unread exclusion, live open-drawer updates and header reserves; numeric extremes and long-name label injection are fixture-only, with the label restored before screenshots. Light/dark and muted/current-account frames were inspected. Both existing service unread regressions passed, including JSON/SQLite manual marks. Overall regression remains unaccepted: initial native operations completed but original300s exit failed in Qt WASAPI; the unchanged retry exposed a real peer-profile avatar rendering race. TASK-240 must repair cache-to-profile invalidation and rerun affected/overall checks. This is not an all130 pass or an external-only failure. The protected preview remained unchanged. No independent candidate executable, full source pixel parity, unread-mention, PostgreSQL/hardware/mobile/Wallet acceptance or prior intermittent Qt/WASAPI root-cause fix is claimed.
