param(
    [string]$Repo = "LeGeRyChEeSe/TitanTrainer",
    [string]$BakkesModDir = "$env:APPDATA\bakkesmod\bakkesmod"
)

$ErrorActionPreference = "Stop"
$ApiUrl = "https://api.github.com/repos/$Repo/releases/latest"

Write-Host "==> Checking latest release for $Repo..." -ForegroundColor Cyan
$release = Invoke-RestMethod -Uri $ApiUrl -Headers @{ "User-Agent" = "TitanTrainer-Updater" } -TimeoutSec 15
$tag = $release.tag_name
$asset = $release.assets | Where-Object { $_.name -like "TitanTrainer-*-windows-x64.zip" } | Select-Object -First 1

if (-not $asset) {
    throw "No Windows release asset found in release $tag."
}

Write-Host "==> Downloading $($asset.name) ($tag)..." -ForegroundColor Cyan
$tmpZip = Join-Path $env:TEMP $asset.name
Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $tmpZip -UseBasicParsing

Write-Host "==> Extracting into $BakkesModDir..." -ForegroundColor Cyan
Expand-Archive -Path $tmpZip -DestinationPath $BakkesModDir -Force
Remove-Item $tmpZip -Force

Write-Host "==> Updated to $tag! In-game, run 'plugin reload titantrainer' in the F6 console (or restart Rocket League)." -ForegroundColor Green
