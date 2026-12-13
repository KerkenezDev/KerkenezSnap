[CmdletBinding()]
param(
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [switch]$Test,
    [switch]$Clean,
    [switch]$Package
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $RootDir "build\$Config"

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}

# Locate MSVC BuildTools vcvars64.bat
$VsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$VsPath = $null
if (Test-Path $VsWhere) {
    $VsPath = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if (-not $VsPath) {
        $VsPath = & $VsWhere -latest -products * -property installationPath | Select-Object -First 1
    }
}
if (-not $VsPath) {
    $Fallback = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
    if (Test-Path $Fallback) { $VsPath = $Fallback }
}
if (-not $VsPath) {
    throw "Visual Studio / BuildTools installation not found."
}

$VcVars = Join-Path $VsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $VcVars)) {
    throw "vcvars64.bat not found at $VcVars"
}

Write-Host "Loading MSVC x64 environment from $VcVars..." -ForegroundColor Cyan
$EnvDump = cmd.exe /c "`"$VcVars`" >nul 2>&1 && set"
if ($LASTEXITCODE -ne 0) {
    throw "Failed to run vcvars64.bat"
}
foreach ($Line in $EnvDump) {
    if ($Line -match '^([^=]+)=(.*)$') {
        [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process")
    }
}

Write-Host "Configuring CMake ($Config) with Ninja + MSVC cl..." -ForegroundColor Cyan
& cmake -S $RootDir -B $BuildDir -G Ninja `
    "-DCMAKE_BUILD_TYPE=$Config" `
    -DCMAKE_C_COMPILER=cl `
    -DCMAKE_CXX_COMPILER=cl
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Host "Building KerkenezSnap ($Config)..." -ForegroundColor Cyan
& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { throw "Build failed." }

$ExePath = Join-Path $BuildDir "KerkenezSnap.exe"
if (Test-Path $ExePath) {
    $SizeKB = [Math]::Round((Get-Item $ExePath).Length / 1024.0, 1)
    Write-Host "Built: $ExePath ($SizeKB KB)" -ForegroundColor Green
}

if ($Test) {
    $TestExe = Join-Path $BuildDir "KerkenezSnapTests.exe"
    Write-Host "Running tests: $TestExe" -ForegroundColor Cyan
    & $TestExe
    if ($LASTEXITCODE -ne 0) { throw "Tests failed with exit code $LASTEXITCODE." }
}

if ($Package) {
    if (-not (Test-Path $ExePath)) {
        throw "KerkenezSnap.exe not found at $ExePath"
    }
    $Version = (Get-Item $ExePath).VersionInfo.ProductVersion
    if (-not $Version) { $Version = "0.1.0" }
    $DistDir = Join-Path $RootDir "dist"
    $StageDir = Join-Path $DistDir "stage"
    if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
    New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

    Copy-Item $ExePath (Join-Path $StageDir "KerkenezSnap.exe")
    Copy-Item (Join-Path $RootDir "README.md") (Join-Path $StageDir "README.md")
    Copy-Item (Join-Path $RootDir "LICENSE") (Join-Path $StageDir "LICENSE")
    if (Test-Path (Join-Path $RootDir "CHANGELOG.md")) {
        Copy-Item (Join-Path $RootDir "CHANGELOG.md") (Join-Path $StageDir "CHANGELOG.md")
    }

    $ZipName = "KerkenezSnap-v$Version-win64.zip"
    $ZipPath = Join-Path $DistDir $ZipName
    if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
    Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $ZipPath -CompressionLevel Optimal
    Remove-Item -Recurse -Force $StageDir

    $ExeHash = (Get-FileHash $ExePath -Algorithm SHA256).Hash.ToLowerInvariant()
    $ZipHash = (Get-FileHash $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $SumsPath = Join-Path $DistDir "SHA256SUMS.txt"
    @(
        "$ExeHash *KerkenezSnap.exe"
        "$ZipHash *$ZipName"
    ) | Set-Content -Path $SumsPath -Encoding ascii

    Write-Host "Packaged: $ZipPath" -ForegroundColor Green
    Write-Host "Checksums: $SumsPath" -ForegroundColor Green
}
