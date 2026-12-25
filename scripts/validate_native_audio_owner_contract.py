"""Check the fail-closed Windows native audio lifetime output contract.

All phase strings are fixtures. This source-only check executes the actual
checker without constructing Qt or claiming a reproduced or repaired crash.
"""
from __future__ import annotations

import ast
from pathlib import Path
import re


def phase_pair(**changes: str) -> str:
    fields = dict(thread="0x12", owner_thread="0x0012", com_result="0x0",
                  apartment="0x3", qualifier="0x0", audio_control="baseline")
    fields.update(changes)
    return "\n".join(
        "[windows-native] application-phase=" + phase
        + " thread={thread} owner-thread={owner_thread} com-result={com_result}"
          " apartment={apartment} qualifier={qualifier} audio-control={audio_control}".format(**fields)
        for phase in ("application-about-to-quit", "application-object-destroyed")
    )


def main() -> int:
    path = Path(__file__).with_name("validate_desktop_photo_album_forward_batches.py")
    tree = ast.parse(path.read_text(encoding="utf-8"))
    function, = [node for node in tree.body
                 if isinstance(node, ast.FunctionDef) and node.name == "windows_audio_lifetime_phases"]
    namespace = {"re": re}
    exec(compile(ast.Module(body=[function], type_ignores=[]), str(path), "exec"), namespace)
    check = namespace["windows_audio_lifetime_phases"]
    positives = [phase_pair(), phase_pair(apartment="0x0", audio_control="main-apartment"),
                 phase_pair(apartment="0x1", audio_control="main-provider")]
    for output in positives:
        assert len(check(output)) == 2
    normal = phase_pair()
    lines = normal.splitlines()
    negatives = [
        "", lines[0], "\n".join(reversed(lines)), normal + "\n" + lines[1],
        phase_pair(com_result="0x800401F0"), phase_pair(owner_thread="0x13"),
        phase_pair(thread="0x0", owner_thread="0x0"),
        phase_pair(apartment="0x1", qualifier="0x1"), phase_pair(apartment="0x2"),
        phase_pair(qualifier="0x2"), phase_pair(audio_control="unknown"),
        normal.replace("owner-thread=0x0012", "owner-thread=invalid", 1),
        normal.replace("owner-thread=0x0012 ", "", 1),
        normal + "\n[windows-native] application-phase=application-object-destroyed",
        lines[0] + "\n" + lines[1].replace("thread=0x12", "thread=0x13")
            .replace("owner-thread=0x0012", "owner-thread=0x13"),
        lines[0] + "\n" + lines[1].replace("audio-control=baseline", "audio-control=main-provider"),
    ]
    for index, output in enumerate(negatives):
        try:
            check(output)
        except AssertionError:
            continue
        raise AssertionError("Unsafe audio lifetime fixture was accepted: " + str(index))
    print("[ok] source-only audio lifetime contract", len(positives), "positive /", len(negatives), "negative fixtures")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
