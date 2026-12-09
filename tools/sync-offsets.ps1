param(
    [string]$Version = ""
)

# Pulls a dump from https://offsets.imtheo.lol and installs it as both the live
# root offsets.json and the pinned version-<hash>/offsets.json.
#
#   tools\sync-offsets.ps1                         # match the installed Roblox client
#   tools\sync-offsets.ps1 -Version version-2c6fd5e09aaf4cfa

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$base = "https://offsets.imtheo.lol"
$headers = @{ "User-Agent" = "NIGHTFALL-offset-sync/1.0"; "Accept" = "*/*" }

function Get-InstalledClient {
    $versionsDir = Join-Path $env:LOCALAPPDATA "Roblox\Versions"
    if (-not (Test-Path $versionsDir)) {
        throw "No Roblox install found at $versionsDir. Pass -Version version-<hash>."
    }

    $candidates = Get-ChildItem $versionsDir -Directory -Filter "version-*" -ErrorAction SilentlyContinue |
        Where-Object { Test-Path (Join-Path $_.FullName "RobloxPlayerBeta.exe") } |
        ForEach-Object {
            $exe = Join-Path $_.FullName "RobloxPlayerBeta.exe"
            $raw = (Get-Item $exe).VersionInfo.FileVersion
            $parsed = $null
            try { $parsed = [version]($raw -replace "[,\s]+", ".") } catch { $parsed = [version]"0.0.0.0" }
            [pscustomobject]@{ Name = $_.Name; FileVersion = $raw; Parsed = $parsed }
        } |
        Sort-Object Parsed

    if (-not $candidates) {
        throw "No RobloxPlayerBeta.exe found. Pass -Version version-<hash>."
    }

    return $candidates[-1]
}

if (-not $Version) {
    $client = Get-InstalledClient
    $Version = $client.Name
    Write-Host "Installed client: $Version ($($client.FileVersion))"
}

try {
    $list = Invoke-RestMethod -Uri "$base/versions" -Headers $headers -TimeoutSec 60
    $known = $list | Where-Object { $_.version -eq $Version }
    if ($known) {
        Write-Host "Provider has a dump for $Version"
    }
    else {
        Write-Warning "$Version is not listed by the provider yet. Trying a direct download."
    }
}
catch {
    Write-Warning "Could not read $base/versions: $($_.Exception.Message)"
}

$url = "$base/$Version/offsets.json"
$tmp = Join-Path $env:TEMP "nightfall-offsets.json"
Write-Host "Downloading $url"
Invoke-WebRequest -Uri $url -Headers $headers -OutFile $tmp -TimeoutSec 120 -UseBasicParsing

$json = Get-Content -LiteralPath $tmp -Raw | ConvertFrom-Json
$dumped = $json.'Roblox Version'
if ($dumped -ne $Version) {
    throw "Downloaded dump is for '$dumped', expected '$Version'."
}

$pinDir = Join-Path $root $Version
New-Item -ItemType Directory -Force $pinDir | Out-Null
Copy-Item -LiteralPath $tmp -Destination (Join-Path $pinDir "offsets.json") -Force
Copy-Item -LiteralPath $tmp -Destination (Join-Path $root "offsets.json") -Force

$old = Get-ChildItem $root -Directory -Filter "version-*" |
    Where-Object { $_.Name -ne $Version } |
    Select-Object -ExpandProperty Name

Write-Host "Installed $($json.'Total Offsets') offsets for $Version"
Write-Host "  $root\offsets.json"
Write-Host "  $pinDir\offsets.json"
if ($old) {
    Write-Host "Old pins left untouched: $($old -join ', ')"
}
