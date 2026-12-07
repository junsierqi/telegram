"""Write an authoritative snapshot using only changed rows of existing SQLite tables."""

from __future__ import annotations

import re
import sqlite3
from collections import Counter, defaultdict, deque
from collections.abc import Iterable, Mapping, Sequence

_IDENTIFIER = r"[A-Za-z_][A-Za-z0-9_]*"
_INSERT = re.compile(
    rf"\s*INSERT\s+INTO\s+({_IDENTIFIER})(?:\s*\(([^)]+)\))?"
    r"\s*VALUES\s*\(([^)]+)\)\s*",
    re.IGNORECASE,
)


def replace_snapshot_rows(
    connection: sqlite3.Connection,
    statement: str,
    parameters: Iterable[Sequence[object] | Mapping[str, object]],
) -> None:
    """Retain equal rows while preserving original binding and constraint checks.

    The caller owns the transaction and rollback. State's snapshot tables all use
    SQLite rowids. Matching primary keys update in place to preserve record order;
    rowids address those updates and removals.
    No committed-row memo survives the transaction or masks external SQL edits.
    """
    if not connection.in_transaction:
        raise RuntimeError("Snapshot rows require an existing transaction")
    match = _INSERT.fullmatch(statement)
    if match is None:
        raise ValueError("Expected a single snapshot INSERT statement")
    table, column_text, binding_text = match.groups()
    columns = [column.strip() for column in column_text.split(",")] if column_text is not None else [
        row[1] for row in connection.execute(f'PRAGMA table_info("{table}")')
    ]
    bindings = [binding.strip() for binding in binding_text.split(",")]
    if not columns or len(columns) != len(bindings) or any(
        re.fullmatch(_IDENTIFIER, column) is None for column in columns
    ):
        raise ValueError("Invalid snapshot columns")
    if any(binding != "?" and re.fullmatch(rf":{_IDENTIFIER}", binding) is None
           for binding in bindings):
        raise ValueError("Invalid snapshot bindings")
    rows = list(parameters)
    quoted_columns = ", ".join(f'"{column}"' for column in columns)
    stored = connection.execute(f'SELECT rowid, {quoted_columns} FROM "{table}"').fetchall()
    stored_values = [tuple(row[1:]) for row in stored]
    try:
        if "?" in bindings and any(isinstance(row, Mapping) for row in rows):
            raise ValueError("Positional bindings require sequences")
        values = [tuple(row[binding[1:]] for binding in bindings) if isinstance(row, Mapping)
                  else tuple(row) for row in rows]
        if any(len(row) != len(columns) for row in values):
            raise ValueError("Snapshot binding length mismatch")
        if any(type(value) not in (type(None), bool, int, float, str, bytes)
               for row in values for value in row):
            raise TypeError("Adapter-backed bindings require SQLite validation")
        desired = Counter(values)
        existing = Counter(stored_values)
    except (KeyError, TypeError, ValueError):
        # Let SQLite raise its original binding error (or accept a non-hashable
        # buffer) inside the caller's transaction, without inventing success.
        connection.execute(f'DELETE FROM "{table}"')
        connection.executemany(statement, rows)
        return
    if existing == desired:
        return

    remaining = desired.copy()
    removed = []
    for stored_row, value in zip(stored, stored_values):
        if remaining[value]:
            remaining[value] -= 1
        else:
            removed.append((stored_row[0],))
    reusable = existing.copy()
    added = []
    added_values = []
    for row, value in zip(rows, values):
        if reusable[value]:
            reusable[value] -= 1
        else:
            added.append(row)
            added_values.append(value)
    updates = []
    schema = connection.execute(f'PRAGMA table_info("{table}")').fetchall()
    primary = sorted((column for column in schema if column[5]), key=lambda column: column[5])
    positions = {column.casefold(): index for index, column in enumerate(columns)}
    if primary and all(column[1].casefold() in positions for column in primary):
        key_positions = [positions[column[1].casefold()] for column in primary]
        removed_ids = {row[0] for row in removed}
        candidates = defaultdict(deque)
        for stored_row, value in zip(stored, stored_values):
            if stored_row[0] in removed_ids:
                candidates[tuple(value[index] for index in key_positions)].append(stored_row[0])
        unmatched = []
        for row, value in zip(added, added_values):
            matches = candidates.get(tuple(value[index] for index in key_positions))
            if matches:
                rowid = matches.popleft()
                updates.append((*value, rowid))
                removed_ids.remove(rowid)
            else:
                unmatched.append(row)
        removed = [row for row in removed if row[0] in removed_ids]
        added = unmatched
    if removed:
        if len(removed) == len(stored):
            connection.execute(f'DELETE FROM "{table}"')
        else:
            connection.executemany(f'DELETE FROM "{table}" WHERE rowid = ?', removed)
    if updates:
        assignments = ", ".join(f'"{column}" = ?' for column in columns)
        connection.executemany(f'UPDATE "{table}" SET {assignments} WHERE rowid = ?', updates)
    if added:
        connection.executemany(statement, added)
