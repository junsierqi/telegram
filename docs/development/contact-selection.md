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

This service contract is the first part of the Contacts selection feature.
The Qt-free shared SDK method and actual desktop Select/multiselect/Delete/
Cancel integration are mandatory immediate follow-ups. Service tests alone
do not accept the missing native workflow or full-page visual parity.
