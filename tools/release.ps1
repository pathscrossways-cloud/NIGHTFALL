param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$Notes = "",
    [switch]$Build
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$cfg  = Join-Path $root "source\claudeai\src\Offsets\UpdateConfig.hpp"
$vj   = Join-Path $root "version.json"

# 1. Bump the compiled version.
$text = Get-Content $cfg -Raw
$text = $text -replace 'kAppVersion\s*=\s*"[^"]*"', "kAppVersion = `"$Version`""
Set-Content -Path $cfg -Value $text -NoNewline

# 2. Bump the manifest.
$json = Get-Content $vj -Raw | ConvertFrom-Json
$json.latest = $Version
if ($Notes) { $json.notes = $Notes }
$json | ConvertTo-Json -Depth 8 | Set-Content -Path $vj

# 3. Optional local build.
if ($Build) {
    $sln = Join-Path $root "source\claudeai.sln"
    & msbuild $sln /p:Configuration=Release /p:Platform=x64 /m /v:m
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
    Write-Host "Built: source\build\NIGHTFALL.exe"
}

# 4. Commit, tag, push. CI builds the tag and publishes the release asset.
git -C $root add -A
git -C $root commit -m "release v$Version"
git -C $root tag "v$Version"
git -C $root push origin HEAD
git -C $root push origin "v$Version"

Write-Host ""
Write-Host "Pushed v$Version. The release workflow is building and publishing it now."
Write-Host "Watch: https://github.com/<owner>/<repo>/actions"
