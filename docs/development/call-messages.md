# Structured call messages

The portable `client_core` recognizes optional `call_action` metadata on message responses, synchronized messages, live deliveries and cached messages. It does not infer an action from ordinary message text. Missing, null or malformed metadata leaves the ordinary message usable without a call action. Deletion removes the metadata and stale deliveries cannot restore a tombstoned action. Account changes clear the store as before.

The object contains `call_id`, `kind` (`audio` or `video`), terminal `outcome` (`ended`, `declined`, `canceled` or `missed`) and integer `duration_ms`. Identifiers contain 1–128 ASCII letters, digits, underscores or hyphens. Duration is nonnegative and no greater than the largest exactly representable JSON integer, 9007199254740991. Only `ended` may have nonzero duration. These are our service contract choices, not claims about Telegram's closed backend.

The fixture `call_message_test` exercises production decoding and shared store full/incremental sync, history pages, message results, push delivery, cache compatibility, malformed input, tombstones and account scope. It has no Qt dependency.

Run `call_message_test` without arguments for its portable fixtures. An optional loopback port runs the production project-provider sync and message-result decoders against an owned fixture that injects controlled `call_action` response metadata. This TCP check is fixture evidence; the underlying service still sends ordinary messages. CI builds and runs the portable fixtures on Linux without Qt, Linux desktop, macOS and Windows. Hosted CI execution is a separate verification step.

This is a data prerequisite. Durable creation of a call result and its chat message in one transaction, private/shared deletion consistency, server message links, desktop call cards and exact-message navigation remain pending. The service does not yet emit these actions. The reference Telegram Desktop 7.4.4 `calls/calls_box_controller.cpp` opens a row's newest actual message; opening an arbitrary chat or fabricating a message identifier does not satisfy that behavior. This fixture is not desktop visual or real-service acceptance.
