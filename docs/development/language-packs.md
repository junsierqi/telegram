# Language publication and portable client resources

## Language picker source keys and compatibility

The real picker title and manual guest entry prefer `lng_languages`, the key
used by the pinned Telegram Desktop 7.4.4 LanguageBox. The picker search
placeholder and accessible name use `lng_participant_filter`. The Settings row
keeps its distinct `lng_settings_language` key.

Older project catalogues that omit `lng_languages` keep their existing
`lng_settings_language` caption. Canonical selected/base lookup runs first;
the legacy caption is only the fallback when the canonical key is unavailable
through that chain. An explicitly empty canonical value stays empty. Missing
search resources retain original English. This presentation fallback does not
rename service fields or change publication/authentication policy.

Acceptance uses different canonical and Settings fixture values, actual
translated search text/glyphs, and a named old-key-only no-seed CLI/native
replacement path in both JSON and SQLite. Runtime evidence belongs to the ledger;
full introduction copy/suggested switching and complete translations remain open.

## Language selection before sign-in

The real primary login page provides a Language link. It uses the displayed
server host/port and existing provider/TLS/trust settings, with a separate
unauthenticated backend on the existing request worker. Directory and current
full selected/base packs use the explicit public APIs; private account APIs and
authenticated difference updates retain their existing contracts. Account,
generation, active-dialog and configured-publisher guards prevent stale results
from publishing a choice. Device-local cache publication and restart retain
their atomic save and rollback behavior.

Public publication is closed by default. Operators opt in each language code,
including its complete base chain. No account or session is created for language
selection. Native acceptance starts without credentials or a language cache,
clicks the actual guest link, observes a real replacement process and reopens
owned JSON/SQLite service data to check zero users and sessions. Held-response
close, generation and endpoint-change controls complement the existing private
language matrix. Current build/runtime/render evidence is recorded in the ledger;
this does not establish complete translations or introduction-page parity.

## Bundled Han font fallback

The desktop embeds the unchanged static Noto Sans CJK SC Regular font from
Noto CJK Sans 2.004, commit `523d033d6cb47f4a80c58a35753646f5c3608a78`.
The original OFL license, Adobe copyright and pinned hashes accompany the font
under `assets/localization/fonts`. Registration runs with the existing native
font initializer. Qt 6.8 and later use the application Han script fallback API;
the existing older Qt source baseline remains compilable through a version guard.
The four canonical Open Sans assets and primary Latin family retain their contract.

This supplies application resources without installing system fonts. It addresses
the actual Windows CI title missing-glyph failure observed at commit 8d6ed76;
Linux and both macOS architectures rendered those language fixtures successfully.
The native tags check verifies embedded bytes, license, provenance, actual family
and required Chinese glyphs separately from the existing shaped UI glyph probes
and Latin-only missing-font controls. Current application builds, raw light/dark
renders and new exact-head hosted Windows feedback are required for acceptance.
This regular font does not establish all regional forms, weights or complete
translations. Fresh-install language selection and automatic refresh remain open.

TASK-441 adds a Qt independent `format_language_text` helper for owned plain text.
The canonical original template defines allowed ASCII letter/digit/underscore tags.
All original arguments must be supplied; translated text may omit tags but cannot
introduce unknown or repeated tags. UTF-8 and string/output bounds are checked.
Inserted values are copied once and are never interpreted as further placeholders.
An explicit empty translation stays empty. The desktop formatting lookup tries the
admitted selected/base chain, skipping invalid templates, then the canonical original,
without modifying
the publication or cache. Existing raw text lookups remain compatible.

Business next-day and date/time presentation use this helper, including plain month
labels, while retaining their existing locale, calendar and public function contracts.
The maintained native `tags` scenario uses an explicit trusted catalogue and entitled
owned test account to inspect real Away date rows after actual language restart.
Build, runtime and rendered evidence are recorded in the task ledger. Plural selection,
other tag consumers, full key coverage, curated translations, bootstrap and automatic
refresh remain required work; this addition does not complete either delivery stage.

The Python service publishes configured full language snapshots through authenticated
`languages_get_request` and `language_pack_get_request` requests. See
[`server/README.md`](../../server/README.md) for the publication file and startup option.
An unconfigured service returns an empty directory; it does not advertise translations.
Account authority and session validation remain in the service.

`ChatBackend::available_languages()` and `ChatBackend::language_pack(code)` are optional
provider operations. Unsupported providers return `unsupported_provider`. The control
plane implementation checks the response type, actor and session before exposing typed
data. Malformed replies return `bad_response` without partially populated results.
Unknown resource keys are retained. The shared JSON parser keeps its existing policy.

`client/src/localization/language_pack.h` contains the Qt independent resource model.
`LanguagePackSet::apply_full()` validates all supplied packs and their base graph before
replacing the current set. Versions must be positive signed 32-bit integers. Older
versions and conflicting content at the same version are rejected. Replacement removes
keys omitted from the new full snapshot. Invalid updates leave the prior set intact.

Lookup returns an owned optional string: an explicit empty translation is present;
a missing key follows the base chain and then returns absence for the caller's original
English fallback. Reset restores the default `en` identity with no published resources.
The model validates UTF-8, resource keys, metadata and bounded sizes. It owns no Qt
objects, account permissions, filesystem cache or publisher identity. Its caller must
isolate resources from different publishers rather than merge their version histories.

Build `language_pack_sdk_test` from the normal project or independently with
`cmake -S client/core -B <separate-build-directory>`. Run it without arguments for model
and optional-provider checks. The optional SDK check is:

```text
python scripts/validate_language_packs.py --evidence-dir <new-directory> --binary <built-language_pack_sdk_test>
```

This drives that actual executable against the Python TCP service. Omit the optional
executable for pure Python sweeps. The checker distinguishes actual healthy traffic
from named malformed reply fixtures and records each case separately.

The desktop layer adds `NativeLanguageResources` and a bounded
`language-resources.json` in the application's local data directory. It stores one
device-local interface choice, its originating publication identity and complete base
chain, without account credentials or a service-side language preference. Publication
identity includes the active connection's provider, canonical address, transport and
TLS trust settings. Different publications start independent model version histories.
The current local choice can remain available across accounts and while offline.

The production Language page reads the actual service directory and full snapshots.
Original English is always available; an unconfigured publication does not become a
static list of supported translations. A previously selected cached language is marked
as local when absent from the directory. Search and pointer/keyboard navigation keep
the native two-line rows. Message translation remains a separate unsupported capability.
The static nine-language reference page is restricted to explicit preview/capture flows.

Downloads check full metadata against the directory and preserve the current choice
on failure. Provider, actor, session, generation and modal lifetime guard callbacks.
Closing a page cancels the remaining base-chain reads; owned workers drain before
desktop teardown. A source-style confirmation precedes atomic `QSaveFile` publication
and actual process restart. A failed launch restores the previous memory/file snapshot;
restoration errors are reported explicitly. Startup loads validated cached resources
before widget creation, including before authentication.

Explicit known source keys now feed Language/Settings and existing Premium/Business
label helpers and keyed presentation paths. Logical action identifiers and user content
retain their original meaning. Missing keys use original English; empty values remain
intentional. This is partial source-key coverage, not a general text-matching translator.

Build `language_resources_test` for desktop cache/model functional checks. The maintained
`validate_desktop_language_packs.py` accepts the normal desktop and cache-test executables,
an explicit Qt directory, and a new evidence directory. Its success paths run the actual
main CLI with JSON/SQLite and observe a separately launched application restoring the
cache into real widgets. Named failure paths use the production factory and controlled
responses/gates. Child process identity and cleanup are scoped to the owned fixture.
Windows records the replacement's actual exit status; detached POSIX status may be
unavailable and is reported separately. Test translations are not shipped language packs.
The Windows offscreen check explicitly exposes the system font directory for script
fallback. String equality alone cannot establish readable glyphs; rendered captures
are reviewed separately, and font availability on other platforms remains part of
their own acceptance.

Each published pack may include an optional `history` array of complete older pack
objects with the same language code. Historical objects have the existing metadata
and `strings` fields, unique older positive versions, and no nested history. There are
at most 64 historical versions per pack; the existing 8MiB publication bound includes
all historical resources. Omitting history preserves the original source format.
The directory and full-pack responses continue to expose current resources only.

Authenticated `language_pack_difference_request` accepts exactly `language_code` and
`from_version`. Its `language_pack_difference` response carries current `language`
metadata, the requested `from_version`, a boolean `full`, changed `strings`, and a
`deleted` list. Compatible trusted history produces sparse changes and deletions.
An exact current version produces an empty difference. Unknown history or changed
metadata produces an explicit full replacement with no deletions. Future versions
are rejected. An empty string remains a translation; a deleted override restores
base-language or original fallback. Response values are independent owned copies.

The Qt independent difference model checks baseline versions, metadata, resource
bounds and deletion conflicts before constructing a replacement pack. The desktop
compares every selected/base descriptor before treating a selected language as current.
Same-origin cached packs use the optional difference SDK; only explicit unsupported
provider responses fall back to the existing full API. Directory metadata and scope
checks precede whole-chain admission and atomic cache publication/restart. Old caches
and original English remain usable without history or difference support. Updates are
currently requested from the Language page; automatic background refresh remains open.

The maintained checks include actual old/new main CLI processes with JSON/SQLite
session recovery, typed sparse/deletion/full/current/error SDK cases, and native
selected/base updates with real process replacement. Healthy native update cases use
the production TCP factory with an operation witness; original language-switch cases
use main CLI. Fault cases explicitly record their injected responses. Runtime results
and render review remain required in the task ledger before acceptance.

Curated translated availability, remaining literal source-key bindings, full plural/tag
rendering, automatic refresh and full introduction/suggested-language behavior still require development
and acceptance. Complete A-11 and the first two delivery stages remain open; task runtime
evidence and limitations belong to the development ledger.

## Original-English return from a cached-language login

The primary guest introduction keeps the existing manual Language entry. When a
valid non-English cache is active, an adjacent `Continue in English` action uses
the original `lng_switch_to_this` caption from pinned 7.4.4. The shared row keeps
its 20px height and existing intro link styling. Default English, secondary login
and preview/capture routes retain their current behavior.

The action requires the visible current login and an explicit restart confirmation.
Owner, account/provider generation and unchanged local resources are checked again
after the nested confirmation. The existing default model, atomic cache save,
actual process replacement and launch-failure rollback are reused. English is a
local bundled fallback; this action creates no account preference or new API and
does not require a language download. Hidden, closed, covered or stale owners,
cancel and persistence/launch failures retain the old choice.

Owned acceptance obtains the prior cache from real public no-seed CLI responses,
then checks both JSON/SQLite services remain empty of accounts/sessions. The seven
new frontend/replacement cases supplement every original language scenario; fault
controls are distinct from healthy actual replacement. Runtime/render results
belong to the ledger. Full intro/suggestion/automatic refresh and complete language
coverage remain open, as do both delivery stages.


## Provider-suggested language at the primary login

`--suggested-language-code` (or `TELEGRAM_SUGGESTED_LANGUAGE_CODE`) is an optional
operator hint, empty by default. A non-English hint must refer to an actual
published pack. Default English produces no hint. The public subset keeps a hint
only when that language and its required base chain are explicitly public; a
private pack cannot leak its code or switch caption through this route.

`public_language_suggestion_get_request` is a separate, empty-payload, anonymous
read. It returns the existing `public_languages` shape with optional
`language_suggestion` (`language_code`, `switch_text`) derived from the actual
pack's `lng_switch_to_this`. Missing/empty source captions yield no suggestion.
Existing manual directory/full-pack methods retain their names, payloads and
authorization. The typed Core admits only a descriptor already in the validated
directory and a string accepted by the existing resource bounds/UTF-8 rules.
Older or unconfigured providers simply leave the manual Language entry available.

The primary English guest intro may show the actual suggested caption next to
the manual Language link. There is no OS-locale guess, fabricated catalogue,
automatic language choice or account preference. A non-English cached interface
continues to show original `Continue in English` first. Secondary and explicit
preview/capture logins retain their previous behavior.

A separate Qt controller owns background discovery and click-driven public pack
loading through the existing request context and full/base-chain admission.
Provider/publisher, TLS settings, host/port, account generation, local snapshot,
request epoch, active owner and lifetime guard each completion. Modal activation
callbacks are copied before entering nested confirmation. Closing/replacing a
scope invalidates old responses; shutdown drains the owned work. Background
failure leaves manual selection usable. A requested-load error is visible.

Only an explicit current-owner bilingual confirmation reaches the established
atomic cache save and actual process replacement. Save/launch failure and stale
or cancelled confirmation preserve the prior resources. Long button captions
are elided within the existing 20px row, with full accessible name and tooltip.

Maintained service/SDK checks cover optional/public/private/default metadata,
empty guest identity, malformed/legacy replies and actual no-seed CLI option/env
and distinct-process restart with JSON/SQLite. Fourteen native scenarios extend
every original language case, including real replacement, manual fallback,
English precedence, held-response closure, covered/stale/config-changed owners
and save/launch rollback. Catalogue text is owned test data, not shipped language
support. Actual build/runtime and render evidence belongs to the task ledger.
Automatic background pack updates, remaining source-key bindings/translations,
full introduction/layout/platform/physical/installed and stages1/2 acceptance
remain separate; payment, mobile3 and Wallet4 retain their deferred order.


## Speakers and Camera source-key consumers

The actual media settings page, section/device captions, inherited-device label,
call-authorization caption and device-picker Default/Unavailable/OK prefer their
fourteen exact pinned7.4.4 keys. Existing selected/base/original lookup and explicit
empty values retain their meanings. Device names remain original metadata; IDs,
local preferences, permission requests and media/call authority are unchanged.
The existing default-device name helper also serves existing call device views.

Four named language scenarios use current resources, actual authenticated
Core/Python publication, atomic cache and real replacement processes before
opening the actual page. Device models, microphone levels and camera frames are
explicit isolated fixtures; no physical capture, system sound page or volume
change is performed. Checks cover selected/base/missing/empty resources, real
picker captions/glyphs, stable selected IDs, disconnect/reconnect, original names
and mnemonic escaping, overrides, unchanged language cache and local reopen.
All prior language cases, assertions and deadlines remain. Runtime builds,
affected original light/dark captures and actual/candidate results belong to the
ledger. This is bounded source-key coverage, not complete translation, hardware,
full page/reference, physical high-DPI, installed/platform or either stage acceptance.

### Notifications source captions

The main Notifications and Sounds page uses the existing admitted selected/base/original
resource lookup for its 15 source captions from Telegram Desktop 7.4.4. Persistent
preference keys, control identifiers and production capability guards keep their existing
identities. Category and child-dialog captions remain separate work.

The `notifications`, `notifications-base`, `notifications-fallback` and
`notifications-empty` desktop language cases publish distinct owned test strings through
the real Python service, replace the actual desktop process and inspect the resulting
page. They create a real service folder to reveal the conditional folder-counter caption,
check the original empty-folder guard, source captions and toggle accessibility, exercise
the unchanged unread-count preference across reopening, and retain the admitted cache.
No system volume or physical notification integration is changed or accepted. Platforms
without the existing volume capability omit that control and report this explicitly.
