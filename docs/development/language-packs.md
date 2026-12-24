# Language publication and portable client resources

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

This resource prerequisite does not complete the desktop language feature. Native
selection, publisher-scoped disk cache, application and restart recovery, source-key
binding, plural/tag rendering, updates and curated translated availability still need
implementation and acceptance. Test publication strings do not constitute a shipped
translation catalogue. The first two delivery stages remain open.
