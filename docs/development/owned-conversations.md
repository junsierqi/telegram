# Drawer creator lists

The New Group and New Channel rows keep their normal creation action. Their right-click
menus expose My Groups and My Channels, matching Telegram Desktop 7.4.4
`window_main_menu_helpers.cpp::AddMyChannelsBox` at reference commit
`bf4f714036f21c750d535dab199c811b3f9bfdd4`.

The lists project the current account's synchronized `ChatStore` conversations. They
include supported group/supergroup or channel peers only when the current user is a
participant with the server-supplied `owner` role. Administrators and ordinary members
are excluded. This is a local view of existing shared data, not a second permissions
system or directory API. Python retains authority over ownership, access and persistence.

Selection rechecks the provider, account, generation, account scope, peer kind, membership
and owner role. Closing the list leaves the active conversation unchanged. An unknown
account shows an unavailable sign-in state rather than a successful empty collection.
Existing cached metadata may be used offline, as with the reference's local enumeration;
it is not a promise of a globally fresh directory. The existing service still checks
permissions on subsequent operations.

The desktop workflow smoke exercises actual context events, menu actions and row mouse
events using real C++ SDK/Python-created group and channel peers. Declared local metadata
fixtures cover stale context, lost ownership/membership and an administrator-only empty
list. Both isolated commit candidate and actual working tree must pass independently.

Remaining reference branches include inaccessible legacy basic groups, community-specific
exclusions and the remote empty-state animated sticker. Those types/media are not
currently supplied by the project protocol. This slice does not complete the full drawer
or visual round. Archive separate windows remain required independently; Wallet is stage4.
