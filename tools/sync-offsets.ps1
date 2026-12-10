param(
    [string]$Version = "",
    [switch]$FromProvider,
    [switch]$Push
)

# Installs offsets for the running Roblox client.
#
# Default: derive them locally from the live client (the imtheo provider is no
# longer maintained):
#
#   tools\sync-offsets.ps1
#   tools\sync-offsets.ps1 -Push
#
# Legacy: pull a dump from the old provider:
#
#   tools\sync-offsets.ps1 -FromProvider -Version version-2c6fd5e09aaf4cfa

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

if (-not $FromProvider) {
    $rebase = Join-Path $PSScriptRoot "rebase-offsets.ps1"
    if ($Push) { & $rebase -Push } else { & $rebase }
    exit $LASTEXITCODE
}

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

Write-Host "Installed $($json.'Total Offsets') offsets for $Version"
Write-Host "  $root\offsets.json"
Write-Host "  $pinDir\offsets.json"

if ($Push) {
    git -C $root add offsets.json "$Version/offsets.json"
    git -C $root commit -m "chore(offsets): sync $Version"
    git -C $root push
}
