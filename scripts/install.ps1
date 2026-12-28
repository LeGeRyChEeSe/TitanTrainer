param(
    [string]$BakkesModDir = "$env:APPDATA\bakkesmod\bakkesmod"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$DllSource = "$Root\plugin\build\Release\TitanTrainer.dll"
$DrillsSource = "$Root\drills"

if (-not (Test-Path $BakkesModDir)) {
    throw "BakkesMod directory not found at: $BakkesModDir"
}
if (-not (Test-Path $DllSource)) {
    throw "TitanTrainer.dll not found at: $DllSource. Run .\scripts\build.ps1 first."
}

$PluginsDir = Join-Path $BakkesModDir "plugins"
$DataDrillsDir = Join-Path $BakkesModDir "data\TitanTrainer\drills"
$CfgFile = Join-Path $BakkesModDir "cfg\plugins.cfg"

New-Item -ItemType Directory -Force -Path $PluginsDir, $DataDrillsDir | Out-Null

Write-Host "==> Installing TitanTrainer.dll -> $PluginsDir" -ForegroundColor Cyan
Copy-Item $DllSource -Destination (Join-Path $PluginsDir "TitanTrainer.dll") -Force

Write-Host "==> Installing drills -> $DataDrillsDir" -ForegroundColor Cyan
Copy-Item "$DrillsSource\*.json" -Destination $DataDrillsDir -Force

# Ensure auto-load entry exists in BakkesMod plugins.cfg
if (Test-Path $CfgFile) {
    $cfgContent = Get-Content $CfgFile -Raw
    if ($cfgContent -notmatch "plugin\s+load\s+titantrainer") {
        Add-Content -Path $CfgFile -Value "`nplugin load titantrainer"
        Write-Host "==> Added 'plugin load titantrainer' to plugins.cfg" -ForegroundColor Green
    } else {
        Write-Host "==> 'plugin load titantrainer' already registered in plugins.cfg" -ForegroundColor DarkGray
    }
} else {
    Write-Warning "plugins.cfg not found at $CfgFile. Run 'plugin load titantrainer' in the BakkesMod F6 console."
}

Write-Host "Installation complete! Launch Rocket League with -noeac (offline), open Free Play, and press F2 -> Plugins -> TitanTrainer." -ForegroundColor Green
