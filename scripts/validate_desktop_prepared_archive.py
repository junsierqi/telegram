"""Independently read actual Qt-produced ZIP fixtures with Python's ZIP parser."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile


def verify_archive_fixtures(directory: Path) -> dict:
    manifest = directory / 'archive-fixtures.json'
    data = json.loads(manifest.read_text(encoding='utf-8'))
    archives = data['archives']
    folder_manifest = directory / 'folder-archive-fixtures.json'
    if folder_manifest.exists():
        archives += json.loads(folder_manifest.read_text(encoding='utf-8'))['archives']
    if not archives:
        raise ValueError('No ZIP fixtures produced')
    entries = 0
    for case in archives:
        path = directory / case['file']
        if path.parent.resolve() != directory.resolve():
            raise ValueError('Fixture ZIP must be in its output directory')
        with zipfile.ZipFile(path) as archive:
            observed = archive.infolist()
            expected = case['entries']
            actual_names = [info.filename for info in observed]
            expected_names = [item['name'] for item in expected]
            if case.get('unordered', False):
                if len(set(actual_names)) != len(actual_names) or sorted(actual_names) != sorted(expected_names):
                    raise ValueError('Folder ZIP member set or duplicate paths differ')
                lookup = {item['name']: item for item in expected}
                expected = [lookup[name] for name in actual_names]
            elif actual_names != expected_names:
                raise ValueError('ZIP order, Unicode or duplicate naming differs')
            for info, item in zip(observed, expected):
                if info.file_size != item['size'] or info.compress_type != item['method']:
                    raise ValueError(f'ZIP size/method differs: {info.filename}')
                if not info.flag_bits & 0x800:
                    raise ValueError(f'UTF8 flag missing: {info.filename}')
                if 'directory' in item and (info.is_dir() != item['directory'] or bool(info.external_attr & 0x10) != item['directory']):
                    raise ValueError(f'ZIP directory flag differs: {info.filename}')
                digest = hashlib.sha256()
                with archive.open(info) as stream:
                    while block := stream.read(65536):
                        digest.update(block)
                if digest.hexdigest() != item['sha256']:
                    raise ValueError(f'ZIP cached content hash differs: {info.filename}')
                entries += 1
    result = dict(validation_type='fixture-only; independent Python ZIP/CRC parser',
                archives=len(archives), entries=entries,
                fixture_manifest_sha256=hashlib.sha256(manifest.read_bytes()).hexdigest())
    if folder_manifest.exists():
        result['folder_fixture_manifest_sha256'] = hashlib.sha256(folder_manifest.read_bytes()).hexdigest()
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, required=True)
    parser.add_argument('--qt-bin', type=Path)
    parser.add_argument('--output-dir', type=Path)
    args = parser.parse_args()
    env = os.environ.copy()
    if args.qt_bin:
        env['PATH'] = str(args.qt_bin) + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='prepared-archive-') as temporary:
        output = args.output_dir or Path(temporary)
        output.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(args.binary.resolve()), str(output.resolve())],
                       env=env, check=True, timeout=60)
        result = verify_archive_fixtures(output)
        if args.output_dir:
            (output / 'archive-validation.json').write_text(
                json.dumps(result, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(result))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
