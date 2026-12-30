"""Immutable operator-published language resources; client language choice stays local."""
from __future__ import annotations

from dataclasses import asdict, dataclass
import json
from pathlib import Path
import re

from ..protocol import ErrorCode, LanguageDescriptor, ServiceError


MAX_CATALOG_BYTES = 8 * 1024 * 1024
MAX_LANGUAGES = 1024
MAX_STRINGS = 32768
MAX_STRING_BYTES = 65536
MAX_HISTORY_VERSIONS = 64
_CODE = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}\Z")
_KEY = re.compile(r"[A-Za-z_][A-Za-z0-9_#]{0,127}\Z")
_METADATA_KEYS = {"language_code", "base_language_code", "plural_code", "name", "native_name", "version"}


def _text_size(value: object) -> int:
    if not isinstance(value, str) or "\0" in value:
        raise ValueError("Language resources require valid UTF-8 strings without NUL.")
    try:
        return len(value.encode("utf-8"))
    except UnicodeError as error:
        raise ValueError("Language resources contain invalid Unicode.") from error


@dataclass(frozen=True, slots=True)
class PublishedLanguagePack:
    language: LanguageDescriptor
    strings: tuple[tuple[str, str], ...]
    history: tuple[PublishedLanguagePack, ...] = ()

    def __post_init__(self) -> None:
        if not isinstance(self.language, LanguageDescriptor):
            raise ValueError("Language publication requires typed metadata.")
        metadata = asdict(self.language)
        for key in ("language_code", "plural_code", "base_language_code"):
            value = metadata[key]
            if key == "base_language_code" and value == "":
                continue
            if not isinstance(value, str) or not _CODE.fullmatch(value):
                raise ValueError("Language publication has an invalid language code.")
        if type(self.language.version) is not int or not 1 <= self.language.version <= 2147483647:
            raise ValueError("Language publication requires a positive 32-bit version.")
        for value in (self.language.name, self.language.native_name):
            if (_text_size(value) > 1024 or not value or value != value.strip()
                    or any(ord(char) < 32 for char in value)):
                raise ValueError("Language publication requires bounded display names.")
        if not isinstance(self.strings, tuple) or len(self.strings) > MAX_STRINGS:
            raise ValueError("Language publication requires a bounded immutable string map.")
        seen = set()
        size = 0
        for item in self.strings:
            if not isinstance(item, tuple) or len(item) != 2:
                raise ValueError("Language publication requires immutable key/value pairs.")
            key, value = item
            if not isinstance(key, str) or not _KEY.fullmatch(key) or key in seen:
                raise ValueError("Language publication has an invalid or duplicate string key.")
            length = _text_size(value)
            if length > MAX_STRING_BYTES:
                raise ValueError("Language resource string exceeds 64KiB.")
            size += len(key) + length
            seen.add(key)
        if size > MAX_CATALOG_BYTES:
            raise ValueError("Language publication exceeds 8MiB.")
        if (not isinstance(self.history, tuple) or len(self.history) > MAX_HISTORY_VERSIONS
                or any(not isinstance(old, PublishedLanguagePack) or old.history
                       or old.language.language_code != self.language.language_code
                       or old.language.version >= self.language.version for old in self.history)):
            raise ValueError("Language history requires bounded, older, unnested publications.")
        if len({old.language.version for old in self.history}) != len(self.history):
            raise ValueError("Duplicate historical language version.")


def _publication_size(pack: PublishedLanguagePack) -> int:
    metadata = sum(_text_size(value) for value in asdict(pack.language).values()
                   if isinstance(value, str))
    return metadata + sum(len(key) + _text_size(value) for key, value in pack.strings)


class LanguagePacksService:
    def __init__(self, packs: tuple[PublishedLanguagePack, ...] = (), *,
                 suggested_language_code: str = "") -> None:
        if (not isinstance(packs, tuple) or len(packs) > MAX_LANGUAGES
                or any(not isinstance(pack, PublishedLanguagePack) for pack in packs)):
            raise ValueError("Use a bounded tuple of typed language publications.")
        self._packs = {pack.language.language_code: pack for pack in packs}
        if len(self._packs) != len(packs):
            raise ValueError("Duplicate language publication code.")
        total = sum(_publication_size(version) for pack in packs for version in (pack, *pack.history))
        if total > MAX_CATALOG_BYTES:
            raise ValueError("Language catalogue exceeds 8MiB.")
        for pack in packs:
            current = pack.language.language_code
            seen = set()
            while current:
                if current not in self._packs or current in seen:
                    raise ValueError("Language publication has a missing or cyclic base language.")
                seen.add(current)
                current = self._packs[current].language.base_language_code

        if (not isinstance(suggested_language_code, str)
                or (suggested_language_code and not _CODE.fullmatch(suggested_language_code))):
            raise ValueError("The suggested language requires a valid published code.")
        self._suggested_language_code = "" if suggested_language_code == "en" else suggested_language_code
        if self._suggested_language_code and self._suggested_language_code not in self._packs:
            raise ValueError("The suggested language must be published by this service.")

    def public_subset(self, language_codes: tuple[str, ...]) -> LanguagePacksService:
        if (not isinstance(language_codes, tuple) or len(language_codes) > MAX_LANGUAGES
                or any(not isinstance(code, str) or not _CODE.fullmatch(code)
                       for code in language_codes)
                or len(set(language_codes)) != len(language_codes)
                or any(code not in self._packs for code in language_codes)):
            raise ValueError("Public languages require a bounded unique tuple of published codes.")
        # The constructor checks base closure; do not implicitly disclose an unlisted base.
        suggested = self._suggested_language_code if self._suggested_language_code in language_codes else ""
        return LanguagePacksService(tuple(self._packs[code] for code in language_codes),
                                    suggested_language_code=suggested)

    def languages(self) -> dict:
        result = {"languages": [asdict(self._packs[code].language) for code in sorted(self._packs)]}
        if self._suggested_language_code:
            pack = self._packs[self._suggested_language_code]
            caption = next((value for key, value in pack.strings if key == "lng_switch_to_this"), "")
            if caption:
                result["language_suggestion"] = {
                    "language_code": self._suggested_language_code, "switch_text": caption,
                }
        return result

    def get(self, language_code: str) -> dict:
        pack = self._packs.get(language_code)
        if pack is None:
            raise ServiceError(ErrorCode.SUPPORT_UNAVAILABLE, "This language pack is not published.")
        return {"language": asdict(pack.language), "strings": dict(pack.strings)}

    def difference(self, language_code: str, from_version: int) -> dict:
        current = self.get(language_code)
        pack = self._packs[language_code]
        if type(from_version) is not int or not 1 <= from_version <= pack.language.version:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid language baseline version.")
        result = {"language": current["language"], "from_version": from_version,
                  "full": False, "strings": {}, "deleted": []}
        if from_version == pack.language.version:
            return result
        previous = next((old for old in pack.history if old.language.version == from_version), None)
        previous_metadata = asdict(previous.language) if previous else {}
        previous_metadata["version"] = pack.language.version
        if not previous or previous_metadata != current["language"]:
            return {**result, "full": True, "strings": current["strings"]}
        old_strings = dict(previous.strings)
        result["strings"] = {key: value for key, value in pack.strings
                             if key not in old_strings or old_strings[key] != value}
        result["deleted"] = sorted(old_strings.keys() - current["strings"].keys())
        return result


def _unique_object(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate JSON key in language publication.")
        result[key] = value
    return result


def _read_pack(item: object, *, historical: bool = False) -> PublishedLanguagePack:
    required = _METADATA_KEYS | {"strings"}
    if (not isinstance(item, dict) or not required <= item.keys()
            or item.keys() - required - (set() if historical else {"history"})
            or not isinstance(item["strings"], dict)):
        raise ValueError("Invalid language pack schema.")
    history = item.get("history", [])
    if not isinstance(history, list) or len(history) > MAX_HISTORY_VERSIONS:
        raise ValueError("Invalid bounded language history.")
    metadata = LanguageDescriptor(**{key: item[key] for key in _METADATA_KEYS})
    return PublishedLanguagePack(metadata, tuple(item["strings"].items()),
                                tuple(_read_pack(old, historical=True) for old in history))


def read_language_packs(path: Path) -> tuple[PublishedLanguagePack, ...]:
    with path.open("rb") as stream:
        data = stream.read(MAX_CATALOG_BYTES + 1)
    if len(data) > MAX_CATALOG_BYTES:
        raise ValueError("Language publication file exceeds 8MiB.")
    try:
        payload = json.loads(data.decode("utf-8"), object_pairs_hook=_unique_object)
        if (not isinstance(payload, dict) or set(payload) != {"version", "packs"}
                or type(payload["version"]) is not int or payload["version"] != 1
                or not isinstance(payload["packs"], list) or len(payload["packs"]) > MAX_LANGUAGES):
            raise ValueError("Invalid language publication schema.")
        packs = []
        for item in payload["packs"]:
            packs.append(_read_pack(item))
        publications = tuple(packs)
        LanguagePacksService(publications)
        return publications
    except (TypeError, UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise ValueError("Invalid language publication file.") from error
