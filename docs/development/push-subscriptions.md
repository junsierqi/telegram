# Provider push subscriptions

`client_core` provides `ChatBackend::subscribe_push` alongside the existing replacing
`set_push_handler`. Providers without fanout return an empty token. The project SDK
accepts subscriptions only while connected with an authenticated identity bound
in that connection. Reconnecting does not trust retained identity fields;
authentication must bind the connection again before subscribing.

Keep the move-only `PushSubscription` alive for the receiving view. Destruction,
`reset`, assignment over a token, account/session rebind, or provider disconnect
cancels that subscription. Tokens may safely outlive their provider. An empty or
invalidated token converts to false. Token validity describes registration
ownership, not network/server health. The legacy handler remains independent and
keeps its existing replacement semantics.

Callbacks run on the existing SDK dispatcher after existing event parsing and
validation. Each subscription also checks the envelope session against its captured
authenticated session, so an old queued frame cannot enter a newly bound listener. They must queue UI work and blocking RPCs, and retain the existing
weak receiver/account-generation guards. Do not disconnect/destroy the SDK from
its own dispatcher callback. A listener exception is contained so other listeners
still receive the event; legacy callback behavior is unchanged.

Cancellation does not wait for an already admitted callback to finish. A snapshot
entry is checked immediately before invocation; canceling a later entry from an
earlier callback suppresses it. Adding a listener during dispatch affects later
events. Registry operations are synchronized; operations on the same token object
must be owned/synchronized by its caller. User callbacks and their destructors are
never invoked under the registry mutex. No global bus, UI dependency, protocol
field or Python permission/persistence change is introduced.

This is a prerequisite for multiple independently owned views. It does not accept
separate archive windows, shared view caches, or the remaining desktop/service,
native mobile, and Wallet work.
