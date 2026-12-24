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


class LanguagePacksService:
    def __init__(self, packs: tuple[PublishedLanguagePack, ...] = ()) -> None:
        if (not isinstance(packs, tuple) or len(packs) > MAX_LANGUAGES
                or any(not isinstance(pack, PublishedLanguagePack) for pack in packs)):
            raise ValueError("Use a bounded tuple of typed language publications.")
        self._packs = {pack.language.language_code: pack for pack in packs}
        if len(self._packs) != len(packs):
            raise ValueError("Duplicate language publication code.")
        total = sum(len(key) + _text_size(value) for pack in packs for key, value in pack.strings)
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

    def languages(self) -> dict:
        return {"languages": [asdict(self._packs[code].language) for code in sorted(self._packs)]}

    def get(self, language_code: str) -> dict:
        pack = self._packs.get(language_code)
        if pack is None:
            raise ServiceError(ErrorCode.SUPPORT_UNAVAILABLE, "This language pack is not published.")
        return {"language": asdict(pack.language), "strings": dict(pack.strings)}


def _unique_object(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate JSON key in language publication.")
        result[key] = value
    return result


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
            if (not isinstance(item, dict) or set(item) != _METADATA_KEYS | {"strings"}
                    or not isinstance(item["strings"], dict)):
                raise ValueError("Invalid language pack schema.")
            metadata = LanguageDescriptor(**{key: item[key] for key in _METADATA_KEYS})
            packs.append(PublishedLanguagePack(metadata, tuple(item["strings"].items())))
        publications = tuple(packs)
        LanguagePacksService(publications)
        return publications
    except (TypeError, UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise ValueError("Invalid language publication file.") from error
