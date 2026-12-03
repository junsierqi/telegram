# Python tool entry points

Run repository tools from the repository root. Tools that import other scripts support both forms:

```powershell
python scripts/import_desktop_native_contact_icons.py --help
python -m scripts.import_desktop_native_contact_icons --help
```

Use relative imports when `__package__` is set and the existing absolute local imports for direct execution. Keep both branches explicit; avoid changing `sys.path` or catching `ImportError`, which can conceal a missing dependency inside the imported module. Preserve aliases and defer function-local imports when required by the existing tool.

`--help` checks argument parsing and eager imports only. Validate affected commands and their output contracts separately. Import tools may regenerate assets when invoked without `--help`; use a separate output directory and retain upstream source provenance. A successful help command does not verify generated artwork or product UI.
