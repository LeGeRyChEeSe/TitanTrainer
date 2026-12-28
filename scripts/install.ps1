param(
    [string]$BakkesModDir = "$env:APPDATA\bakkesmod\bakkesmod"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$DllSource = "$Root\plugin\build\Release\TitanTrainer.dll"

if (-not (Test-Path $BakkesModDir)) {
    throw "BakkesMod directory not found at: $BakkesModDir"
}
if (-not (Test-Path $DllSource)) {
    throw "TitanTrainer.dll not found at: $DllSource. Run .\scripts\build.ps1 first."
}

$PluginsDir = Join-Path $BakkesModDir "plugins"
$CfgFile = Join-Path $BakkesModDir "cfg\plugins.cfg"

New-Item -ItemType Directory -Force -Path $PluginsDir | Out-Null

Write-Host "==> Installing TitanTrainer.dll -> $PluginsDir" -ForegroundColor Cyan
try {
    Copy-Item $DllSource -Destination (Join-Path $PluginsDir "TitanTrainer.dll") -Force
} catch [System.IO.IOException] {
    throw "TitanTrainer.dll is in use. Run 'plugin unload titantrainer' in the F6 console, then retry."
}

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
