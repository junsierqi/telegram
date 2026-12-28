# Windows SQLite service runtime

The Windows acceptance environment uses an explicit project-owned CPython virtual
environment with SQLite 3.51.3. The preparation tool verifies the official archive,
DLL SHA256, SQLite source identity and the actual extension/DLL paths in a fresh
process. It copies the configured interpreter's matching `_sqlite3.pyd`; it does
not replace installed Python files. Existing configured Python dependencies are
available through `system_site_packages`.

The owned `Scripts/python.exe` is an exact copy of the configured actual CPython
executable with its matching core DLL and available adjacent runtime DLLs. The
standard Windows venv redirector launches another PID, which breaks the service's
existing readiness ownership check. A small hash-bound bootstrap retains
process-local DLL directory handles for the existing base installation's dependency
roots, including SSL dependencies, and selects the private SQLite extension.
Fresh-process verification checks actual launch/execution PID equality, SSL import
and loaded Python/SQLite DLL paths. It keeps the original service PID assertion.

From the repository root, using the configured Windows x64 CPython interpreter:

```powershell
python scripts/prepare_sqlite_runtime.py --target artifacts/service-sqlite-runtime
artifacts/service-sqlite-runtime/Scripts/python.exe scripts/validate_sqlite_runtime.py
artifacts/service-sqlite-runtime/Scripts/python.exe scripts/test_prepare_sqlite_runtime.py
```

Use that environment's `Scripts/python.exe` for the existing service entry point,
API validators and integration sweep. Existing service arguments remain unchanged.
In Windows CI, preparation follows the existing dependency installation and keeps
the configured Python 3.12 ABI. The verified environment is added to `GITHUB_PATH`
for subsequent steps. Linux and macOS retain their separately configured runtimes.

The target must be new or an exact matching owned runtime. Foreign directories,
linked paths, changed payloads/import prefixes and mismatched interpreter receipts
are rejected. Failed preparation is retained for inspection; choose a new target
after correcting the cause. The tool never recursively clears a directory. An
optional `--archive` accepts a locally retained copy of the same pinned official
archive and still checks its hash.

The ownership receipt uses schema 2 and binds the copied interpreter, DLLs,
bootstrap, prefix and SQLite payload. Earlier schema 1 redirector targets are
rejected and remain untouched; choose a fresh target for this preparation version.
The environment continues to depend on its configured base Python installation
for the standard library and shared packages. It is not a relocatable Python
distribution. No installed executable, DLL, global search path or OS setting is
changed.

SQLite keeps the existing `DELETE` journal, `FULL` synchronous setting, short-lived
connections and atomic row-diff snapshot writer. Account permissions, once receipts,
durable acknowledgement and client deadlines are unchanged. Use SQLite's backup
API for a live database, or close the service before copying its database. No WAL
companion-file or checkpoint contract is introduced.

The acceptance blocker included real service dispatches above the unchanged 3s
client deadline. Bounded alternating native trials passed 9/10 with the installed
runtime and 10/10 with the isolated candidate; this supports further verification
and does not establish a universal response-time guarantee. Original failures and
full integration/regression outcomes remain separate acceptance evidence.

## Reference UI verification profiles

Several existing native fixtures request DPR 1 or 2 and assert that exact device
ratio. On the measured Windows desktop, the unadjusted `QT_SCALE_FACTOR=1` child
has actual DPR 1.75. Retain that original failure separately from reference-profile
results. For fixtures requesting DPR 1/2, the acceptance harness uses child-only
`QT_ENABLE_HIGHDPI_SCALING=0` and `QT_FONT_DPI=96`; each original fixture retains
its requested `QT_SCALE_FACTOR`. An independent native Qt 6.11.3 HWND probe measured
actual DPR 1/2 and logical DPI 96 under these explicit profiles.

Record the child environment with the raw results. These are reference test
profiles, not normal desktop configuration or a system display change. Natural
175% desktop UI acceptance remains a separate check. Keep all original DPR,
canonical-text, permission, restart and timing assertions.

Native Qt JSON witnesses are UTF-8. Readers specify that encoding explicitly,
including on Windows systems whose default text encoding differs. Correct witness
bytes and a completed native operation must not be reinterpreted through the
machine's default code page.
