param(
    [string]$Version = "0.1.0"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$DllSource = "$Root\plugin\build\Release\TitanTrainer.dll"

if (-not (Test-Path $DllSource)) {
    throw "TitanTrainer.dll not found. Run .\scripts\build.ps1 first."
}

$DistDir = "$Root\dist"
$StageDir = "$DistDir\stage"
$ZipPath = "$DistDir\TitanTrainer-v$Version-windows-x64.zip"

if (Test-Path $StageDir) { Remove-Item $StageDir -Recurse -Force }
if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }

New-Item -ItemType Directory -Force -Path "$StageDir\plugins", "$StageDir\data\TitanTrainer\drills" | Out-Null

Copy-Item $DllSource -Destination "$StageDir\plugins\TitanTrainer.dll" -Force
Copy-Item "$Root\drills\*.json" -Destination "$StageDir\data\TitanTrainer\drills\" -Force
Copy-Item "$Root\README.md", "$Root\LICENSE" -Destination $StageDir -Force

Compress-Archive -Path "$StageDir\*" -DestinationPath $ZipPath -Force
Remove-Item $StageDir -Recurse -Force

Write-Host "==> Packaged release: $ZipPath" -ForegroundColor Green
