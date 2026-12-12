param(
    [switch]$Push
)

# Installs offsets for the running Roblox client.
#
# Offsets are derived locally from the live client by the validation dumper
# (tools/rebase-offsets.ps1); there is no third-party provider fallback.
#
#   tools\sync-offsets.ps1
#   tools\sync-offsets.ps1 -Push

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

$rebase = Join-Path $PSScriptRoot "rebase-offsets.ps1"
if ($Push) { & $rebase -Push } else { & $rebase }
exit $LASTEXITCODE
