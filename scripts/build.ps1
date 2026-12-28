param(
    [switch]$SkipExtractor,
    [switch]$SkipExtract,
    [switch]$SkipPlugin,
    [string]$Player = "Titan"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

if (-not $SkipExtractor) {
    Write-Host "==> Building Rust replay extractor..." -ForegroundColor Cyan
    Push-Location "$Root\tools\extractor"
    try {
        cargo build --release
        if ($LASTEXITCODE -ne 0) { throw "Cargo build failed" }
    } finally {
        Pop-Location
    }
}

if (-not $SkipExtract) {
    $replayCount = (Get-ChildItem "$Root\replays" -Filter "*.replay" -ErrorAction SilentlyContinue | Measure-Object).Count
    if ($replayCount -gt 0) {
        Write-Host "==> Extracting drills from $replayCount replay(s) for '$Player'..." -ForegroundColor Cyan
        & "$Root\tools\extractor\target\release\titan-extractor.exe" --input "$Root\replays" --output "$Root\drills" --player $Player
        if ($LASTEXITCODE -ne 0) { throw "Drill extraction failed" }
    } else {
        Write-Host "==> No .replay files in replays/, keeping existing drills." -ForegroundColor Yellow
    }
}

if (-not $SkipPlugin) {
    Write-Host "==> Configuring & building TitanTrainer.dll (Release x64)..." -ForegroundColor Cyan
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\MSBuild.exe" | Select-Object -First 1
    if (-not $msbuild) { throw "Visual Studio 2022 with 'Desktop development with C++' is required." }
    & $msbuild "$Root\TitanTrainer.sln" -p:Configuration=Release -p:Platform=x64 -m -nologo -v:m
    if ($LASTEXITCODE -ne 0) { throw "Plugin build failed" }
    Write-Host "==> Built: $Root\plugin\build\Release\TitanTrainer.dll" -ForegroundColor Green
}
