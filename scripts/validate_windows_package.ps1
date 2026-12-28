param(
    [string]$BuildDir = "build-codex",
    [string]$OutDir = "artifacts/package-validation",
    [string]$Config = "Debug",
    [switch]$DeployRuntime,
    [string]$QtBinDir = "",
    [string]$VcRuntimeDir = "",
    [string]$RuntimeDir = ""
)

$ErrorActionPreference = "Stop"

if ($DeployRuntime -and $Config -ne "Release") {
    throw "Runtime delivery validation requires -Config Release."
}

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
if ([System.IO.Path]::IsPathRooted($OutDir)) {
    $artifactRoot = $OutDir
} else {
    $artifactRoot = Join-Path $repoRoot $OutDir
}

New-Item -ItemType Directory -Force -Path $artifactRoot | Out-Null

$packageScript = Join-Path $PSScriptRoot "package_windows_desktop.ps1"
$packageOptions = @{
    BuildDir = $BuildDir
    OutDir = $artifactRoot
    Config = $Config
    SkipQtDeploy = -not [bool]$DeployRuntime
    Zip = $true
}
if ($RuntimeDir) {
    $packageOptions.RuntimeDir = $RuntimeDir
}
if ($QtBinDir) { $packageOptions.QtBinDir = $QtBinDir }
if ($VcRuntimeDir) { $packageOptions.VcRuntimeDir = $VcRuntimeDir }
& $packageScript @packageOptions

$latest = Get-ChildItem -LiteralPath $artifactRoot -Directory -Filter "telegram_like_windows_desktop_*" |
    Sort-Object LastWriteTimeUtc -Descending |
    Select-Object -First 1
if ($null -eq $latest) {
    throw "No package directory was produced under $artifactRoot"
}

$required = @(
    "app_desktop.exe",
    "app_chat.exe",
    "telegram_like_client.exe",
    "README_PACKAGE.txt",
    "manifest.json",
    "SHA256SUMS.txt"
)

foreach ($name in $required) {
    $path = Join-Path $latest.FullName $name
    if (!(Test-Path $path)) {
        throw "Expected package file is missing: $path"
    }
}

$manifest = Get-Content (Join-Path $latest.FullName "manifest.json") -Raw | ConvertFrom-Json
if ($manifest.package -ne "telegram_like_windows_desktop") {
    throw "Unexpected package manifest name: $($manifest.package)"
}

$hashFile = Join-Path $latest.FullName "SHA256SUMS.txt"
$hashes = Get-Content $hashFile
foreach ($name in @("app_desktop.exe", "app_chat.exe", "telegram_like_client.exe", "manifest.json")) {
    if (!($hashes | Where-Object { $_ -match "  $([regex]::Escape($name))$" })) {
        throw "Missing SHA256 entry for $name"
    }
}

$zipPath = "$($latest.FullName).zip"
$zipHashPath = "$zipPath.sha256"
if (!(Test-Path $zipPath)) {
    throw "Expected package zip is missing: $zipPath"
}
if (!(Test-Path $zipHashPath)) {
    throw "Expected package zip checksum is missing: $zipHashPath"
}

if ($DeployRuntime) {
    $qtCore = Join-Path $latest.FullName "Qt6Core.dll"
    $qtVersion = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($qtCore)
    if ($qtVersion.FileMajorPart -ne 6 -or $qtVersion.FileMinorPart -ne 11 -or $qtVersion.FileBuildPart -ne 3) {
        throw "Package must contain Qt 6.11.3: $qtCore"
    }
    foreach ($name in @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
            "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")) {
        if (!(Test-Path -LiteralPath (Join-Path $latest.FullName $name) -PathType Leaf)) {
            throw "App-local VC runtime DLL is missing: $name"
        }
    }
    if (!$manifest.qt_deploy_attempted) {
        throw "Runtime validation cannot use a package that skipped deployment."
    }
    $declared = @{}
    foreach ($line in $hashes) {
        if ($line -notmatch '^([a-f0-9]{64})  (.+)$') {
            throw "Invalid package SHA256 entry: $line"
        }
        $expectedHash = $Matches[1]
        $relative = $Matches[2]
        if ($declared.ContainsKey($relative)) {
            throw "Duplicate package SHA256 entry: $relative"
        }
        $path = [System.IO.Path]::GetFullPath((Join-Path $latest.FullName $relative))
        if (!$path.StartsWith($latest.FullName + "\", [System.StringComparison]::OrdinalIgnoreCase)) {
            throw "Package SHA256 entry is outside its stage: $relative"
        }
        $actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
        if ($actualHash -ne $expectedHash) {
            throw "Package SHA256 mismatch: $relative"
        }
        $declared[$relative] = $true
    }
    $payload = @(Get-ChildItem -LiteralPath $latest.FullName -File -Recurse |
        Where-Object { $_.Name -ne "SHA256SUMS.txt" })
    if ($payload.Count -ne $declared.Count) {
        throw "Package SHA256 coverage is incomplete."
    }
    $expectedZipHash = ((Get-Content -LiteralPath $zipHashPath -Raw) -split '\s+', 2)[0]
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $zipPath).Hash.ToLowerInvariant() -ne $expectedZipHash) {
        throw "Package ZIP checksum mismatch."
    }
    Write-Host "[ok ] windows_runtime_dependencies"
}

Write-Host "[ok ] windows_package_artifacts"
Write-Host "package_dir=$($latest.FullName)"
Write-Host "package_zip=$zipPath"
