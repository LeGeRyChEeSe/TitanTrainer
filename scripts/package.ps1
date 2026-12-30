# Makes the two archives of a release: the plugin itself, and the source code that BakkesPlugins (Modify) builds.
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Dll = "$Root\plugin\build\Release\TitanTrainer.dll"
if (-not (Test-Path $Dll)) { throw "TitanTrainer.dll not found. Run .\scripts\build.ps1 first." }

$text = Get-Content "$Root\plugin\version.h" -Raw
$Version = ("MAJOR", "MINOR", "PATCH" | ForEach-Object { [regex]::Match($text, "VERSION_$_ (\d+)").Groups[1].Value }) -join "."

$Stage = "$Root\dist\stage"
function New-Zip([string]$Path) {
    if (Test-Path $Path) { Remove-Item $Path -Force }
    Compress-Archive -Path "$Stage\*" -DestinationPath $Path
    Remove-Item $Stage -Recurse -Force
    Write-Host "==> $Path" -ForegroundColor Green
}
if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }

New-Item -ItemType Directory -Force "$Stage\plugins" | Out-Null
Copy-Item $Dll "$Stage\plugins\"
New-Zip "$Root\dist\TitanTrainer-v$Version-windows-x64.zip"

New-Item -ItemType Directory -Force "$Stage\plugin", "$Stage\drills" | Out-Null
Get-ChildItem "$Root\plugin" -Exclude "build", "*.user" | Copy-Item -Destination "$Stage\plugin" -Recurse
Copy-Item "$Root\drills\*.json" "$Stage\drills\"
Copy-Item "$Root\drills\previews" "$Stage\drills\previews" -Recurse # built into the plugin too
Copy-Item "$Root\TitanTrainer.sln", "$Root\README.md", "$Root\LICENSE" $Stage
New-Zip "$Root\dist\TitanTrainer-v$Version-source.zip"
