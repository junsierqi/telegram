# Windows native smoke diagnostics

The MSVC x64 App enables bounded stack observations for the existing
`--ui-photo-album-forward-smoke` and `--ui-pinned-messages-smoke` entry points.
Ordinary launches and other smoke entry points leave the diagnostic disabled.
The module belongs to desktop test support; it adds no dependency to `client_core`
or the Python service.

A vectored callback records first-chance access violations and always returns
`EXCEPTION_CONTINUE_SEARCH`. A reported event may subsequently be handled by the
application, so it is not itself proof of an unhandled crash. The original exit
code and the surrounding workflow log determine the result. The stateless callback
lives in the EXE and remains installed until process exit, including late Qt/DLL
teardown; it never captures a destroyed diagnostic object.

Before QApplication construction, a worker holds a handle to its own main thread.
If construction has not completed after 30 seconds, it briefly suspends that thread,
captures its context and immediately resumes it before formatting or unwinding.
Startup completion cancels this one-shot observation. RAII joins the worker and
closes its event/thread handles. A sample does not establish a deadlock or change
the existing native process's 120-second timeout. No context is applied back to
the thread. Stack walking after resume is best effort; unreadable frames end the
sample under a guard limited to diagnostic reads.

Output contains a phase, thread identifier, instruction addresses, module bases,
relative offsets and module basenames, with at most 32 frames per observation and
64 first-chance events per process. Raw fixed-buffer writes avoid Qt, heap and
stdio stream locks. Mapping names come from the own-process mapped-file query,
without a symbol server or debugger installation. Diagnostic read faults do not
recursively report themselves. No memory dump, stack contents, arguments, account
data or credentials are emitted.

The actual App also accepts the explicit test-only
`--native-windows-diagnostics-control MODE` before creating QApplication. Modes
`normal`, `disabled`, `handled-av`, `unhandled-av`, `disabled-av` and `startup-stall`
exercise lifecycle and exception dispatch in owned processes. Invalid modes return
2. Unhandled fault controls retain `0xC0000005`; handled faults return 0. The short
stall fixture uses a 50 ms observation and 250 ms wait to prove that its owner is
resumed; it does not change real workflow deadlines. Only fault fixtures suppress
their own Windows error-reporting dialog, without changing system configuration.

Run the Windows-only check with an MSVC x64 App and its Qt bin directory:

```powershell
python scripts/validate_windows_native_diagnostics.py --binary PATH_TO_APP --qt-bin PATH_TO_QT_BIN --evidence-dir NEW_EVIDENCE_DIRECTORY
```

The sweep routes the App, Qt path, Windows platform boundary and separate evidence
directory. It records actual numeric exits and checks that a private fixture
argument is absent from output. Fault/stall fixtures prove diagnostic capability;
they are not reproductions or fixes of hosted failures.

The motivating exact CI head `2a9194e` produced 334 passes, two failures and
49 skips: video-files/first exited `0xC0000005` after its functional marker, while
pinned SQLite-normal timed out with only the QApplication-begin marker. The same
two workflows passed locally on `a1995d9`. Their causes remain open until actual
hosted stack evidence supports a repair and the original workflows pass there.

API contracts: [vectored exception registration](https://learn.microsoft.com/en-us/windows/win32/api/errhandlingapi/nf-errhandlingapi-addvectoredexceptionhandler),
[thread context capture](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getthreadcontext),
[x64 virtual unwind](https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-rtlvirtualunwind),
and [mapped-file names](https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getmappedfilenamea).

Windows CI runs the original `video-files` and SQLite `normal` pinned workflows
as independent probes after its existing native checks and before the full sweep.
Each probe preserves its nonzero result; the second probe and full sweep also run
after a failure. An `always()` upload publishes only the probe logs and process
status records as `windows-native-diagnostic-probes` before the full sweep starts.
This allows exact-head stack observations to be read while overall regression
continues. Existing complete Windows evidence remains separately retained.
Source wiring checks do not substitute for actual hosted execution or a causal fix.

Exact head `abc2f76` early evidence retained a successful video-files exit and a
120-second pinned SQLite startup timeout. Its sampled QtGui RVA `0x9ccc8`
corresponds to the instruction after `MessageBoxW` in the local Qt 6.11.3 DLL;
the Qt source displays that dialog when platform integration cannot initialize.
Hosted/local DLL identity has not been independently matched, so this is a
callsite correlation. The pinned harness also hardcoded a local Qt root while
CI installs elsewhere, a separate confirmed configuration defect.

The pinned harness now accepts `--qt-bin` and derives DLL/plugin directories from
that runtime. Early CI and the full sweep both supply the installed Qt path.
`TELEGRAM_QT_BIN` and the previous local default remain available for direct
invocations. Missing bin/platform-plugin directories fail before fixtures launch;
the success manifest retains selected paths. Native assertions and the original
120-second deadline remain unchanged. Actual new-head hosted execution is still
required to close the timeout cause; one video success does not close its older
intermittent access violation.

## Actual application phases and explicit audio lifetime trials

TASK-458 adds `exception-pc`, `parameters` and, only when at least two exception
parameters exist, numeric `access` and `address` fields to the existing AV header.
The observer still uses fixed buffers, bounded events/frames and original
`EXCEPTION_CONTINUE_SEARCH`; it does not read faulted memory or query COM.
Read/write/execute and missing-parameter controls are software exception fixtures,
not malformed media or reproductions of the hosted failure. See Microsoft's
[exception record contract](https://learn.microsoft.com/en-us/windows/desktop/api/winnt/ns-winnt-exception_record).

Only the existing photo-forward/pinned native test entries enable ordinary
application phase callbacks. They record construction, ready, about-to-quit and
QObject destruction, with current/owned thread IDs and the numeric HRESULT,
apartment type and qualifier from
[CoGetApartmentType](https://learn.microsoft.com/en-us/windows/win32/api/combaseapi/nf-combaseapi-cogetapartmenttype).
An uninitialized apartment is an observation, not automatically a diagnostic
failure. The destruction observer is connected before the trial or players
initialize Qt's application-static multimedia holder. These queries run outside
the exception callback and introduce no dump, account data or argument logging.

For those explicit native tests only, `TELEGRAM_NATIVE_AUDIO_LIFETIME_CONTROL`
accepts empty/`baseline`, `main-apartment` or `main-provider`. Other values fail
the explicit native test without echoing their contents. Normal application
launches ignore the variable. The apartment trial balances a successful
`CoInitializeEx` after QApplication destruction. The provider trial connects only
the public `QMediaDevices::audioOutputsChanged` signal on the application thread;
its monitor is destroyed before QApplication. It does not construct the project's
camera/device model or change devices, volume, acceleration or system settings.

Windows CI keeps both original probes unchanged, then runs two independent
original `video-files` trials with this selector and separate evidence folders.
Nonzero exits remain failures; early log/status upload and the full sweep run
after failures. Current build/runtime/hosted outcomes belong to the ledger.
Neither local trial success nor a different apartment state proves a causal fix.
The earlier main-thread playback fixture did not match the real worker's audio
creation; the corrected owned worker fixture also exited zero in all six local
processes. Exact `0823edae` full pinned checks passed with the selected Qt runtime,
while its original video workflow still exited `0xC0000005` during Qt teardown.
The latter remains unresolved pending actual original hosted observations and a
verified correction.
