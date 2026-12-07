"""Import the unchanged source masks consumed by Archive drawer and menu actions."""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMMIT = "bf4f714036f21c750d535dab199c811b3f9bfdd4"
UI_COMMIT = "caaa3f1eb20bab7ef838c6aea35db2397e8f3f07"
TARGET = ROOT / "client/src/app_desktop/assets/application/controls"
NOTICE = (
    "Archive drawer and contextual menus retain unchanged menu/archive_open, "
    "menu/move_to_menu, menu/move_from_menu and menu/faq PNG masks at1x/2x/3x. "
    "archive_menu.json records the pinned source bytes, consumers and the original "
    "5000ms move explanation with364px preferred toast width. Other native and "
    "controls extension groups retain their separate provenance."
)


def check_revision(root: Path, expected: str) -> None:
    revision = subprocess.check_output(
        ["git", "-C", str(root), "rev-parse", "HEAD"], text=True,
    ).strip()
    if revision != expected:
        raise ValueError("The resource reference must match its pinned commit")


def original(root: Path, commit: str, source: str) -> bytes:
    content = subprocess.check_output(["git", "-C", str(root), "show", f"{commit}:{source}"])
    physical = root / source
    if physical.read_bytes() != content:
        if source.endswith(".png") or physical.read_text(encoding="utf-8-sig") != content.decode(
            "utf-8-sig",
        ).replace("\r\n", "\n"):
            raise ValueError(f"The physical reference differs from the pinned source: {source}")
        subprocess.run(["git", "-C", str(root), "diff", "--quiet", "--", source], check=True)
    return content


def payload(reference: Path) -> dict[str, bytes]:
    check_revision(reference, COMMIT)
    ui = reference / "Telegram/lib_ui"
    check_revision(ui, UI_COMMIT)
    prepared: dict[str, bytes] = {}
    assets = []
    consumers = []
    for name in ("archive_open", "move_to_menu", "move_from_menu", "faq"):
        for suffix in ("", "@2x", "@3x"):
            path = f"menu_{name}{suffix}.png"
            source = f"Telegram/Resources/icons/menu/{name}{suffix}.png"
            content = original(reference, COMMIT, source)
            prepared[path] = content
            assets.append({
                "path": path, "source": source,
                "sha256": hashlib.sha256(content).hexdigest(), "bytes": len(content),
            })
    sources = (
        (reference, "tdesktop", COMMIT, "Telegram/SourceFiles/window/window_main_menu.cpp",
         ("tr::lng_archived_name()", "&st::menuIconArchiveOpen")),
        (reference, "tdesktop", COMMIT, "Telegram/SourceFiles/window/window_peer_menu.cpp",
         ("void Filler::fillArchiveActions()", "kArchivedToastDuration = crl::time(5000)",
          "&st::windowArchiveToast", "tr::lng_context_archive_to_menu_info(tr::now)")),
        (reference, "tdesktop", COMMIT, "Telegram/SourceFiles/ui/menu_icons.style",
         ('"menu/archive_open"', '"menu/move_to_menu"', '"menu/move_from_menu"', '"menu/faq"')),
        (reference, "tdesktop", COMMIT, "Telegram/SourceFiles/window/window.style",
         ("windowArchiveToast: Toast(defaultToast)", "minWidth: boxWideWidth", "maxWidth: boxWideWidth")),
        (reference, "tdesktop", COMMIT, "Telegram/Resources/langs/lang.strings",
         ('"lng_context_archive_to_menu_info"',
          r"Archive moved to the main menu!\nRight click the archive button to return the Archive to your chat list.")),
        (ui, "lib_ui", UI_COMMIT, "ui/layers/layers.style", ("boxWideWidth: 364px",)),
    )
    for root, repository, commit, source, needles in sources:
        content = original(root, commit, source)
        text = content.decode("utf-8-sig")
        if not all(needle in text for needle in needles):
            raise ValueError(f"The Archive source consumer no longer matches its contract: {source}")
        consumers.append({
            "repository": repository, "commit": commit, "source": source,
            "sha256": hashlib.sha256(content).hexdigest(),
        })
    prepared["archive_menu.json"] = (json.dumps({
        "commit": COMMIT, "lib_ui_commit": UI_COMMIT, "license": "GPL-3.0-or-later",
        "assets": assets, "style_consumers": consumers,
        "move_feedback": {"duration_ms": 5000, "preferred_width": 364},
    }, indent=2) + "\n").encode("utf-8")
    return prepared


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-root", type=Path, required=True)
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    try:
        prepared = payload(args.reference_root)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    notice_path = TARGET / "NOTICE.md"
    notice = notice_path.read_text(encoding="utf-8")
    if args.verify_only:
        for name, content in prepared.items():
            if (TARGET / name).read_bytes() != content:
                raise ValueError(f"The Archive resource differs from its source: {name}")
        if NOTICE not in notice:
            raise ValueError("Archive resource attribution is missing")
    else:
        for name, content in prepared.items():
            path = TARGET / name
            if not path.exists() or path.read_bytes() != content:
                path.write_bytes(content)
        if NOTICE not in notice:
            notice_path.write_text(notice.rstrip() + "\n\n" + NOTICE + "\n", encoding="utf-8", newline="\n")
    print("[ok] Archive menu masks and source consumers match their scoped pinned provenance")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
