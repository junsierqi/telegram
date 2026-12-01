"""Resolve stable source-catalog identifiers without shipping build inputs.

Catalog names retain their original identity and hashes. Only their physical
source locations change; runtime image/font/animation paths stay unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'client/src/app_desktop/assets'
SOURCE_DIRECTORIES = {
    'native/qrcodegen': ('third_party/qrcodegen', ('qrcodegen.cpp', 'qrcodegen.hpp', 'LICENSE-MIT.txt', 'provenance.json')),
    'native/contact/tools': ('tools/desktop_assets/native_contact', ('export.cpp', 'CMakeLists.txt')),
    'native/photo-editor/tools': ('tools/desktop_assets/native_photo_editor', ('export.cpp', 'CMakeLists.txt')),
    'native/ttl/tools': ('tools/desktop_assets/native_ttl', ('export.cpp', 'CMakeLists.txt')),
    'native/report/tools': ('tools/desktop_assets/native_report', ('export.cpp', 'CMakeLists.txt')),
    'native/sharing/tools': ('tools/desktop_assets/native_sharing', ('export.cpp', 'CMakeLists.txt')),
    'application/security/tools': ('tools/desktop_assets/security', ('export.cpp', 'CMakeLists.txt')),
    'application/peer_qr/tools': ('tools/desktop_assets/peer_qr', ('export.cpp', 'CMakeLists.txt')),
    'application/story_toasts/tools': ('tools/desktop_assets/story_toasts', ('export.cpp', 'CMakeLists.txt')),
}
SOURCE_FILES = {'native/countries.inc': 'client/src/countries/countries.inc'}


def desktop_asset_path(asset_root: Path, *parts: str | Path) -> Path:
    root = Path(asset_root).resolve()
    if not root.is_relative_to(ASSETS.resolve()):
        raise ValueError('Expected a desktop asset catalog root')
    for part in parts:
        value = Path(part)
        if value.is_absolute() or '..' in value.parts:
            raise ValueError('Expected a relative catalog identifier')
    candidate = root.joinpath(*parts).resolve()
    if not candidate.is_relative_to(root):
        raise ValueError('Catalog path escaped its root')
    logical = candidate.relative_to(ASSETS.resolve()).as_posix()
    if logical in SOURCE_FILES:
        result = (ROOT / SOURCE_FILES[logical]).resolve()
    else:
        result = candidate
        for prefix, (destination, _) in SOURCE_DIRECTORIES.items():
            old = ASSETS / prefix
            if candidate.is_relative_to(old):
                result = (ROOT / destination / candidate.relative_to(old)).resolve()
                break
    if not result.is_relative_to(ROOT.resolve()):
        raise ValueError('Source location escaped the workspace')
    return result


def catalog_file_names(asset_root: Path) -> set[str]:
    """Include registered source inputs when checking a complete catalog."""
    root = Path(asset_root).resolve()
    desktop_asset_path(root)  # Validate root before enumerating it.
    names = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}
    for prefix, (_, files) in SOURCE_DIRECTORIES.items():
        old = ASSETS / prefix
        if old.is_relative_to(root):
            for name in files:
                logical = (old / name).relative_to(root).as_posix()
                if desktop_asset_path(root, logical).is_file():
                    names.add(logical)
    for old in SOURCE_FILES:
        logical = ASSETS / old
        if logical.is_relative_to(root) and desktop_asset_path(root, logical.relative_to(root)).is_file():
            names.add(logical.relative_to(root).as_posix())
    return names
