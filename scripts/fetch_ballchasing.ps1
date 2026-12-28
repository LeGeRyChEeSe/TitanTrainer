param(
    [string]$GroupId = "titan-test-duz263yqc0",
    [string]$ApiKey = $env:BALLCHASING_TOKEN,
    [string]$OutputDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "replays"),
    [int]$MaxReplays = 20
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($ApiKey)) {
    throw "Missing Ballchasing API token. Pass -ApiKey 'YOUR_TOKEN' or set `$env:BALLCHASING_TOKEN. Get a free token at https://ballchasing.com (Upload tab)."
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$headers = @{ "Authorization" = $ApiKey }

Write-Host "==> Listing replays in group '$GroupId'..." -ForegroundColor Cyan
$listUrl = "https://ballchasing.com/api/replays?group=$GroupId&count=$MaxReplays"
$resp = Invoke-RestMethod -Uri $listUrl -Headers $headers -TimeoutSec 20

if (-not $resp.list -or $resp.list.Count -eq 0) {
    Write-Host "No replays found in group '$GroupId'." -ForegroundColor Yellow
    exit 0
}

Write-Host "==> Found $($resp.list.Count) replay(s)." -ForegroundColor Green
foreach ($r in $resp.list) {
    $id = $r.id
    $outFile = Join-Path $OutputDir "$id.replay"
    if (Test-Path $outFile) {
        Write-Host "  [SKIP] $id.replay already exists" -ForegroundColor DarkGray
        continue
    }
    Write-Host "  [DL]   $id.replay ..." -ForegroundColor Cyan
    $dlUrl = "https://ballchasing.com/api/replays/$id/file"
    Invoke-WebRequest -Uri $dlUrl -Headers $headers -OutFile $outFile -UseBasicParsing -TimeoutSec 30
    Start-Sleep -Milliseconds 350
}

Write-Host "Done! Now run .\scripts\build.ps1 -SkipPlugin to regenerate drills from all downloaded replays." -ForegroundColor Green
