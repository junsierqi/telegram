"""Collect real client build modules for source-only repository checks.

This reads quoted local includes; it is not a CMake interpreter. Platform and
dependency behavior still requires actual toolchain/configure/build evidence.
"""
from pathlib import Path
import re


def client_cmake_text(entry: Path) -> str:
    entry = Path(entry).resolve()
    source_root = entry.parent
    module_root = (source_root.parent / 'cmake').resolve()
    pattern = re.compile(
        r'^\s*include\("\$\{(CMAKE_CURRENT_SOURCE_DIR|CMAKE_CURRENT_LIST_DIR|PROJECT_SOURCE_DIR)\}'
        r'/([^"\n]+\.cmake)"\)',
        re.MULTILINE,
    )
    seen: set[Path] = set()
    parts: list[str] = []

    def collect(path: Path) -> None:
        if path in seen:
            return
        seen.add(path)
        text = path.read_text(encoding='utf-8')
        parts.append('# Source definition: ' + path.name + '\n' + text)
        directories = {
            'CMAKE_CURRENT_SOURCE_DIR': source_root,
            'CMAKE_CURRENT_LIST_DIR': path.parent,
            'PROJECT_SOURCE_DIR': source_root.parents[1],
        }
        for variable, relative in pattern.findall(text):
            dependency = (directories[variable] / relative).resolve()
            if dependency.is_relative_to(module_root):
                collect(dependency)

    collect(entry)
    return '\n'.join(parts)
