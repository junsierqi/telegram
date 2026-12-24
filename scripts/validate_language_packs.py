"""Verify operator language publications through production TCP and owned CLI restarts."""
from __future__ import annotations

import argparse
from collections.abc import Iterator
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts import validate_server_entrypoint as entrypoint
from server.server.app import create_app
from server.server.protocol import MessageType as T
from server.server.services.language_packs import (
    LanguagePacksService, MAX_CATALOG_BYTES, MAX_STRING_BYTES, read_language_packs,
)


def publication() -> dict:
    return {"version": 1, "packs": [
        {"language_code": "en", "base_language_code": "", "plural_code": "en",
         "name": "English", "native_name": "English", "version": 7,
         "strings": {"lng_settings_language": "Language", "lng_close": "Close",
                     "lng_fixture_empty": "", "lng_fixture_count#other": "{count} items"}},
        {"language_code": "zh-CN", "base_language_code": "en", "plural_code": "zh",
         "name": "Chinese (Simplified)", "native_name": "简体中文", "version": 3,
         "strings": {"lng_settings_language": "语言", "lng_close": "关闭"}},
    ]}


def rejected(result: dict, code: str) -> None:
    assert result["type"] == "error" and result["payload"]["code"] == code


def directory(peer: Peer) -> dict:
    result = peer.request(T.LANGUAGES_GET_REQUEST, {})
    assert result["type"] == "languages"
    return result["payload"]


def pack(peer: Peer, code: str) -> dict:
    result = peer.request(T.LANGUAGE_PACK_GET_REQUEST, {"language_code": code})
    assert result["type"] == "language_pack"
    return result["payload"]


def verify_sources(root: Path) -> int:
    valid = publication()
    cases = [[], {"version": True, "packs": []}, {"version": 0, "packs": []},
             {"version": 1, "packs": {}}, {**valid, "extra": 1}]
    for key, values in (
        ("version", [True, 0, -1, 2147483648, 3.0]),
        ("language_code", ["", "语言", "en space", "../en"]),
        ("name", ["", " English", "bad\ud800"]),
        ("native_name", [False, "bad\nname"]),
        ("plural_code", ["", "en/other"]),
        ("base_language_code", ["missing", "en"]),
        ("strings", [[], {"bad key": "x"}, {"lng_test": 3}, {"lng_test": {"other": "x"}},
                     {"lng_test": "bad\ud800"}, {"lng_test": "bad\0text"},
                     {"lng_test": "x" * (MAX_STRING_BYTES + 1)}]),
    ):
        for value in values:
            current = deepcopy(valid)
            current["packs"][0][key] = value
            cases.append(current)
    duplicate = deepcopy(valid)
    duplicate["packs"].append(deepcopy(duplicate["packs"][0]))
    cases.append(duplicate)
    cycle = deepcopy(valid)
    cycle["packs"][0]["base_language_code"] = "zh-CN"
    cases.append(cycle)
    unknown = deepcopy(valid)
    unknown["packs"][0]["extra"] = True
    cases.append(unknown)
    path = root / "malformed-source.json"
    for current in cases:
        path.write_text(json.dumps(current), encoding="utf-8")
        try:
            read_language_packs(path)
        except ValueError:
            pass
        else:
            raise AssertionError("Malformed publication was accepted")
    raw_cases = [b'{"version":1,"version":1,"packs":[]}', b'\xff',
                 b' ' * (MAX_CATALOG_BYTES + 1)]
    duplicate_key = json.dumps(valid).replace('"lng_close": "Close"',
                                              '"lng_close":"Close","lng_close":"Changed"')
    raw_cases.append(duplicate_key.encode())
    for content in raw_cases:
        path.write_bytes(content)
        try:
            read_language_packs(path)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid source bytes or duplicate JSON key accepted")
    print("[ok ] bounded source schema/Unicode/version/base/duplicate controls")
    return len(cases) + len(raw_cases)


def verify_api(path: Path) -> None:
    published = read_language_packs(path)
    service = LanguagePacksService(published)
    current = service.get("en")
    current["language"]["version"] = 100
    current["strings"]["lng_close"] = "Changed"
    listing = service.languages()
    listing["languages"].clear()
    assert service.get("en")["language"]["version"] == 7
    assert service.get("en")["strings"]["lng_close"] == "Close"
    assert len(service.languages()["languages"]) == 2
    with local_server(create_app(language_packs=published)) as address, \
            Peer(address) as alice, Peer(address) as stranger:
        rejected(stranger.request(T.LANGUAGES_GET_REQUEST, {}), "invalid_session")
        alice.login("alice")
        assert directory(alice) == service.languages()
        for code in ("en", "zh-CN"):
            assert pack(alice, code) == service.get(code)
        rejected(alice.request(T.LANGUAGES_GET_REQUEST, {}, actor="u_bob"), "session_actor_mismatch")
        rejected(alice.request(T.LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"},
                               credential="owned-invalid-language-session"), "invalid_session")
        rejected(alice.request(T.LANGUAGE_PACK_GET_REQUEST, {"language_code": "de"}),
                 "support_unavailable")
        for body in ([], {"extra": True}):
            rejected(alice.request(T.LANGUAGES_GET_REQUEST, body), "invalid_input_payload")
        for body in ({}, [], {"language_code": 1}, {"language_code": ""},
                     {"language_code": "en/other"}, {"language_code": "语言"},
                     {"language_code": "en", "actor_user_id": "u_bob"}):
            rejected(alice.request(T.LANGUAGE_PACK_GET_REQUEST, body), "invalid_input_payload")
        assert pack(alice, "zh-CN")["strings"]["lng_settings_language"] == "语言"
        assert alice.request(T.SESSION_END_REQUEST, {})["type"] == "session_end_response"
        rejected(alice.request(T.LANGUAGES_GET_REQUEST, {}), "invalid_session")
    with local_server(create_app()) as address, Peer(address) as alice:
        alice.login("alice")
        assert directory(alice) == {"languages": []}
        rejected(alice.request(T.LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"}),
                 "support_unavailable")
    print("[ok ] actual authenticated TCP, copied snapshots, strict requests and empty default")


@contextmanager
def language_cli(root: Path, evidence: Path, name: str, storage: str, source: Path, *,
                 by_env: bool) -> Iterator[tuple[subprocess.Popen, tuple[str, int]]]:
    # Amend only the existing owned CLI fixture command; the spawned server is real main.
    original = entrypoint.cli_command

    def command(folder: Path, backend: str, port: int = 0) -> list[str]:
        result = original(folder, backend, port)
        return result if by_env else result + ["--language-packs-file", str(source)]

    environment = {"TELEGRAM_LANGUAGE_PACKS_FILE": str(source) if by_env else
                   str(root / "must-not-override-explicit-option.json")}
    with patch.object(entrypoint, "cli_command", command), entrypoint.cli_server(
        root, evidence, name, storage, None, environment_overrides=environment,
    ) as result:
        yield result


def verify_restart(root: Path, evidence: Path, storage: str, source: Path) -> dict:
    root.mkdir()
    expected = LanguagePacksService(read_language_packs(source))
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    with language_cli(root, evidence, storage+"-first", storage, source, by_env=False) as (first, address):
        with Peer(address) as alice:
            alice.login("alice")
            assert directory(alice) == expected.languages()
            assert pack(alice, "zh-CN") == expected.get("zh-CN")
            credential, actor = alice.credential, alice.actor
        first_pid = first.pid
    assert first.poll() is not None
    with language_cli(root, evidence, storage+"-restart", storage, source, by_env=True) as (second, address):
        assert second.pid != first_pid
        with Peer(address) as resumed:
            resumed.credential, resumed.actor = credential, actor
            assert directory(resumed) == expected.languages()
            for code in ("en", "zh-CN"):
                assert pack(resumed, code) == expected.get(code)
            second_pid = second.pid
    assert second.poll() is not None and hashlib.sha256(source.read_bytes()).hexdigest() == source_hash
    print("[ok ] actual CLI option/env and distinct process restart with", storage, "session resume")
    return {"storage": storage, "pids": [first_pid, second_pid], "source_sha256": source_hash,
            "versions": {item["language_code"]: item["version"]
                         for item in expected.languages()["languages"]}}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    source = evidence / "owned-publication.json"
    source.write_text(json.dumps(publication(), ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="owned-language-publication-") as temporary:
        root = Path(temporary)
        negatives = verify_sources(root)
        verify_api(source)
        rows = [verify_restart(root/storage, evidence, storage, source) for storage in ("json", "sqlite")]
        invalid = evidence / "invalid-main-publication.json"
        invalid.write_text('{"version":1,"version":1,"packs":[]}', encoding="utf-8")
        log = evidence / "invalid-main.log"
        environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
        with log.open("wb") as stream:
            result = subprocess.run(entrypoint.cli_command(root/"invalid", "json") +
                ["--language-packs-file", str(invalid)], cwd=ROOT, env=environment,
                stdout=stream, stderr=subprocess.STDOUT, timeout=15)
        text = log.read_text(encoding="utf-8", errors="replace")
        assert result.returncode != 0 and "Duplicate JSON key in language publication" in text
        assert "[server] listening on " not in text
    proof = {"passed": True, "negative_sources": negatives, "restart_cases": rows,
             "invalid_main_exit": result.returncode,
             "boundary": "Real Python publication loader/factory/authenticated TCP/main CLI/JSON-SQLite "
             "session resume across owned process replacement. Catalogue data are named test fixtures. "
             "Existing CLI fixture command amended only to pass actual new option; production server "
             "unmodified by test. Not Qt-free SDK, translated UI, delta, external provider or A11/stage acceptance."}
    (evidence/"verification.json").write_text(json.dumps(proof, indent=2)+"\n", encoding="utf-8")
    print("[ok ] language publication service and owned restart checks passed; client integration remains")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
