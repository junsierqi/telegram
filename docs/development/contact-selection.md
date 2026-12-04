# Contact selection removal

Telegram Desktop 7.4.4's `boxes/contacts_box.cpp` selects contacts and submits a
confirmed vector removal. The project service provides `contact_remove_many`
with a `target_user_ids` array and the existing `contact_list_response` shape.
The authenticated session determines the owner; a request cannot name another
contact-list owner. The original single-contact `contact_remove` semantics,
including its missing-contact error, remain unchanged.

The selection contains 1 to 10,000 IDs, each 1 to 128 characters. Non-string,
empty, control/surrogate-containing and outer-whitespace IDs are rejected with
`invalid_contact_selection` before state or privacy lookups. Duplicate IDs are
normalized while preserving their first occurrence. Validation rejects the
whole malformed selection rather than silently dropping invalid entries.

The service removes selected IDs from the owner's directed contact list and
their private alias/note maps with one existing atomic save. Save failure rolls
all three maps back. Other owners' data is unaffected. Already absent IDs,
including syntactically valid unknown users, are successful no-ops. A clean
replay does not write again, so repeating after a lost acknowledgement or
service restart returns the current list without recreating contact data.

Existing presence and profile-photo/bio visibility refresh runs for affected
known peers after successful commit. This does not introduce a contact-list
push protocol or claim cross-device list synchronization. Existing JSON,
SQLite and PostgreSQL contact/alias/note mappings require no schema changes;
live PostgreSQL acceptance requires a configured service.

The Qt-free `client_core` exposes `ChatBackend::remove_contacts` with an explicit
unsupported-provider default. The control-plane adapter submits one batch, validates
the complete authoritative response and rejects wrong actors, malformed rows,
duplicate IDs, selected survivors and malformed rich notes. It does not implement
atomicity by looping the legacy single-contact call. The desktop preview backend
implements an explicit in-memory fixture; it is not a durable service.

The Contacts page uses the reference Select context action, Ctrl-click entry,
multiple selection, selected-count title and Delete/Cancel footer. Selection does
not open a chat. Search preserves hidden selected contacts. Confirmation Cancel
preserves the draft selection; selection Cancel leaves the service untouched.
Confirmed submission disables duplicate sends. A service error retains the
selection for retry, and successful acknowledgement renders the returned list
while preserving the search. Dialog/provider/generation/account guards prevent
late callbacks from modifying a different session or destroyed page. Profile
actions retain contact editing and sharing; they are not extra Contacts row-menu
entries in the reference.

Validation entry points:

- `validate_contact_batch.py`: real service batch, rollback, authorization,
  persistence, concurrency, replay and restarted-service scenarios.
- `validate_contact_selection_sdk.py`: actual Qt-free SDK, strict response
  validation, lost committed reply and process restart against JSON/SQLite.
- `contact_selection_widget_test`: native Qt mouse/keyboard, drag, hidden IDs,
  removal and destruction boundaries; this is a component test, not service proof.
- `validate_desktop_contact_selection.py`: actual native drawer/page events
  against an owned TCP/SQLite service, normal/failure/retry/close/stale-context
  paths, both themes, with explicit injected save failure and response delay.
- `validate_desktop_ui_workflows.py`: overall real-service regression, including
  contact-note persistence and the actual profile sharing action.

These checks cover this selection workflow. Cross-device contact-list pushes,
separate chat windows and the final complete Contacts layout audit remain tracked
follow-ups; they must not be inferred from batch acceptance. Live PostgreSQL and
external official-network behavior are not claimed by local fixture tests.
