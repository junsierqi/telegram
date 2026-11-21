"""Import the pinned English Windows shortcut catalog, not a product version."""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PIN = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'
TARGET = ROOT / 'client/src/app_desktop/assets/application/shortcuts'
SOURCES = {
    'page': 'Telegram/SourceFiles/settings/sections/settings_shortcuts.cpp',
    'strings': 'Telegram/Resources/langs/lang.strings',
    'defaults': 'Telegram/SourceFiles/core/shortcuts.cpp',
    'commands': 'Telegram/SourceFiles/core/shortcuts.h',
}


def catalog(source):
    strings = {k: json.loads('"' + v + '"') for k, v in re.findall(
        r'^"([^"\n]+)"\s*=\s*"((?:\\.|[^"\\])*)";', source['strings'], re.M)}
    block = source['page'].split('[[nodiscard]] std::vector<Labeled> Entries()', 1)[1]
    block = block.split('[[nodiscard]] QStringList KeyWords', 1)[0].split('return {', 1)[1]
    rows, section = [], 0
    for line in block.splitlines():
        if line.strip() == 'separator,':
            section += 1
            continue
        match = re.search(r'\{ C::(\w+),\s*(?:tr::(\w+)\(\)|(pinned|account|folder)\((\d+)\))\s*\}', line)
        if not match:
            continue
        command, key, dynamic, index = match.groups()
        if dynamic:
            key = {'pinned': 'lng_shortcuts_chat_pinned_n', 'account': 'lng_shortcuts_show_account_n',
                   'folder': 'lng_shortcuts_show_folder_n'}[dynamic]
        label = strings[key].replace('{index}', index) if index else strings[key]
        rows.append(dict(command=command, label=label, section=section, defaults=[]))
    assert len(rows) == 59 and section == 12, 'The upstream catalog changed; review the parser.'
    defaults = source['defaults'].split('void Manager::fillDefaults()', 1)[1].split('void Manager::writeDefaultFile()', 1)[0]
    for key, command in re.findall(r'set\(u"((?:\\.|[^"\\])*)"_q\s*,\s*Command::(\w+)\)', defaults):
        for row in rows:
            if row['command'] == command:
                row['defaults'].append(json.loads('"' + key + '"'))
    assert 'Platform::IsMac() ? u"meta"_q : u"ctrl"_q' in defaults
    assert 'u"%1+shift+down"_q.arg(ctrl) , Command::FolderNext' in defaults
    assert 'u"%1+shift+up"_q.arg(ctrl)   , Command::FolderPrevious' in defaults
    folders = source['commands'].split('constexpr auto kShowFolder = {', 1)[1].split('};', 1)[0]
    indexed = re.findall(r'Command::(\w+)', folders)
    assert len(indexed) == 8
    for row in rows:
        if row['command'] in indexed:
            row['defaults'].append(f'Ctrl+{indexed.index(row["command"]) + 1}')
        if row['command'] == 'FolderNext':
            row['defaults'].append('Ctrl+Shift+Down')
        if row['command'] == 'FolderPrevious':
            row['defaults'].append('Ctrl+Shift+Up')
    return dict(platform='windows', entries=rows, strings={
        'title': strings['lng_settings_shortcuts'], 'recording': strings['lng_shortcuts_recording'],
        'reset': strings['lng_shortcuts_reset'], 'reset_sure': strings['lng_shortcuts_reset_sure'],
        'add_another': strings['lng_shortcuts_add_another'], 'empty': strings['lng_search_tab_no_results']})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    git = ['git', '-C', str(args.reference_root)]
    assert subprocess.check_output(git + ['rev-parse', 'HEAD'], text=True).strip() == PIN
    source, provenance = {}, []
    for name, path in SOURCES.items():
        data = subprocess.check_output(git + ['show', f'{PIN}:{path}'])
        subprocess.run(git + ['diff', '--quiet', '--', path], check=True)
        assert (args.reference_root / path).read_text(encoding='utf-8-sig') == data.decode('utf-8-sig').replace('\r\n', '\n'), path
        source[name] = data.decode('utf-8-sig')
        provenance.append(dict(path=path, sha256=hashlib.sha256(data).hexdigest()))
    payload = {'catalog.json': (json.dumps(catalog(source), ensure_ascii=False, indent=2) + '\n').encode('utf-8')}
    masks = []
    for icon in ('shortcut', 'topics', 'restore', 'delete'):
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            path = f'Telegram/Resources/icons/menu/{icon}{suffix}.png'
            data = subprocess.check_output(git + ['show', f'{PIN}:{path}'])
            assert (args.reference_root / path).read_bytes() == data, path
            name = icon + suffix + '.png'
            payload[name] = data
            masks.append(dict(path=name, upstream_path=path, sha256=hashlib.sha256(data).hexdigest()))
    payload['manifest.json'] = (json.dumps(dict(upstream_commit=PIN, sources=provenance,
        masks=masks, license='GPL-3.0-or-later', catalog_sha256=hashlib.sha256(payload['catalog.json']).hexdigest()), indent=2) + '\n').encode()
    payload['NOTICE.md'] = (f'# Keyboard shortcut catalog\n\nDerived from Telegram Desktop commit {PIN}.\n'
        'English labels, command order and Windows defaults retain upstream provenance.\n'
        'Twelve original menu PNG masks are unchanged upstream bytes at1/2/3x.\n'
        'Copyright their Telegram Desktop authors; GPL-3.0-or-later.\n'
        f'See https://github.com/telegramdesktop/tdesktop/blob/{PIN}/LEGAL.\n').encode()
    if args.verify_only:
        assert {p.name for p in TARGET.iterdir() if p.is_file()} == set(payload)
        for name, data in payload.items():
            assert (TARGET / name).read_bytes() == data, name
    else:
        TARGET.mkdir(parents=True, exist_ok=True)
        for name, data in payload.items():
            (TARGET / name).write_bytes(data)
    print('Verified59 shortcut commands/13sections and pinned Windows defaults.' if args.verify_only
          else 'Imported59 shortcut commands/13sections with separate provenance.')


if __name__ == '__main__':
    main()
