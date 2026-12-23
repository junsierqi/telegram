"""Check direct literal native-icon bindings; dynamic keys need runtime checks."""
from __future__ import annotations
import argparse
import base64
import hashlib
import json
from pathlib import Path
import re

if __package__:
    from .client_build_sources import client_cmake_text
else:
    from client_build_sources import client_cmake_text

ROOT = Path(__file__).resolve().parents[1]
PATTERNS = {
    'native_icon': r'desktop_assets::native_icon\(\s*"([^"\\]+)"\s*(?=[,)])',
    'top_bar': r'new NativeTopBarButton\(\s*"([^"\\]+)"',
    'menu': r'add_native_icon_menu_action\([^,\n]+,\s*"[^"]*",\s*"([^"\\]+)"',
    'top_bar_update': r'\bsetNativeIconKey\(\s*"([^"\\]+)"',
}


def inspect(root: Path) -> dict:
    icons = json.loads((root / 'client/src/app_desktop/assets/native/icon-map.json').read_text(encoding='utf-8'))
    assets = root / 'client/src/app_desktop/assets/application/controls'
    provenance = {}
    for catalog_name in ('manifest.json', 'archive_menu.json', 'chat_menus.json'):
        catalog = json.loads((assets / catalog_name).read_text(encoding='utf-8'))
        assert catalog.get('upstream_commit', catalog.get('commit')) == (
            'bf4f714036f21c750d535dab199c811b3f9bfdd4'
        ), f'Control catalog reference differs: {catalog_name}'
        if 'lib_ui_commit' in catalog:
            assert catalog['lib_ui_commit'] == 'caaa3f1eb20bab7ef838c6aea35db2397e8f3f07', (
                f'Control catalog lib_ui reference differs: {catalog_name}'
            )
        for item in catalog['assets']:
            relative, digest = item['path'], item['sha256']
            assert relative not in provenance or provenance[relative] == digest, (
                f'Control catalogs disagree: {relative}'
            )
            assert hashlib.sha256((assets / relative).read_bytes()).hexdigest() == digest, (
                f'Control catalog resource differs: {catalog_name}: {relative}'
            )
            provenance[relative] = digest
    cmake = client_cmake_text(root / 'client/src/CMakeLists.txt')
    for token in ('file(GLOB_RECURSE TELEGRAM_CONTROL_ASSETS CONFIGURE_DEPENDS',
                  '"${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls/*"',
                  'qt_add_resources(app_desktop desktop_control_assets PREFIX "/controls"',
                  'BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls"',
                  'FILES ${TELEGRAM_CONTROL_ASSETS})'):
        assert token in cmake, f'Control resource packaging missing: {token}'
    resolver = (root / 'client/src/app_desktop/desktop_assets.cpp').read_text(encoding='utf-8')
    overrides = re.findall(
        r'if\s*\(\s*key\s*==\s*QLatin1String\("([^"]+)"\)\s*\)\s*'
        r'return\s+QStringLiteral\("(:/controls/[^"]+)"\);', resolver)
    for key, resource in overrides:
        relative = resource.removeprefix(':/controls/')
        variants = [relative] if Path(relative).suffix else [
            relative + suffix + '.png' for suffix in ('', '@2x', '@3x')
        ]
        for variant in variants:
            assert variant in provenance, f'Control override lacks provenance: {key}: {variant}'
            assert hashlib.sha256((assets / variant).read_bytes()).hexdigest() == provenance[variant], (
                f'Control override resource differs: {key}: {variant}'
            )
        icons[key] = resource
    spoiler_assets = root / 'client/src/app_desktop/assets/native/spoiler'
    spoiler_manifest = json.loads((spoiler_assets / 'provenance.json').read_text(encoding='utf-8'))
    spoiler_provenance = {item['path']: item['sha256'] for item in spoiler_manifest['source_masks']}
    spoiler_overrides = re.findall(r'if\(key==QLatin1String\("([^"]+)"\)\) return QStringLiteral\("(:/native/spoiler/[^"]+)"\);', resolver)
    for key, resource in spoiler_overrides:
        relative = resource.removeprefix(':/native/spoiler/')
        variants = [relative] if Path(relative).suffix else [relative + suffix + '.png' for suffix in ('', '@2x', '@3x')]
        for variant in variants:
            assert variant in spoiler_provenance, f'Spoiler override lacks provenance: {key}: {variant}'
            assert hashlib.sha256((spoiler_assets / variant).read_bytes()).hexdigest() == spoiler_provenance[variant], f'Spoiler override resource differs: {key}: {variant}'
        icons[key] = resource
    main = (root / 'client/src/app_desktop/main.cpp').read_text(encoding='utf-8')
    help_catalog_path = root / 'client/src/app_desktop/assets/application/keys_legend/catalog.json'
    help_catalog = json.loads(help_catalog_path.read_text(encoding='utf-8'))
    help_overrides = re.findall(
        r'if\(key_=="([^"]+)"\)\s*\{\s*desktop_ui::nativeSettingsHelpIcon\("([^"]+)"', main)
    shared_media = root / 'client/src/app_desktop/assets/application/shared_media'
    shared_media_manifest = json.loads((shared_media / 'manifest.json').read_text(encoding='utf-8'))
    shared_media_overrides = re.findall(
        r'if\s*\(\s*key\s*==\s*QLatin1String\("([^"]+)"\)\s*\)\s*'
        r'return\s+QStringLiteral\("(:/application/shared_media/[^"]+)"\);', resolver)
    for key, resource in shared_media_overrides:
        relative = resource.removeprefix(':/application/shared_media/')
        variants = [relative] if Path(relative).suffix else [
            relative + suffix + '.png' for suffix in ('', '@2x', '@3x')
        ]
        assert 'PREFIX "/application/shared_media"' in cmake, 'Shared-media resource prefix missing'
        for variant in variants:
            assert variant in shared_media_manifest['files'], f'Shared-media provenance missing: {variant}'
            expected = shared_media_manifest['files'][variant]['sha256']
            assert hashlib.sha256((shared_media / variant).read_bytes()).hexdigest() == expected, (
                f'Shared-media resource differs: {key}: {variant}'
            )
            assert f'app_desktop/assets/application/shared_media/{variant}' in cmake, (
                f'Shared-media resource is not packaged: {variant}'
            )
        icons[key] = resource
    help_renderer = (root / 'client/src/app_desktop/desktop_keys_legend.cpp').read_text(encoding='utf-8')
    for key, slot in help_overrides:
        assert 'desktop_keys_legend_assets PREFIX "/keys_legend"' in cmake
        assert 'assets/application/keys_legend/catalog.json' in cmake
        assert 'QFile f(":/keys_legend/catalog.json")' in help_renderer
        assert 'nativeSettingsHelpIcon(const QString& key,const QColor& color)' in help_renderer
        mask = help_catalog['masks'][slot]
        if 'svg' in mask:
            variants = [(mask['source'] + '.svg', mask['svg'])]
        else:
            variants = [(mask['source'] + suffix + '.png', data)
                        for suffix, data in zip(('', '@2x', '@3x'), mask['png'], strict=True)]
        for path, data in variants:
            source = 'Telegram/Resources/icons/' + path
            assert hashlib.sha256(base64.b64decode(data)).hexdigest() == help_catalog['source_inputs'][source], source
        icons[key] = ':/keys_legend/catalog.json#' + slot
    sites = []
    for source in sorted((root / 'client/src/app_desktop').rglob('*.cpp')):
        code = source.read_text(encoding='utf-8')
        for kind, pattern in PATTERNS.items():
            for match in re.finditer(pattern, code):
                sites.append(dict(file=source.relative_to(root).as_posix(),
                                  line=code.count('\n', 0, match.start()) + 1,
                                  kind=kind, key=match.group(1)))
    assert sites, 'No native icon call sites found; check project root/parser.'
    missing = [site for site in sites if site['key'] not in icons]
    return dict(validation_type='source-only', literal_sites=len(sites),
                control_overrides_verified=len(overrides),
                spoiler_overrides_verified=len(spoiler_overrides),
                source_help_overrides_verified=len(help_overrides),
                shared_media_overrides_verified=len(shared_media_overrides),
                unique_keys=len({site['key'] for site in sites}), unmapped=missing,
                dynamic_keys_verified=False, pixel_parity_accepted=False)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--report-json', type=Path)
    args = parser.parse_args()
    report = inspect(args.root.resolve())
    if args.report_json:
        args.report_json.parent.mkdir(parents=True, exist_ok=True)
        args.report_json.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for site in report['unmapped']:
        print(f"[FAIL] {site['file']}:{site['line']}: unmapped native key {site['key']}")
    print(f"{report['literal_sites']} literal native bindings / {report['unique_keys']} keys; "
          f"{len(report['unmapped'])} unmapped; dynamic calls and pixel parity unverified")
    return 1 if report['unmapped'] else 0


if __name__ == '__main__':
    raise SystemExit(main())
