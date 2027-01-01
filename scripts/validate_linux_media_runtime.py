#!/usr/bin/env python3
"""Verify a pinned private Linux media runtime and its public codec APIs."""

from __future__ import annotations

import argparse
import functools
import http.server
import json
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading
import wave

from build_linux_media_runtime import ROOT, sha256, verify_runtime


def probe_inventory(output: str) -> dict[str, list[str]]:
    result: dict[str, list[str]] = {}
    for line in output.splitlines():
        kind, value = line.split("\t", 1)
        result.setdefault(kind, []).append(value)
    return {kind: sorted(set(values)) for kind, values in result.items()}


def verify_https(executable: Path, library: Path, build: Path, evidence: Path,
                 environment: dict[str, str]) -> list[dict]:
    for name in ("server", "unrelated"):
        result = subprocess.run([
            "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
            "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
            "-keyout", str(build / (name + ".key")), "-out", str(build / (name + ".crt"))
        ], capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise RuntimeError("Owned HTTPS certificate fixture creation failed")
    with wave.open(str(build / "silence.wav"), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(8000)
        output.writeframes(bytes(16000))

    class Handler(http.server.SimpleHTTPRequestHandler):
        def log_message(self, format: str, *args: object) -> None:
            pass

    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0), functools.partial(Handler, directory=str(build)))
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(build / "server.crt", build / "server.key")
    server.socket = context.wrap_socket(server.socket, server_side=True)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    rows = []
    try:
        for trust in ("server", "unrelated"):
            result = subprocess.run([
                str(executable), str(library), "https",
                f"https://127.0.0.1:{server.server_port}/silence.wav", str(build / (trust + ".crt"))
            ], env=environment, capture_output=True, text=True, timeout=20)
            (evidence / ("https-" + trust + ".stdout.log")).write_text(result.stdout)
            (evidence / ("https-" + trust + ".stderr.log")).write_text(result.stderr)
            if trust == "server":
                if result.returncode or result.stdout.strip() != "https_payload\twave":
                    raise AssertionError("Trusted local HTTPS media input failed")
            elif result.returncode != 1 or "HTTPS input rejected" not in result.stderr:
                raise AssertionError("Unrelated local CA did not reject HTTPS media input")
            rows.append({"trust": trust, "return_code": result.returncode})
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)
    return rows


def validate(prefix: Path, evidence: Path, baseline: Path | None) -> None:
    manifest = verify_runtime(prefix)
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="linux-media-probe-") as temporary:
        build = Path(temporary)
        include = build / "include/libavutil"
        include.mkdir(parents=True)
        # Generated platform configuration, matching the native Linux ABI.
        (include / "avconfig.h").write_text(
            "#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n", encoding="utf-8")
        executable = build / "probe"
        command = ["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                   "-I" + str(build / "include"), "-I" + str(ROOT / "third_party/ffmpeg"),
                   str(ROOT / "scripts/linux_media_runtime_probe.cpp"), "-ldl", "-o", str(executable)]
        compilation = subprocess.run(command, capture_output=True, text=True, timeout=60)
        (evidence / "probe-build.stdout.log").write_text(compilation.stdout, encoding="utf-8")
        (evidence / "probe-build.stderr.log").write_text(compilation.stderr, encoding="utf-8")
        if compilation.returncode:
            raise RuntimeError("Public FFmpeg probe compilation failed")
        environment = os.environ.copy()
        environment.pop("LD_LIBRARY_PATH", None)
        environment.pop("LD_PRELOAD", None)
        for key in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "all_proxy"):
            environment.pop(key, None)

        def run(label: str, library: Path, operation: str) -> str:
            result = subprocess.run([str(executable), str(library), operation], env=environment,
                                    capture_output=True, text=True, timeout=60)
            (evidence / (label + ".stdout.log")).write_text(result.stdout, encoding="utf-8")
            (evidence / (label + ".stderr.log")).write_text(result.stderr, encoding="utf-8")
            if result.returncode:
                raise RuntimeError("Public media probe failed: " + label)
            return result.stdout

        inventory = probe_inventory(run("inventory", prefix / "lib", "inventory"))
        required = {"encoder": {"libopenh264", "aac", "mpeg4", "h264_nvenc", "h264_vaapi"},
                    "decoder": {"h264", "aac", "mpeg4"},
                    "input_protocol": {"https", "http", "tcp", "tls", "udp"},
                    "output_protocol": {"https", "http", "tcp", "tls", "udp"}}
        for kind, entries in required.items():
            if not entries <= set(inventory.get(kind, [])):
                raise AssertionError("Required media registrations missing: " + kind)
        original = None
        if baseline:
            original = probe_inventory(run("baseline-inventory", baseline, "inventory"))
            for kind, entries in original.items():
                if not set(entries) <= set(inventory.get(kind, [])):
                    raise AssertionError("Original media registrations removed: " + kind)
        result = probe_inventory(run("codec", prefix / "lib", "codec"))
        if result != {"round_trip_frames": ["20"]}:
            raise AssertionError("Actual CPU H264 encode/decode round trip differs")
        https = verify_https(executable, prefix / "lib", build, evidence, environment)
        (evidence / "proof.json").write_text(json.dumps({
            "passed": True, "prefix": str(prefix), "manifest": manifest,
            "probe_source_sha256": sha256(ROOT / "scripts/linux_media_runtime_probe.cpp"),
            "inventory": inventory, "baseline_inventory": original, "round_trip": result,
            "https": https,
            "boundary": "Private runtime public ABI, registrations and actual CPU codec exercise. "
                        "Desktop UI, Python persistence, installation and physical devices require "
                        "their separate original workflow acceptance."
        }, indent=4) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path,
                        default=os.environ.get("TELEGRAM_LINUX_MEDIA_PREFIX"))
    parser.add_argument("--baseline-lib-dir", type=Path)
    parser.add_argument("--evidence-dir", type=Path, default=Path("artifacts/linux-media-runtime"))
    args = parser.parse_args()
    if sys.platform != "linux" or args.prefix is None:
        print("SKIP: native Linux and TELEGRAM_LINUX_MEDIA_PREFIX/--prefix required")
        return 0
    validate(args.prefix.absolute(), args.evidence_dir.absolute(), args.baseline_lib_dir)
    print("PASS: pinned Linux media runtime, registrations and actual CPU H264 round trip")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
