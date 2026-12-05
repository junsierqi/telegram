# Public user names in conversations

The Python service projects `UserRecord.public_display_name` into authenticated
conversation snapshots as `user_display_names`. Current participants and visible,
ordinary, nondeleted historical authors are included. Hidden-only former authors,
unrelated conversations, scheduled-only authors, contact aliases and credential
fields are excluded. The existing public phone-name sanitation remains in force.
Common fanout descriptors are projected again for each recipient.

`client_core` retains this optional map in canonical conversation data shared by
independent views and in the existing account cache. `user_names_version` records
the accepted conversation metadata version for names separately. A names-only push
does not acknowledge other missed message changes. Older name snapshots cannot
replace newer names, including across an incremental full-history replacement.
Missing fields from an older service remain compatible; names are then unknown or
last known rather than fabricated.

Profile rename validates under the existing Auth credential lock, enters the Chat
membership/delivery and persistence guards, assigns the name, marks related peer
metadata and saves once. Failure restores name and metadata together. Descriptor
reads use the persistence guard. Same-name updates remain no-ops. Successful pushes
are metadata-only with `full_snapshot: false`; missed pushes recover using durable
conversation change history after reconnect or service restart.

The desktop renders canonical public names below actor contact aliases. Validated
owner contact results are mirrored to the same-session archive because an origin
session does not receive its own contact-change push. Authoritative contact removal
clears the retired alias, and older child contact requests are invalidated before
mirroring. Each view keeps its selection/composer, provider and private account
scope. The existing self-profile and preview interfaces remain authoritative.

`validate_user_names.py` verifies production visibility, sanitized fields, no-op and
invalid input, failed-save rollback and concurrent descriptor reads. Its portable
probe covers real SDK data, shared views/cache, stale and malformed optional data,
contact/public-name separation and offline rename recovery across distinct service
processes with independent SQLite reload. The owned archive workflow additionally
checks rendered names on both native windows, real remote rename and alias add/remove.
These checks do not establish a general global identity directory, official protocol,
full desktop/service acceptance or native mobile UI acceptance.

Ordinary real direct-user titles use the same canonical public identity below the
actor's contact alias, so sidebar, chat header and profile agree after rename or
alias removal. Saved Messages, preview peers, other peer kinds, deleted-account
and missing-public-name fallbacks retain their established behavior. The native
workflow opens both real direct profiles at each name/alias step and checks the
rendered header, profile title and archived sidebar row before restoring selection.

The expanded archive folder preview also resolves each peer through the common
title rule. Its accessible description includes the same visible names; collapsed
state keeps its existing description. The native rename/alias/removal workflow
checks this aggregate row alongside the direct title and profile. Summary ordering,
count, unread badge and location preferences are unchanged by this name correction.
