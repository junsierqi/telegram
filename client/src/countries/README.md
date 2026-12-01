# Shared frontend country data

`countries.inc` is the unchanged QtCore initializer data derived from the
pinned Telegram Desktop fallback country list. It supplies names, ISO codes
and calling codes; it is neither a Widgets page nor server authorization data.

Source commit, selection rules, GPL-3.0-or-later attribution and SHA256 remain
in the native source catalog at
`client/src/app_desktop/assets/native/manifest.json` and its `NOTICE.md`.
The logical catalog identifier remains `countries.inc` for reproducibility.
Desktop consumes the table at compile time. A mobile frontend may reuse the
data through its own QtCore bridge; mobile UI/service validation is separate.
