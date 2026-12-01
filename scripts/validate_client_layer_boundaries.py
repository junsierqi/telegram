"""Enforce source boundaries; real no-Qt builds and service tests remain separate."""
from __future__ import annotations

import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]', re.M)
COMMENTS = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*', re.S)
OPTIONAL = ('animation', 'async', 'countries', 'downloads', 'emoji', 'exports', 'files',
            'media', 'presentation', 'privacy', 'storage', 'text', 'chat')
UI_CLASSES = ('QWidget', 'QDialog', 'QMainWindow', 'QPushButton', 'QAbstractButton',
              'QRadioButton', 'QCheckBox', 'QListWidget', 'QQuick', 'QQml')


def code_only(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        value = match.group()
        return value if value[0] in "\"'" else '\n' * value.count('\n') + ' '
    return COMMENTS.sub(replace, text)


def core_manifest(root: Path) -> list[Path]:
    def cmake_code(text: str) -> str:
        return re.sub(r'"(?:\\.|[^"\\])*"|#[^\n]*',
                      lambda m: m.group() if m.group().startswith('"') else '', text)
    definition = root / 'client/core/CMakeLists.txt'
    cmake_files = [definition, root / 'client/CMakeLists.txt', root / 'client/src/CMakeLists.txt']
    cmake_files += list((root / 'client/cmake').glob('*.cmake'))
    declaration_pattern = r'\badd_library\s*\(\s*client_core\s+(.*?)\)'
    sources_pattern = r'\btarget_sources\s*\(\s*client_core\s+(.*?)\)'
    library_pattern = r'\btarget_link_libraries\s*\(\s*client_core\s+(.*?)\)'
    paths: list[Path] = []
    for file in cmake_files:
        text = cmake_code(file.read_text(encoding='utf-8'))
        declarations = re.findall(declaration_pattern, text, re.S)
        if len(declarations) != (1 if file == definition else 0):
            raise AssertionError(f'Unexpected client_core declarations in {file}')
        for block in declarations + re.findall(sources_pattern, text, re.S):
            for token in re.findall(r'"[^"]+"|[^\s()]+', block):
                token = token.strip('"')
                if token in {'STATIC', 'PRIVATE', 'PUBLIC', 'INTERFACE'}:
                    continue
                if token.startswith('${core_sources}/') and file == definition:
                    token = token.replace('${core_sources}/', '../src/', 1)
                if '$' in token or Path(token).suffix not in {'.h', '.hpp', '.cpp', '.c'}:
                    raise AssertionError(f'Portable source expression needs explicit review: {token}')
                path = (file.parent / token).resolve()
                if not path.is_relative_to(root.resolve()) or not path.is_file():
                    raise AssertionError(f'Invalid portable source in {file}: {token}')
                paths.append(path)
        for block in re.findall(library_pattern, text, re.S):
            if re.search(r'Qt[56]::', block):
                raise AssertionError(f'Qt linked directly into portable core: {file}')
    return sorted(set(paths))


def resolve_include(root: Path, source: Path, name: str) -> Path | None:
    name = name.replace('\\', '/')
    for base in (source.parent, root / 'client/src', root / 'shared/include', root):
        path = (base / name).resolve()
        if path.is_file():
            if not path.is_relative_to(root.resolve()):
                raise AssertionError('Project include escapes the workspace')
            return path
    return None  # Compiler/toolchain headers are checked by actual builds.


def check_include(name: str, mode: str, local: bool = False) -> None:
    normal = name.replace('\\', '/')
    parts = {part.lower() for part in normal.split('/')}
    if 'app_desktop' in parts or (mode != 'mobile' and 'app_mobile' in parts):
        raise AssertionError(f'{mode} imports frontend: {name}')
    head = normal.split('/')[0]
    if mode == 'portable':
        lower_qt = re.match(r'q(global|object|widget|quick|qml|string|variant|image|pixmap|'
                            r'painter|font|color|core|gui|application|json|network|url|file|'
                            r'dir|thread|timer|bytearray)', head)
        if head.lower().startswith('qt') or (not local and (re.match(r'Q[A-Z]', head) or lower_qt)):
            raise AssertionError(f'Qt imported into portable core: {name}')
    else:
        if head.lower() == 'qtwidgets' or (not local and any(head.startswith(c) for c in UI_CLASSES
                                               if mode != 'mobile' or c not in {'QQuick', 'QQml'})):
            raise AssertionError(f'{mode} imports desktop/view toolkit: {name}')
        if mode != 'mobile' and head.lower().startswith(('qtquick', 'qtqml')):
            raise AssertionError(f'Common helper imports Quick/QML: {name}')


def walk_includes(root: Path, starts: list[Path], mode: str) -> int:
    pending = list(starts)
    visited: set[Path] = set()
    while pending:
        file = pending.pop().resolve()
        if file in visited:
            continue
        if not file.is_relative_to(root.resolve()):
            raise AssertionError('Source escapes workspace')
        visited.add(file)
        relative = file.relative_to(root.resolve()).as_posix()
        if '/app_desktop/' in '/' + relative or (mode != 'mobile' and '/app_mobile/' in '/' + relative):
            raise AssertionError(f'{mode} reaches frontend source: {relative}')
        text = code_only(file.read_text(encoding='utf-8'))
        for name in INCLUDE.findall(text):
            try:
                target = resolve_include(root, file, name)
                check_include(name, mode, local=target is not None)
                if target:
                    pending.append(target)
            except AssertionError as error:
                raise AssertionError(f'{relative}: {error}') from error
        if mode == 'portable':
            for line in text.splitlines():
                if re.match(r'^\s*#\s*include\b', line) and not INCLUDE.match(line):
                    raise AssertionError(f'Macro include needs explicit review: {relative}')
    return len(visited)


def negative_fixtures() -> int:
    # Exercise a real project-local include graph, including a hidden dependency.
    with tempfile.TemporaryDirectory(prefix='client-boundary-check-') as temp:
        root = Path(temp).resolve()
        source = root / 'client/src/core.cpp'
        source.parent.mkdir(parents=True)
        header = source.parent / 'helper.h'
        source.write_text('#include <QWidget>\n', encoding='utf-8')
        try:
            walk_includes(root, [source], 'portable')
        except AssertionError:
            pass
        else:
            raise AssertionError('Direct Qt import was accepted')
        source.write_text('#include "helper.h"\n', encoding='utf-8')
        cases = [('portable', '#include <string>\n', False),
                 ('portable', '#include <QObject>\n', True),
                 ('common', '#include <QString>\n', False),
                 ('common', '#include <QtWidgets/QWidget>\n', True),
                 ('mobile', '#include <QtQuick/QQuickItem>\n', False),
                 ('mobile', '#include <QDialog>\n', True)]
        for mode, body, should_fail in cases:
            header.write_text(body, encoding='utf-8')
            failed = False
            try:
                walk_includes(root, [source], mode)
            except AssertionError:
                failed = True
            if failed != should_fail:
                raise AssertionError(f'Boundary negative/positive fixture failed: {mode}')
        desktop = root / 'client/src/app_desktop/private.h'
        desktop.parent.mkdir()
        desktop.write_text('#include <string>\n', encoding='utf-8')
        header.write_text('#include "app_desktop/private.h"\n', encoding='utf-8')
        try:
            walk_includes(root, [source], 'portable')
        except AssertionError:
            return len(cases) + 2
        raise AssertionError('Transitive desktop import was accepted')


def main() -> None:
    manifest = core_manifest(ROOT)
    result: dict[str, object] = {
        'portable_manifest_files': len(manifest),
        'portable_project_include_closure': walk_includes(ROOT, manifest, 'portable'),
        'negative_and_positive_graph_fixtures': negative_fixtures(),
    }
    common = [p for folder in OPTIONAL for p in (ROOT / 'client/src' / folder).rglob('*')
              if p.is_file() and p.suffix in {'.h', '.hpp', '.cpp'}]
    result['optional_common_include_closure'] = walk_includes(ROOT, common, 'common')
    mobile = [p for p in (ROOT / 'client/src/app_mobile').rglob('*')
              if p.is_file() and p.suffix in {'.h', '.hpp', '.cpp'}]
    result['mobile_include_closure'] = walk_includes(ROOT, mobile, 'mobile')
    packaged = [p.relative_to(ROOT).as_posix() for p in
                (ROOT / 'client/src/app_desktop/assets').rglob('*') if p.is_file()
                and (p.suffix in {'.cpp', '.c', '.h', '.hpp'} or p.name == 'CMakeLists.txt')]
    if packaged:
        raise AssertionError(f'Build/source files in packaged assets: {packaged}')
    tracked = subprocess.check_output(['git', 'ls-files', '-z', '--', '.idea-to-code', 'server/data'],
                                      cwd=ROOT).decode('utf-8').split('\0')
    if any(p and p != 'server/data/README.md' for p in tracked):
        raise AssertionError('Runtime data or the skill ledger is tracked')
    result['scope'] = 'source boundaries only; real build, lifecycle, service and native SDK acceptance are separate'
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
