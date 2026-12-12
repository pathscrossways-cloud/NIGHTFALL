param(
    [string]$Source = "offsets.json",
    [switch]$Force,
    [switch]$Push
)

# Rebuild offsets.json for the client that is currently running, using the
# local validation dumper instead of an external provider.
#
#   tools\rebase-offsets.ps1              # rebase, install locally, no commit
#   tools\rebase-offsets.ps1 -Push        # rebase, install, commit and push
#
# The dumper attaches to RobloxPlayerBeta.exe (read-only), finds the
# FakeDataModel/VisualEngine module pointers by scanning and validates the
# core offset set against live game objects before anything is written.
# Fields outside that core set are carried over from the template dump
# unverified (see OFFSETS.md "Coverage").

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$toolDir = Join-Path $PSScriptRoot "offsetdumper"
$dumper = Join-Path $toolDir "nf-offsetdumper.exe"
$sourcePath = Join-Path $root $Source

if (-not (Test-Path $dumper)) {
    Write-Host "Building the offset dumper..."
    Push-Location $toolDir
    try {
        & cmd /c build.bat
        if ($LASTEXITCODE -ne 0) { throw "dumper build failed" }
    }
    finally {
        Pop-Location
    }
}

if (-not (Test-Path $sourcePath)) {
    throw "No base dump at $sourcePath. Pass -Source <file>."
}

$tmp = Join-Path $env:TEMP "nightfall-rebase.json"
$dumperArgs = @("--offsets", $sourcePath, "--write", $tmp)
if ($Force) { $dumperArgs += "--force" }

& $dumper @dumperArgs
if ($LASTEXITCODE -ne 0) {
    throw "Rebase did not pass validation (exit $LASTEXITCODE). Start Roblox, join a game, then retry."
}

$json = Get-Content -LiteralPath $tmp -Raw | ConvertFrom-Json
$version = $json.'Roblox Version'
if (-not $version) {
    throw "Rebased dump has no Roblox Version."
}

$pinDir = Join-Path $root $version
New-Item -ItemType Directory -Force $pinDir | Out-Null
Copy-Item -LiteralPath $tmp -Destination (Join-Path $pinDir "offsets.json") -Force
Copy-Item -LiteralPath $tmp -Destination (Join-Path $root "offsets.json") -Force

Write-Host ""
Write-Host "Installed rebased offsets for $version"
Write-Host "  $root\offsets.json"
Write-Host "  $pinDir\offsets.json"

if ($Push) {
    git -C $root add offsets.json "$version/offsets.json"
    git -C $root commit -m "chore(offsets): rebase to $version"
    git -C $root push
}
