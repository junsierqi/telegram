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
    value = {"version": 1, "packs": [
        {"language_code": "en", "base_language_code": "", "plural_code": "en",
         "name": "English", "native_name": "English", "version": 7,
         "strings": {"lng_settings_language": "Language", "lng_close": "Close",
                     "lng_fixture_empty": "", "lng_fixture_count#other": "{count} items",
                     "lng_fixture_deleted": "Base restored", "lng_fixture_base_update": "New base"}},
        {"language_code": "zh-CN", "base_language_code": "en", "plural_code": "zh",
         "name": "Chinese (Simplified)", "native_name": "简体中文", "version": 3,
         "strings": {"lng_settings_language": "语言", "lng_close": "关闭", "lng_fixture_empty": ""}},
    ]}
    for item in value["packs"]:
        previous = deepcopy(item)
        previous["version"] -= 1
        if item["language_code"] == "en":
            previous["strings"]["lng_fixture_base_update"] = "Old base"
        else:
            previous["strings"].update(lng_settings_language="旧语言", lng_close="旧关闭",
                                       lng_fixture_deleted="Obsolete override", lng_fixture_empty="Old nonempty")
        item["history"] = [previous]
    return value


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


def difference(peer: Peer, code: str, version: int) -> dict:
    result = peer.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                          {"language_code": code, "from_version": version})
    assert result["type"] == "language_pack_difference"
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
    for history in (None, {}, [deepcopy(valid["packs"][1])],
                    [deepcopy(valid["packs"][0])],
                    valid["packs"][0]["history"] * 2,
                    valid["packs"][0]["history"] * 65):
        current = deepcopy(valid)
        current["packs"][0]["history"] = history
        cases.append(current)
    for key, replacement in (("history", []), ("version", 0), ("version", True),
                             ("language_code", "de"), ("strings", {"bad key": "x"})):
        current = deepcopy(valid)
        current["packs"][0]["history"][0][key] = replacement
        cases.append(current)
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
        rejected(stranger.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                                  {"language_code": "en", "from_version": 6}), "invalid_session")
        alice.login("alice")
        assert directory(alice) == service.languages()
        rejected(alice.request(T.PUBLIC_LANGUAGES_GET_REQUEST, {}), "invalid_input_payload")
        rejected(alice.request(T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"}),
                 "invalid_input_payload")
        for code in ("en", "zh-CN"):
            assert pack(alice, code) == service.get(code)
        delta = difference(alice, "zh-CN", 2)
        assert delta == service.difference("zh-CN", 2) and not delta["full"]
        assert delta["deleted"] == ["lng_fixture_deleted"]
        assert delta["strings"]["lng_fixture_empty"] == ""
        assert difference(alice, "zh-CN", 1)["full"]
        assert difference(alice, "zh-CN", 3)["strings"] == {}
        rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                              {"language_code": "zh-CN", "from_version": 4}), "invalid_input_payload")
        rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                              {"language_code": "zh-CN", "from_version": 2}, actor="u_bob"),
                 "session_actor_mismatch")
        rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                              {"language_code": "de", "from_version": 1}), "support_unavailable")
        for version in (True, False, 0, -1, 1.5, "2", None, 2147483648):
            rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                                  {"language_code": "zh-CN", "from_version": version}),
                     "invalid_input_payload")
        for body in ({}, [], {"language_code": "en"},
                     {"language_code": "en", "from_version": 6, "extra": True}):
            rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST, body), "invalid_input_payload")
        delta["strings"]["lng_close"] = "Caller changed"
        delta["deleted"].clear()
        assert service.difference("zh-CN", 2)["deleted"] == ["lng_fixture_deleted"]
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
        rejected(alice.request(T.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                              {"language_code": "en", "from_version": 6}), "invalid_session")
    with local_server(create_app()) as address, Peer(address) as alice:
        alice.login("alice")
        assert directory(alice) == {"languages": []}
        rejected(alice.request(T.LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"}),
                 "support_unavailable")
    print("[ok ] actual authenticated TCP, copied snapshots, strict requests and empty default")


def public_resources(peer: Peer, expected: LanguagePacksService) -> None:
    listing = peer.request(T.PUBLIC_LANGUAGES_GET_REQUEST, {})
    assert listing["type"] == "public_languages" and listing["payload"] == expected.languages()
    assert listing["actor_user_id"] == "" and listing["session_id"] == ""
    for item in expected.languages()["languages"]:
        code = item["language_code"]
        result = peer.request(T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": code})
        assert result["type"] == "public_language_pack" and result["payload"] == expected.get(code)
        assert result["actor_user_id"] == "" and result["session_id"] == ""
        assert set(result["payload"]) == {"language", "strings"}
    for method, body in ((T.LANGUAGES_GET_REQUEST, {}),
                         (T.LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"}),
                         (T.LANGUAGE_PACK_DIFFERENCE_REQUEST, {"language_code": "en", "from_version": 6})):
        rejected(peer.request(method, body), "invalid_session")


def verify_public_api(source: Path) -> dict:
    published = read_language_packs(source)
    service = LanguagePacksService(published)
    invalid = (["en"], ("en", "en"), ("missing",), ("zh-CN",), (1,), ("../en",),
               tuple("en" for _ in range(1025)))
    for codes in invalid:
        try:
            create_app(language_packs=published, public_language_codes=codes, seed_defaults=False)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid public language configuration accepted")
    identity_type_controls = 0
    for codes in ((), ("en",), ("en", "zh-CN")):
        app = create_app(language_packs=published, public_language_codes=codes, seed_defaults=False)
        expected = service.public_subset(codes)
        assert not app.state.users and not app.state.sessions
        with local_server(app) as address, Peer(address) as guest:
            public_resources(guest, expected)
            for code in set(("en", "zh-CN", "de")) - set(codes):
                rejected(guest.request(T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": code}),
                         "support_unavailable")
            for actor, credential in (("u_alice", ""), ("", "owned-invalid"),
                                      ("u_alice", "owned-invalid")):
                for kind, body in ((T.PUBLIC_LANGUAGES_GET_REQUEST, {}),
                                   (T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"})):
                    rejected(guest.request(kind, body, actor=actor, credential=credential),
                             "invalid_input_payload")
            for value in (None, False, 0, 0.0, [], {}):
                for field in ("actor", "credential"):
                    guest.actor = value if field == "actor" else ""
                    guest.credential = value if field == "credential" else ""
                    for kind, body in ((T.PUBLIC_LANGUAGES_GET_REQUEST, {}),
                                       (T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, {"language_code": "en"})):
                        response = guest.request(kind, body)
                        rejected(response, "invalid_input_payload")
                        assert response["actor_user_id"] == "" and response["session_id"] == ""
                        identity_type_controls += 1
            guest.actor = ""
            guest.credential = ""
            for kind, bodies in (
                (T.PUBLIC_LANGUAGES_GET_REQUEST, ([], {"extra": True})),
                (T.PUBLIC_LANGUAGE_PACK_GET_REQUEST, ({}, [], {"language_code": "../en"},
                    {"language_code": True}, {"language_code": "en", "from_version": 6})),
            ):
                for body in bodies:
                    rejected(guest.request(kind, body), "invalid_input_payload")
        assert not app.state.users and not app.state.sessions
    print("[ok ] default-closed/base-closed public TCP, empty identity and unchanged private authorization")
    assert identity_type_controls == 72
    return {"invalid_configs": len(invalid), "identity_type_controls": identity_type_controls}


def verify_public_restart(root: Path, evidence: Path, storage: str, source: Path) -> dict:
    root.mkdir()
    options = ({"db_file": str(root / "state.sqlite3")} if storage == "sqlite"
               else {"state_file": str(root / "state.json")})
    # Prepare a real empty durable snapshot; every CLI runs without demo accounts or login.
    empty = create_app(seed_defaults=False, **options)
    empty.state.save_runtime_state()
    expected = LanguagePacksService(read_language_packs(source))
    original = entrypoint.cli_command

    def command(folder: Path, backend: str, port: int = 0) -> list[str]:
        return original(folder, backend, port) + ["--language-packs-file", str(source),
            "--public-language-code", "en", "--public-language-code", "zh-CN"]

    pids = []
    for phase in ("first", "replacement"):
        with patch.object(entrypoint, "cli_command", command), entrypoint.cli_server(
            root, evidence, "public-"+storage+"-"+phase, storage, None, no_seed=True,
        ) as (child, address):
            with Peer(address) as guest:
                public_resources(guest, expected)
            pids.append(child.pid)
        assert child.poll() is not None
        restored = create_app(seed_defaults=False, **options)
        assert not restored.state.users and not restored.state.sessions
    assert pids[0] != pids[1]
    print("[ok ] actual no-seed public mainCLI, zero durable accounts/sessions across replacement", storage)
    return {"storage": storage, "pids": pids, "accounts": 0, "sessions": 0,
            "authenticated": False, "durable_state_reopened_after_each_process": True}


def verify_public_cli_config(root: Path, evidence: Path, source: Path) -> list[dict]:
    environment = {key: value for key, value in os.environ.items() if not key.startswith("TELEGRAM_")}
    rows = []
    for name, codes in (("base", ("zh-CN",)), ("duplicate", ("en", "en")),
                        ("unknown", ("missing",))):
        command = entrypoint.cli_command(root/("public-invalid-"+name), "json")
        command += ["--no-seed-data", "--language-packs-file", str(source)]
        for code in codes:
            command += ["--public-language-code", code]
        log = evidence/("public-invalid-"+name+".log")
        with log.open("wb") as stream:
            result = subprocess.run(command, cwd=ROOT, env=environment, stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=15)
        text = log.read_text(encoding="utf-8", errors="replace")
        expected = "missing or cyclic base language" if name == "base" else "bounded unique tuple"
        assert result.returncode != 0 and expected in text and "[server] listening on " not in text
        rows.append({"case": name, "exit": result.returncode, "log": log.name})
    return rows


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


def verify_update_restart(root: Path, evidence: Path, storage: str, source: Path) -> dict:
    root.mkdir()
    old_source = evidence / (storage + "-old-publication.json")
    old_value = {"version": 1, "packs": [item["history"][0] for item in publication()["packs"]]}
    old_source.write_text(json.dumps(old_value, ensure_ascii=False), encoding="utf-8")
    with language_cli(root, evidence, storage + "-old", storage, old_source,
                      by_env=False) as (first, address):
        with Peer(address) as owner:
            owner.login("alice")
            assert pack(owner, "zh-CN")["language"]["version"] == 2
            assert pack(owner, "en")["language"]["version"] == 6
            credential, actor = owner.credential, owner.actor
        first_pid = first.pid
    assert first.poll() is not None
    with language_cli(root, evidence, storage + "-updated", storage, source,
                      by_env=True) as (second, address):
        assert second.pid != first_pid
        with Peer(address) as resumed:
            resumed.credential, resumed.actor = credential, actor
            selected = difference(resumed, "zh-CN", 2)
            base = difference(resumed, "en", 6)
            assert not selected["full"] and selected["language"]["version"] == 3
            assert selected["deleted"] == ["lng_fixture_deleted"]
            assert selected["strings"]["lng_fixture_empty"] == ""
            assert not base["full"] and base["language"]["version"] == 7
            assert base["strings"] == {"lng_fixture_base_update": "New base"}
        second_pid = second.pid
    assert second.poll() is not None
    print("[ok ] actual CLI newer selected/base resources and credential resume", storage)
    return {"storage": storage, "pids": [first_pid, second_pid],
            "selected_versions": [2, 3], "base_versions": [6, 7],
            "old_source_sha256": hashlib.sha256(old_source.read_bytes()).hexdigest(),
            "new_source_sha256": hashlib.sha256(source.read_bytes()).hexdigest()}


def verify_sdk(binary: Path, evidence: Path, source: Path) -> list[dict]:
    faults = (
        "directory-missing", "directory-shape", "directory-version", "directory-fraction",
        "directory-code", "directory-duplicate", "directory-base", "directory-cycle",
        "directory-name", "directory-actor", "directory-session", "directory-type", "directory-error",
        "pack-missing", "pack-metadata", "pack-version", "pack-fraction", "pack-code", "pack-base",
        "pack-name", "pack-strings", "pack-value", "pack-key", "pack-nul", "pack-long",
        "pack-actor", "pack-session", "pack-type", "pack-error",
        "difference-missing", "difference-metadata", "difference-version", "difference-fraction",
        "difference-code", "difference-base", "difference-name", "difference-strings",
        "difference-value", "difference-key", "difference-nul", "difference-long",
        "difference-actor", "difference-session", "difference-type", "difference-error",
        "difference-from", "difference-full", "difference-deleted", "difference-duplicate",
        "difference-overlap", "difference-older", "difference-full-deletion",
    )
    rows = []
    public_modes = ("public-healthy", "public-extra", "public-empty",
                    *("public-"+fault for fault in faults if not fault.startswith("difference-")))
    for mode in ("healthy", "extra", "empty", *faults, *public_modes):
        public = mode.startswith("public-")
        response_mode = mode.removeprefix("public-")
        app = create_app(language_packs=() if mode == "empty" else read_language_packs(source),
                         seed_defaults=not public,
                         public_language_codes=("en", "zh-CN") if public and mode != "public-empty" else ())
        original = app.dispatch
        injected = set()

        def dispatch(message, **options):
            response = original(message, **options)
            operation = message.get("type")
            target = ("directory" if operation in (T.LANGUAGES_GET_REQUEST, T.PUBLIC_LANGUAGES_GET_REQUEST) else
                      "pack" if operation in (T.LANGUAGE_PACK_GET_REQUEST, T.PUBLIC_LANGUAGE_PACK_GET_REQUEST) else
                      "difference" if operation == T.LANGUAGE_PACK_DIFFERENCE_REQUEST else "")
            expected = {"directory": "languages", "pack": "language_pack",
                        "difference": "language_pack_difference"}.get(target)
            if public and expected:
                expected = "public_" + expected
            if (not target or target in injected or response.get("type") != expected
                    or (response_mode == "extra" and target == "difference")
                    or (response_mode != "extra" and not response_mode.startswith(target+"-"))):
                return response
            response = deepcopy(response)
            injected.add(target)
            if response_mode == "extra":
                response["payload"]["future_field"] = True
                if target == "pack":
                    response["payload"]["strings"]["cloud_future"] = "future"
                return response
            fault = response_mode.partition("-")[2]
            body = response["payload"]
            metadata = body["languages"][0] if target == "directory" else body["language"]
            if fault == "error":
                response["type"] = "error"
                response["payload"] = {"code": "unknown", "message": "Owned language response failure"}
            elif fault == "actor":
                response["actor_user_id"] = "u_bob"
            elif fault == "session":
                response["session_id"] = "owned-mismatched-language-session"
            elif fault == "type":
                response["type"] = "profile_response"
            elif fault == "missing":
                body.pop("languages" if target == "directory" else "language")
            elif fault == "shape":
                body["languages"] = {}
            elif fault == "metadata":
                body["language"] = []
            elif fault == "version":
                metadata["version"] = True
            elif fault == "fraction":
                metadata["version"] = 1.5
            elif fault == "code":
                metadata["language_code"] = "../invalid" if target == "directory" else "de"
            elif fault == "duplicate" and target == "directory":
                body["languages"].append(deepcopy(body["languages"][0]))
            elif fault == "base":
                metadata["base_language_code"] = "absent" if target == "directory" else "zh-CN"
            elif fault == "cycle":
                metadata["base_language_code"] = "zh-CN"
            elif fault == "name":
                metadata["native_name"] = "\u00a0Leading whitespace"
            elif fault == "strings":
                body["strings"] = []
            elif fault == "value":
                body["strings"]["lng_close"] = 17
            elif fault == "key":
                body["strings"]["bad key"] = "Bad"
            elif fault == "nul":
                body["strings"]["lng_close"] = "bad\0text"
            elif fault == "long":
                body["strings"]["lng_close"] = "x" * (MAX_STRING_BYTES+1)
            elif fault == "from":
                body["from_version"] = 1
            elif fault == "full":
                body["full"] = 1
            elif fault == "deleted":
                body["deleted"] = {}
            elif fault == "duplicate":
                body["deleted"] *= 2
            elif fault == "overlap":
                body["deleted"].append("lng_close")
            elif fault == "older":
                metadata["version"] = 1
            elif fault == "full-deletion":
                body["full"] = True
            else:
                raise AssertionError("Unknown owned language response fixture")
            return response

        log = evidence/("sdk-"+mode+".log")
        with patch.object(app, "dispatch", dispatch), local_server(app) as address, log.open("wb") as stream:
            result = subprocess.run([str(binary), str(address[1]), mode], cwd=ROOT,
                                    stdout=stream, stderr=subprocess.STDOUT, timeout=90)
        assert result.returncode == 0, "Actual language SDK failed; see "+log.name
        assert len(injected) == (2 if response_mode == "extra" else 1 if response_mode in faults else 0)
        if public:
            assert not app.state.users and not app.state.sessions
        rows.append({"case": mode, "exit": result.returncode, "injected_operations": sorted(injected),
                     "log": log.name, "log_sha256": hashlib.sha256(log.read_bytes()).hexdigest()})
    print("[ok ] actual Qt-free SDK, portable model and witnessed reply controls", len(rows))
    return rows


def verify_suggestion_cli(root: Path, evidence: Path, source: Path, storage: str) -> dict:
    root.mkdir()
    options = {"db_file": str(root / "state.sqlite3")} if storage == "sqlite" else {
        "state_file": str(root / "state.json")}
    create_app(seed_defaults=False, **options).state.save_runtime_state()
    original = entrypoint.cli_command
    expected = LanguagePacksService(read_language_packs(source), suggested_language_code="zh-CN").public_subset(("en", "zh-CN"))
    pids = []
    for phase in ("first", "replacement"):
        def command(folder: Path, backend: str, port: int = 0) -> list[str]:
            result = original(folder, backend, port) + ["--language-packs-file", str(source),
                "--public-language-code", "en", "--public-language-code", "zh-CN"]
            return result + ["--suggested-language-code", "zh-CN"] if phase == "first" else result

        with patch.object(entrypoint, "cli_command", command), entrypoint.cli_server(
            root, evidence, "suggestion-" + storage + "-" + phase, storage, None, no_seed=True,
            environment_overrides={"TELEGRAM_SUGGESTED_LANGUAGE_CODE": "zh-CN" if phase == "replacement" else "missing"},
        ) as (child, address):
            with Peer(address) as guest:
                result = guest.request(T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST, {})
                assert result["type"] == "public_languages" and result["payload"] == expected.languages()
                assert result["actor_user_id"] == result["session_id"] == ""
                public_resources(guest, expected)
            pids.append(child.pid)
        assert child.poll() is not None
        restored = create_app(seed_defaults=False, **options)
        assert not restored.state.users and not restored.state.sessions
    assert pids[0] != pids[1]
    return {"storage": storage, "pids": pids, "actual_no_seed_cli": True,
            "option_and_environment": True, "zero_durable_accounts_sessions": True}


def verify_suggestion_sdk(binary: Path, evidence: Path, source: Path) -> list[dict]:
    modes = ("suggestion-present", "suggestion-absent", "suggestion-private", "suggestion-empty",
             "suggestion-bad-shape", "suggestion-bad-code", "suggestion-bad-caption",
             "suggestion-bad-long", "suggestion-bad-actor", "suggestion-bad-session",
             "suggestion-bad-null", "suggestion-error", "suggestion-legacy")
    rows = []
    for mode in modes:
        codes = () if mode == "suggestion-empty" else ("en",) if mode == "suggestion-private" else ("en", "zh-CN")
        app = create_app(seed_defaults=False, language_packs=read_language_packs(source),
                         public_language_codes=codes,
                         suggested_language_code="" if mode == "suggestion-absent" else "zh-CN")
        dispatch = app.dispatch
        injected = []

        def observed(message, **options):
            response = dispatch(message, **options)
            if (message.get("type") != T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST or injected
                    or not (mode.startswith("suggestion-bad-") or mode in {"suggestion-error", "suggestion-legacy"})):
                return response
            assert response["type"] == "public_languages"
            response = deepcopy(response)
            injected.append(mode)
            if mode in {"suggestion-error", "suggestion-legacy"}:
                response["type"] = "error"
                response["payload"] = {"code": "unknown" if mode == "suggestion-error" else "unsupported_provider",
                                       "message": "Owned suggestion response control"}
            elif mode == "suggestion-bad-actor":
                response["actor_user_id"] = "owned-not-an-account"
            elif mode == "suggestion-bad-session":
                response["session_id"] = "owned-not-a-session"
            elif mode == "suggestion-bad-shape":
                response["payload"]["language_suggestion"] = []
            elif mode == "suggestion-bad-null":
                response["payload"]["language_suggestion"] = None
            elif mode == "suggestion-bad-code":
                response["payload"]["language_suggestion"]["language_code"] = "private-unlisted"
            elif mode == "suggestion-bad-caption":
                response["payload"]["language_suggestion"]["switch_text"] = "bad\0caption"
            elif mode == "suggestion-bad-long":
                response["payload"]["language_suggestion"]["switch_text"] = "x" * (MAX_STRING_BYTES + 1)
            else:
                raise AssertionError("Unknown suggestion response control")
            return response

        log = evidence / ("sdk-" + mode + ".log")
        with patch.object(app, "dispatch", observed), local_server(app) as address, log.open("wb") as stream:
            result = subprocess.run([str(binary), str(address[1]), mode], cwd=ROOT,
                                    stdout=stream, stderr=subprocess.STDOUT, timeout=90)
        assert result.returncode == 0, "Actual suggested-language SDK failed; see " + log.name
        assert bool(injected) == (mode.startswith("suggestion-bad-") or mode in {"suggestion-error", "suggestion-legacy"})
        assert not app.state.users and not app.state.sessions
        rows.append({"case": mode, "exit": result.returncode, "injected": injected, "log": log.name})
    return rows


def verify_suggestions(root: Path, evidence: Path, binary: Path | None) -> dict:
    source = evidence / "owned-suggestion-publication.json"
    data = publication()
    data["packs"][1]["strings"]["lng_switch_to_this"] = "Owned suggested switch caption"
    source.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    published = read_language_packs(source)
    api_rows = []
    for storage in ("json", "sqlite"):
        for scope in ("public", "private", "default"):
            path = root / ("suggestion-" + storage + "-" + scope)
            options = {"db_file": str(path) + ".sqlite3"} if storage == "sqlite" else {"state_file": str(path) + ".json"}
            codes = ("en",) if scope == "private" else ("en", "zh-CN")
            hint = "" if scope == "default" else "zh-CN"
            app = create_app(seed_defaults=False, language_packs=published,
                             public_language_codes=codes, suggested_language_code=hint, **options)
            expected = LanguagePacksService(published, suggested_language_code=hint).public_subset(codes)
            with local_server(app) as address, Peer(address) as guest:
                result = guest.request(T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST, {})
                assert result["type"] == "public_languages" and result["payload"] == expected.languages()
                assert result["actor_user_id"] == result["session_id"] == ""
                assert ("language_suggestion" in result["payload"]) == (scope == "public")
                public_resources(guest, expected)
                for identity in ({"actor": "owned-not-an-account"}, {"credential": "owned-not-a-session"}):
                    rejected(guest.request(T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST, {}, **identity), "invalid_input_payload")
                for payload in ({"extra": True}, []):
                    rejected(guest.request(T.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST, payload), "invalid_input_payload")
            app.state.save_runtime_state()
            restored = create_app(seed_defaults=False, **options)
            assert not restored.state.users and not restored.state.sessions
            api_rows.append({"storage": storage, "scope": scope, "durable_zero_identities": True})
    cli_rows = [verify_suggestion_cli(root / ("suggestion-cli-" + storage), evidence, source, storage)
                for storage in ("json", "sqlite")]
    sdk_rows = verify_suggestion_sdk(binary.resolve(), evidence, source) if binary else []
    return {"api_rows": api_rows, "cli_rows": cli_rows, "sdk_rows": sdk_rows,
            "configured_hint_only": True, "private_allowlist_preserved": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    parser.add_argument("--binary", type=Path, help="Optional built language_pack_sdk_test executable")
    args = parser.parse_args()
    if args.binary is not None and not args.binary.is_file():
        parser.error("--binary must name a built language_pack_sdk_test executable")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    source = evidence / "owned-publication.json"
    source.write_text(json.dumps(publication(), ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="owned-language-publication-") as temporary:
        root = Path(temporary)
        negatives = verify_sources(root)
        verify_api(source)
        public_checks = verify_public_api(source)
        public_rows = [verify_public_restart(root/(storage+"-public"), evidence, storage, source)
                       for storage in ("json", "sqlite")]
        public_cli_negatives = verify_public_cli_config(root, evidence, source)
        rows = [verify_restart(root/storage, evidence, storage, source) for storage in ("json", "sqlite")]
        updates = [verify_update_restart(root/(storage + "-updates"), evidence, storage, source)
                   for storage in ("json", "sqlite")]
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
        sdk_cases = verify_sdk(args.binary.resolve(), evidence, source) if args.binary else []
        suggestions = verify_suggestions(root, evidence, args.binary)
    proof = {"passed": True, "negative_sources": negatives, "restart_cases": rows,
             "public_config_negatives": public_checks["invalid_configs"],
             "public_identity_type_controls": public_checks["identity_type_controls"],
             "public_restart_cases": public_rows,
             "public_cli_config_controls": public_cli_negatives,
             "update_restart_cases": updates,
             "invalid_main_exit": result.returncode, "sdk_cases": sdk_cases,
             "suggestion_checks": suggestions,
             "boundary": "Real Python publication loader/factory/authenticated TCP/main CLI/JSON-SQLite "
             "session resume across owned process replacement. Catalogue data are named test fixtures. "
             "Existing CLI fixture command amended only to pass actual new option; production server "
             "unmodified by test. Optional actual C++ SDK/model and witnessed malformed reply fixtures are "
             "reported separately in sdk_cases; empty means SDK unverified. Actual version differences "
             "are checked through API and mainCLI restarts. Not full native translated UI, "
             "external provider or A11/stage acceptance."}
    (evidence/"verification.json").write_text(json.dumps(proof, indent=2)+"\n", encoding="utf-8")
    print("[ok ] language publication checks passed; native language application remains")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
