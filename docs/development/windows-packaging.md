# Windows desktop runtime packaging

Build the three existing executable targets (`app_desktop`, `app_chat` and
`telegram_like_client`) with the same configuration. The default source directory
remains `<BuildDir>/client/src/<Config>`. For a custom CMake runtime output, pass
`-RuntimeDir` explicitly to either existing packaging entrypoint. Absolute paths
are used directly; relative paths are resolved from the repository root.

```powershell
./scripts/validate_windows_package.ps1 -BuildDir build-release -Config Release `
    -RuntimeDir artifacts/runtime-release -DeployRuntime `
    -OutDir artifacts/windows-runtime-package
```

`BuildDir` still selects the actual CMake metadata used to locate Qt and the
Visual Studio redistributable files. `RuntimeDir` only selects the executable
payload source. Existing calls and positional parameter order remain compatible.
All three required executables must exist. Release runtime delivery retains the
Qt 6.11.3 deployment-tool/version checks, official x64 VC143 CRT files, PE checks,
license files, unchanged manifest fields, full payload checksums and ZIP checksum.
`-SkipQtDeploy` is developer staging and does not establish runtime delivery.

The package script also accepts the existing `-Installer` and `-IsccPath` options
for Inno Setup 6. The installer template, application identity, per-user setup,
metadata defaults and signing boundary remain unchanged. Actual owned local
installation, real API workflows and loaded Qt/CRT library paths, exact uninstall,
clean-OS testing, physical integration and signing require separate evidence.
Do not overwrite an existing user installation to perform acceptance checks.
