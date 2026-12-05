# Settings search

The desktop settings index follows the matching/ranking algorithm in the pinned
Telegram Desktop 7.4.4 settings/settings_search.cpp. It uses the existing
QtCore text/search_words tokenizer; the shared all-word predicate used by other
surfaces remains unchanged.

Each query word must have an initial-letter pool. The smallest pool supplies
candidates, with ties retaining the first query word. Candidates matching at least
one word prefix are ranked by matched query-word count descending, registered
section depth ascending, then title ascending. Duplicate query words retain their
weight. Equal complete rank keys retain registration order. Interior substrings
do not match. Queries with no normalized words show recent entry IDs.

The existing desktop vocabulary explicitly retains breadcrumb aliases. Current
root settings/help buttons have depth1, controls within a settings page depth2,
and Clear Local Cache within Storage Usage depth3. Display breadcrumb separators
are not a section hierarchy: Delete my account remains within Privacy.
This task does not establish complete upstream vocabulary, FAQ or deep-link
coverage, nor full-page pixel parity.

The index is a desktop QtCore target, outside Qt-free client_core. It owns only
immutable presentation words and returns registry ordinals. Existing guarded
actions retain provider/generation/actor/scope checks and locate controls without
toggling them. Real project Email uses the existing owner editor; private address
values never enter the index or scoped recent IDs. Python authority is unchanged.

Algorithm fixtures cover prefix boundaries, smallest-pool/partial semantics,
missing initials, ranking/ties, repeated words, Unicode and punctuation. Native
interaction checks retain keyboard/Back, recents, destructive-action avoidance
and stale account rejection; real Email search also runs through the actual
SDK/TCP/Python account workflow. Fixture evidence does not accept backend features.
