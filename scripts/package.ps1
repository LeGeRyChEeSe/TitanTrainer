# Makes the two archives of a release: the plugin itself, and the source code that BakkesPlugins (Modify) builds.
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Dll = "$Root\plugin\build\Release\TitanTrainer.dll"
if (-not (Test-Path $Dll)) { throw "TitanTrainer.dll not found. Run .\scripts\build.ps1 first." }

if ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($Dll)).Contains("TEST SERVER")) { throw "TitanTrainer.dll was built with TT_TEST_SERVER. Build it again." }

$text = Get-Content "$Root\plugin\version.h" -Raw
$Version = ("MAJOR", "MINOR", "PATCH" | ForEach-Object { [regex]::Match($text, "VERSION_$_ (\d+)").Groups[1].Value }) -join "."

# What the players read in the game: "What's new" must be about this version, with the date of today, and so must the changelog.
$News = [regex]::Match((Get-Content "$Root\plugin\News.h" -Raw), '\{ "([\d.]+)", "([\d-]+)"')
$Today = Get-Date -Format "yyyy-MM-dd"
if ($News.Groups[1].Value -ne $Version -or $News.Groups[2].Value -ne $Today) { throw "plugin\News.h starts with $($News.Groups[1].Value) of $($News.Groups[2].Value), not $Version of $Today. Update it, and docs\roadmap.json (What's next)." }
if (-not (Select-String -Path "$Root\CHANGELOG.md" -SimpleMatch "## [$Version] - $Today")) { throw "CHANGELOG.md has no [$Version] - $Today." }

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

New-Item -ItemType Directory -Force "$Stage\plugin", "$Stage\drills", "$Stage\docs" | Out-Null
Copy-Item "$Root\docs\roadmap.json" "$Stage\docs\" # built into the plugin too
Get-ChildItem "$Root\plugin" -Exclude "build", "*.user" | Copy-Item -Destination "$Stage\plugin" -Recurse
Copy-Item "$Root\drills\*.json" "$Stage\drills\"
Copy-Item "$Root\drills\previews" "$Stage\drills\previews" -Recurse # built into the plugin too
Copy-Item "$Root\TitanTrainer.sln", "$Root\README.md", "$Root\LICENSE" $Stage
New-Zip "$Root\dist\TitanTrainer-v$Version-source.zip"
