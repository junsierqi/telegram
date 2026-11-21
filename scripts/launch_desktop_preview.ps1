param([string]$Binary = '', [switch]$Dark, [switch]$Login, [switch]$ResolveOnly)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $Binary) {
    # Prefer the optimized UI after checking its source freshness. A later
    # Debug edit/build must never silently launch an older Release program.
    $previewInputs = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'client\src') -Recurse -File |
        Where-Object { $_.Extension -in '.cpp', '.h', '.hpp' -and $_.Name -notmatch '_tests?\.cpp$' })
    $previewInputs += @(Get-ChildItem -LiteralPath (Join-Path $projectRoot 'client\src\app_desktop\assets') -Recurse -File)
    foreach ($previewCMake in @('CMakeLists.txt', 'client\CMakeLists.txt', 'client\src\CMakeLists.txt')) {
        $previewCMakePath = Join-Path $projectRoot $previewCMake
        if (Test-Path -LiteralPath $previewCMakePath -PathType Leaf) { $previewInputs += Get-Item -LiteralPath $previewCMakePath }
    }
    $previewLatest = $previewInputs | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    $previewCandidates = @()
    $previewVerifiedFallback = ''
    $previewPointer = Join-Path $projectRoot 'artifacts\desktop-preview-current.json'
    if (Test-Path -LiteralPath $previewPointer -PathType Leaf) {
        $previewPackage = Get-Content -LiteralPath $previewPointer -Raw | ConvertFrom-Json
        $previewPackageBinary = [IO.Path]::GetFullPath((Join-Path $projectRoot $previewPackage.binary))
        $previewWorkspacePrefix = [IO.Path]::GetFullPath($projectRoot).TrimEnd('\') + '\'
        if (-not $previewPackageBinary.StartsWith($previewWorkspacePrefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'The current preview must be inside this workspace.'
        }
        if (Test-Path -LiteralPath $previewPackageBinary -PathType Leaf) {
            if ((Get-FileHash -LiteralPath $previewPackageBinary -Algorithm SHA256).Hash -ne $previewPackage.sha256) {
                throw 'The current preview binary does not match its verified package.'
            }
            $previewCandidates += $previewPackageBinary
            $previewVerifiedFallback = $previewPackageBinary
        }
    }
    foreach ($previewBuild in @('build-qt6113', 'build-codex-verify')) {
        foreach ($previewConfiguration in @('Release', 'Debug')) {
            $previewCandidates += Join-Path $projectRoot "$previewBuild\client\src\$previewConfiguration\app_desktop.exe"
        }
    }
    foreach ($previewCandidate in $previewCandidates) {
        if (Test-Path -LiteralPath $previewCandidate -PathType Leaf) {
            $previewExecutable = Get-Item -LiteralPath $previewCandidate
            if (-not $previewLatest -or $previewExecutable.LastWriteTimeUtc -ge $previewLatest.LastWriteTimeUtc) { $Binary = $previewExecutable.FullName; break }
        }
    }
    # In-progress edits must not make the last verified UI package unusable.
    # Fresh builds still take precedence over this explicitly verified fallback.
    if (-not $Binary -and $previewVerifiedFallback) { $Binary = $previewVerifiedFallback }
}
if (-not $Binary -or -not (Test-Path -LiteralPath $Binary -PathType Leaf)) {
    throw "No up-to-date desktop preview binary. Build with: cmake --build build-qt6113 --config Release --target app_desktop"
}
$previewResolved = (Resolve-Path -LiteralPath $Binary).Path
$arguments = if ($Login) { @('--ui-preview-login') } else { @('--ui-preview', '--conversation', 'ref_user_hello_blake') }
if ($ResolveOnly) {
    [pscustomobject]@{ binary = $previewResolved; arguments = $arguments; dark = [bool]$Dark } | ConvertTo-Json -Compress
    return
}
$previewFolder = Split-Path -Parent $previewResolved
$qtRoot = 'C:\Qt\6.11.3\msvc2022_64'
if (Test-Path -LiteralPath (Join-Path $previewFolder 'Qt6Core.dll')) {
    $env:PATH = $previewFolder + ';' + $env:PATH
    $env:QT_QPA_PLATFORM_PLUGIN_PATH = Join-Path $previewFolder 'platforms'
} elseif (Test-Path -LiteralPath (Join-Path $qtRoot 'bin')) {
    $env:PATH = (Join-Path $qtRoot 'bin') + ';' + $env:PATH
    $env:QT_QPA_PLATFORM_PLUGIN_PATH = Join-Path $qtRoot 'plugins\platforms'
}
if ($Dark) { $env:TELEGRAM_LIKE_THEME = 'dark' }
Start-Process -FilePath $previewResolved -ArgumentList $arguments -WorkingDirectory $previewFolder -WindowStyle Hidden | Out-Null
