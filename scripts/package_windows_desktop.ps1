param(
    [string]$BuildDir = "build-codex",
    [string]$Config = "Debug",
    [string]$OutDir = "artifacts/windows-desktop",
    [switch]$IncludeDebugSymbols,
    [switch]$SkipQtDeploy,
    [switch]$Zip,
    [switch]$Installer,
    [string]$AppVersion = "0.1.0-dev",
    [string]$AppPublisher = "Telegram-like Project",
    [string]$AppUrl = "https://example.invalid/telegram-like",
    [string]$IsccPath = "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    [string]$QtBinDir = "",
    [string]$VcRuntimeDir = "",
    [string]$RuntimeDir = ""
)

$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")

if ([System.IO.Path]::IsPathRooted($BuildDir)) {
    $buildRoot = $BuildDir
} else {
    $buildRoot = Join-Path $repoRoot $BuildDir
}

if ([System.IO.Path]::IsPathRooted($OutDir)) {
    $artifactRoot = $OutDir
} else {
    $artifactRoot = Join-Path $repoRoot $OutDir
}

if ($RuntimeDir) {
    if ([System.IO.Path]::IsPathRooted($RuntimeDir)) {
        $binaryDir = $RuntimeDir
    } else {
        $binaryDir = Join-Path $repoRoot $RuntimeDir
    }
} else {
    $binaryDir = Join-Path $buildRoot "client\src\$Config"
}
if (!(Test-Path -LiteralPath $binaryDir -PathType Container)) {
    throw "Build output directory not found: $binaryDir"
}

$requiredExecutables = @(
    "app_desktop.exe",
    "app_chat.exe",
    "telegram_like_client.exe"
)

foreach ($exe in $requiredExecutables) {
    $path = Join-Path $binaryDir $exe
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required executable not found: $path"
    }
}

$cacheFile = Join-Path $buildRoot "CMakeCache.txt"

function Get-CMakeCacheValue([string]$Name) {
    if (!(Test-Path -LiteralPath $cacheFile -PathType Leaf)) {
        return $null
    }
    $entry = Select-String -LiteralPath $cacheFile -Pattern "^$([regex]::Escape($Name)):[^=]+=(.*)$"
    if ($entry) {
        return $entry.Matches[0].Groups[1].Value
    }
    return $null
}

function Get-PeMachine([string]$FilePath) {
    $reader = [System.IO.BinaryReader]::new([System.IO.File]::OpenRead($FilePath))
    try {
        if ($reader.BaseStream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5a4d) {
            throw "Invalid PE image: $FilePath"
        }
        $reader.BaseStream.Position = 0x3c
        $offset = $reader.ReadUInt32()
        if ($offset -gt $reader.BaseStream.Length - 6) {
            throw "Invalid PE header offset: $FilePath"
        }
        $reader.BaseStream.Position = $offset
        if ($reader.ReadUInt32() -ne 0x4550) {
            throw "Invalid PE signature: $FilePath"
        }
        return $reader.ReadUInt16()
    } finally {
        $reader.Dispose()
    }
}

$qtDeployPath = $null
$runtimeFiles = @()
if (!$SkipQtDeploy) {
    if (!$QtBinDir) {
        $qtDirectory = Get-CMakeCacheValue "Qt6_DIR"
        if ($qtDirectory -and $qtDirectory -notmatch "-NOTFOUND$") {
            $QtBinDir = [System.IO.Path]::GetFullPath((Join-Path $qtDirectory "..\..\..\bin"))
        }
    }
    if ($QtBinDir) {
        $qtDeployPath = Join-Path $QtBinDir "windeployqt.exe"
    } else {
        $qtDeploy = Get-Command "windeployqt" -CommandType Application -ErrorAction SilentlyContinue
        if ($qtDeploy) {
            $qtDeployPath = $qtDeploy.Source
        }
    }
    if (!$qtDeployPath -or !(Test-Path -LiteralPath $qtDeployPath -PathType Leaf)) {
        throw "Qt 6.11.3 windeployqt was not found. Configure the build Qt6_DIR or pass -QtBinDir."
    }
    $qtVersion = (& $qtDeployPath --version | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or $qtVersion -ne "6.11.3") {
        throw "Expected Qt 6.11.3 deployment tool, observed '$qtVersion': $qtDeployPath"
    }

    if ($Config -eq "Release") {
        if (!$VcRuntimeDir) {
            $vsDirectory = Get-CMakeCacheValue "CMAKE_GENERATOR_INSTANCE"
            $vcDirectory = if ($vsDirectory) { Join-Path $vsDirectory "VC" } else { $env:VCINSTALLDIR }
            if (!$vcDirectory) {
                throw "VC redistributable source was not found. Pass -VcRuntimeDir for the official x64 VC143 CRT directory."
            }
            $redistRoot = Join-Path $vcDirectory "redist\MSVC"
            $versions = @(Get-ChildItem -LiteralPath $redistRoot -Directory |
                Where-Object { $_.Name -match '^\d+\.\d+\.\d+(\.\d+)?$' -and
                    (Test-Path -LiteralPath (Join-Path $_.FullName "x64\Microsoft.VC143.CRT") -PathType Container) } |
                Sort-Object { [version]$_.Name } -Descending)
            if (!$versions.Count) {
                throw "No x64 VC143 CRT directory was found under $redistRoot. Pass -VcRuntimeDir."
            }
            $VcRuntimeDir = Join-Path $versions[0].FullName "x64\Microsoft.VC143.CRT"
        }
        $requiredRuntime = @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
            "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")
        foreach ($name in $requiredRuntime) {
            if (!(Test-Path -LiteralPath (Join-Path $VcRuntimeDir $name) -PathType Leaf)) {
                throw "Required VC runtime DLL is missing from ${VcRuntimeDir}: $name"
            }
        }
        $runtimeFiles = @(Get-ChildItem -LiteralPath $VcRuntimeDir -Filter "*.dll" -File)
        foreach ($path in @($requiredExecutables | ForEach-Object { Join-Path $binaryDir $_ }) + @($runtimeFiles.FullName)) {
            if ((Get-PeMachine $path) -ne 0x8664) {
                throw "Release desktop packages require x64 PE images: $path"
            }
        }
    }
    Write-Host "Qt deployment tool: $qtDeployPath ($qtVersion)"
    if ($runtimeFiles.Count) {
        Write-Host "App-local VC runtime source: $VcRuntimeDir"
    }
}

New-Item -ItemType Directory -Force -Path $artifactRoot | Out-Null
$stamp = Get-Date -Format "yyyyMMdd_HHmmss"
$stageDir = Join-Path $artifactRoot "telegram_like_windows_desktop_$stamp"
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null

foreach ($exe in $requiredExecutables) {
    Copy-Item -LiteralPath (Join-Path $binaryDir $exe) -Destination $stageDir
}

$licensesDir = Join-Path $binaryDir "licenses"
if (Test-Path -LiteralPath $licensesDir -PathType Container) {
    Copy-Item -LiteralPath $licensesDir -Destination $stageDir -Recurse
}

if ($IncludeDebugSymbols) {
    Get-ChildItem -LiteralPath $binaryDir -Filter "*.pdb" | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $stageDir
    }
}

if (!$SkipQtDeploy) {
    $deployArguments = @((Join-Path $stageDir "app_desktop.exe"))
    if ($Config -eq "Release") {
        $deployArguments += "--no-compiler-runtime"
    }
    & $qtDeployPath @deployArguments
    if ($LASTEXITCODE -ne 0) {
        throw "windeployqt failed with exit code $LASTEXITCODE"
    }
    foreach ($file in $runtimeFiles) {
        Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $stageDir $file.Name)
    }
}

$packageReadme = @"
telegram_like Windows desktop package

Start the Python server first:
  python -m server.main --tcp-server

Then run:
  app_desktop.exe

Developer utilities included:
  app_chat.exe
  telegram_like_client.exe
"@
$packageReadme | Set-Content -Encoding UTF8 -Path (Join-Path $stageDir "README_PACKAGE.txt")

$manifest = [ordered]@{
    package = "telegram_like_windows_desktop"
    created_at = (Get-Date).ToString("o")
    build_dir = (Resolve-Path -LiteralPath $binaryDir).Path
    config = $Config
    include_debug_symbols = [bool]$IncludeDebugSymbols
    qt_deploy_attempted = -not [bool]$SkipQtDeploy
    executables = $requiredExecutables
}
$manifest | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 -Path (Join-Path $stageDir "manifest.json")

$hashLines = Get-ChildItem -Path $stageDir -File -Recurse |
    Where-Object { $_.Name -ne "SHA256SUMS.txt" } |
    Sort-Object FullName |
    ForEach-Object {
        $relative = $_.FullName.Substring($stageDir.Length).TrimStart("\", "/").Replace("\", "/")
        $hash = Get-FileHash -Algorithm SHA256 -Path $_.FullName
        "$($hash.Hash.ToLowerInvariant())  $relative"
    }
$hashLines | Set-Content -Encoding ASCII -Path (Join-Path $stageDir "SHA256SUMS.txt")

if ($Zip) {
    $zipPath = "$stageDir.zip"
    Compress-Archive -Path (Join-Path $stageDir "*") -DestinationPath $zipPath -Force
    $zipHash = Get-FileHash -Algorithm SHA256 -Path $zipPath
    "$($zipHash.Hash.ToLowerInvariant())  $([System.IO.Path]::GetFileName($zipPath))" |
        Set-Content -Encoding ASCII -Path "$zipPath.sha256"
    Write-Host "Created package zip: $zipPath"
    Write-Host "Created package zip checksum: $zipPath.sha256"
}

if ($Installer) {
    if (!(Test-Path $IsccPath)) {
        throw "Inno Setup compiler not found at: $IsccPath. Install Inno Setup 6 or pass -IsccPath."
    }

    $templatePath = Join-Path $repoRoot "deploy\windows\telegram_like_desktop.iss.template"
    if (!(Test-Path $templatePath)) {
        throw "Inno Setup template missing: $templatePath"
    }

    $installerOutputDir = Join-Path $artifactRoot "installers"
    New-Item -ItemType Directory -Force -Path $installerOutputDir | Out-Null
    $outputBaseName = "telegram_like_desktop_setup_$stamp"

    $iss = (Get-Content -Raw -Path $templatePath).
        Replace("{APP_VERSION}",      $AppVersion).
        Replace("{APP_PUBLISHER}",    $AppPublisher).
        Replace("{APP_URL}",          $AppUrl).
        Replace("{SOURCE_STAGE_DIR}", $stageDir).
        Replace("{OUTPUT_DIR}",       $installerOutputDir).
        Replace("{OUTPUT_BASE_NAME}", $outputBaseName)

    $issTempPath = Join-Path $installerOutputDir "$outputBaseName.iss"
    Set-Content -Encoding UTF8 -Path $issTempPath -Value $iss

    & $IsccPath $issTempPath
    if ($LASTEXITCODE -ne 0) {
        throw "Inno Setup compiler exited with $LASTEXITCODE"
    }
    $installerPath = Join-Path $installerOutputDir "$outputBaseName.exe"
    if (!(Test-Path $installerPath)) {
        throw "Installer was not produced at expected path: $installerPath"
    }
    $installerHash = Get-FileHash -Algorithm SHA256 -Path $installerPath
    "$($installerHash.Hash.ToLowerInvariant())  $([System.IO.Path]::GetFileName($installerPath))" |
        Set-Content -Encoding ASCII -Path "$installerPath.sha256"
    Write-Host "Created installer: $installerPath"
    Write-Host "Created installer checksum: $installerPath.sha256"
    Write-Host "Code signing not applied — supply Authenticode cert via signtool then re-run with the SignTool directive uncommented in the .iss template."
}

Write-Host "Created package directory: $stageDir"
