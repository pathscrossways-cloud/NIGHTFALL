param(
    [Parameter(Mandatory = $true)][string]$Owner,
    [string]$Repo = "nightfall",
    [string]$Branch = "main"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$cfg  = Join-Path $root "source\claudeai\src\Offsets\UpdateConfig.hpp"

if (-not (Test-Path $cfg)) { throw "UpdateConfig.hpp not found: $cfg" }

$text = Get-Content $cfg -Raw
$text = $text -replace 'kRepoOwner\s*=\s*"[^"]*"', "kRepoOwner  = `"$Owner`""
$text = $text -replace 'kRepoName\s*=\s*"[^"]*"',  "kRepoName   = `"$Repo`""
$text = $text -replace 'kRepoBranch\s*=\s*"[^"]*"', "kRepoBranch = `"$Branch`""
Set-Content -Path $cfg -Value $text -NoNewline

Write-Host "Configured update endpoints:"
Write-Host "  repo   : $Owner/$Repo"
Write-Host "  branch : $Branch"
Write-Host "  manifest: https://raw.githubusercontent.com/$Owner/$Repo/$Branch/version.json"
Write-Host "  offsets : https://raw.githubusercontent.com/$Owner/$Repo/$Branch/offsets.json"
Write-Host "  release : https://github.com/$Owner/$Repo/releases/latest/download/NIGHTFALL.exe"
