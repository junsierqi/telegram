# Portable core and account integration checks

`client_core` is a static C++ library independent of Qt and platform UI. Its
portable preference/read tests run as ordinary executables. The account-session
SDK validator owns a loopback TCP server and a temporary SQLite database and
removes that fixture after execution. It uses the production SDK and service;
no running desktop application or external database is needed.

From the repository root on Windows, with MSVC available:

```powershell
cmake -S . -B build-core-checks -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE
cmake --build build-core-checks --config Release --target conversation_preferences_test read_acknowledgement_queue_test snapshot_read_state_test account_session_test
./build-core-checks/client/src/core/Release/conversation_preferences_test.exe
./build-core-checks/client/src/core/Release/read_acknowledgement_queue_test.exe
./build-core-checks/client/src/core/Release/snapshot_read_state_test.exe
python scripts/validate_account_session.py --binary build-core-checks/client/src/core/Release/account_session_test.exe
```

Linux uses the same targets with a single-configuration generator:

```sh
cmake -S . -B build-core-checks -GNinja -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=TRUE
cmake --build build-core-checks --target conversation_preferences_test read_acknowledgement_queue_test snapshot_read_state_test account_session_test
./build-core-checks/client/src/core/conversation_preferences_test
./build-core-checks/client/src/core/read_acknowledgement_queue_test
./build-core-checks/client/src/core/snapshot_read_state_test
python scripts/validate_account_session.py --binary build-core-checks/client/src/core/account_session_test
```

The existing Linux portable and Windows CI jobs build these four targets and run
the three pure units directly. Their validator sweep discovers the account SDK
executable through `BINARY_ARGUMENTS`, then invokes the owned integration validator
once. A sweep without a built executable reports `SKIP_NO_BINARY`; an explicitly
provided missing binary is an error. The SDK process must finish successfully
within 90 seconds; its failure or timeout fails the validator.

`validate_account_session.py` exercises actual SDK/Core accepted identities,
inactive delivery and unread state, credential/scope isolation, retirement, old
read/preference acknowledgements, private preference pushes and missed sync.
`validate_conversation_preferences.py` is also discovered by the ordinary Python
validator sweep and separately checks durable service preference transactions.

Local checks verify current source and an isolated full-index candidate. They do
not establish successful hosted GitHub/Linux execution, full desktop visual
acceptance, PostgreSQL deployment, native mobile functionality or Wallet. These
remain separately recorded acceptance surfaces.

## Chat-folder membership rules

`folders/chat_folder_membership` is part of static Qt-free `client_core` and uses
the existing folder model. `chat_folder_membership_test` checks explicit/excluded
priority, rule-based add/remove, read/archive/mute filters, final distinct member,
unknown metadata, explicit local legacy all and immutable intent snapshots.

```powershell
cmake --build build-core-checks --config Release --target chat_folder_membership_test
& .\build-core-checks\client\src\core\Release\chat_folder_membership_test.exe
```

```sh
cmake --build build-core-checks --target chat_folder_membership_test
./build-core-checks/client/src/core/chat_folder_membership_test
```

The existing Linux portable and Windows jobs also build and run this target.
These commands use the root build configured above; a standalone `-S client/core`
build exposes the same target directly under its own build output directory.
Pure rule checks grant no account permission and do not replace real native menu,
typed SDK, service/private durability and restart checks in [chat folders](chat-folders.md).


## Effective peer notification policy

`notifications/notification_policy` belongs to static Qt-free `client_core`.
`notification_policy_test` checks known and missing metadata, category defaults,
explicit peer unmute, finite deadlines and expiry, legacy negative scalar values,
independent peers and the separation of account-wide delivery from peer mute.
Build and run it alongside the existing portable targets in either the root
NoQt configuration or a standalone `-S client/core` configuration.

The Linux/Windows portable CI commands include this target. Running
`python scripts/validate_notification_rules.py --binary <notification_rules_test>`
also exercises actual SDK mute/rule/reset/private-push operations with Python
JSON and SQLite reload. The pure module grants no permission and owns no durable
service data. Native window lifetimes and full-page parity remain UI acceptance.

## Retained notification metadata and unread badges

`AccountSession` owns identity/scope/revision-guarded notification snapshots and
private rules pushes. Desktop tray/title/Archive counts reuse effective peer mute
policy for active and retained accounts, including cold recovery and local expiry.
See [notification rules](notification-rules.md#retained-account-notification-policy)
for ownership, negative fixtures and acceptance boundaries. The actual account SDK
and retained desktop `badge-policy` scenario exercise this feature; physical shell
appearance and the remaining overall desktop/service/mobile/Wallet work stay open.
