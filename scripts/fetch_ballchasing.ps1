param(
    [string]$GroupId = "titan-test-duz263yqc0",
    [string]$ApiKey = $env:BALLCHASING_TOKEN,
    [string]$OutputDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "replays"),
    [int]$MaxReplays = 20,
    [int]$DelayMs = 1500,
    [int]$MaxRetries = 4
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
        if ((Get-Item $outFile).Length -gt 0) {
            Write-Host "  [SKIP] $id.replay already exists" -ForegroundColor DarkGray
            continue
        }
        Remove-Item $outFile -Force
    }

    $dlUrl = "https://ballchasing.com/api/replays/$id/file"
    $downloaded = $false
    $waitSec = 5

    for ($attempt = 1; $attempt -le $MaxRetries; $attempt++) {
        try {
            Write-Host "  [DL]   $id.replay (attempt $attempt/$MaxRetries)..." -ForegroundColor Cyan
            Invoke-WebRequest -Uri $dlUrl -Headers $headers -OutFile $outFile -UseBasicParsing -TimeoutSec 30
            $downloaded = $true
            break
        } catch {
            if (Test-Path $outFile) { Remove-Item $outFile -Force -ErrorAction SilentlyContinue }
            $statusCode = $null
            if ($_.Exception.Response) {
                $statusCode = [int]$_.Exception.Response.StatusCode
            }
            if ($statusCode -eq 429 -and $attempt -lt $MaxRetries) {
                Write-Host "  [WAIT] Rate limited (429). Retrying in ${waitSec}s..." -ForegroundColor Yellow
                Start-Sleep -Seconds $waitSec
                $waitSec = $waitSec * 2
            } else {
                throw
            }
        }
    }

    if ($downloaded) {
        Start-Sleep -Milliseconds $DelayMs
    }
}

Write-Host "Done! Now run .\scripts\build.ps1 -SkipPlugin to regenerate drills from all downloaded replays." -ForegroundColor Green
