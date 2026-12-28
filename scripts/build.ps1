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
    $buildDir = "$Root\plugin\build"
    cmake -S "$Root\plugin" -B $buildDir -A x64
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
    cmake --build $buildDir --config Release
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed" }
    Write-Host "==> Built: $buildDir\Release\TitanTrainer.dll" -ForegroundColor Green
}
