param(
    [int]$IntervalSeconds = 30,
    [switch]$Once,
    [switch]$NoPush
)

# Always-on offsets daemon.
#
# Watches RobloxPlayerBeta.exe. When a client version shows up that has not
# been dumped yet, and the client is inside a game, it rebases offsets.json
# from the live process, validates them, installs them for the version and
# pushes the result so every other machine picks it up on next launch.
#
# Run it interactively:
#   powershell -ExecutionPolicy Bypass -File tools\offsets-daemon.ps1
# Install it at logon:
#   powershell -ExecutionPolicy Bypass -File tools\install-offsets-task.ps1

$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
$toolDir = Join-Path $PSScriptRoot "offsetdumper"
$dumper = Join-Path $toolDir "nf-offsetdumper.exe"
$logPath = Join-Path $PSScriptRoot "offsets-daemon.log"
$statePath = Join-Path $PSScriptRoot "offset-state.json"

function Write-Log([string]$message) {
    $line = "{0} {1}" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"), $message
    Write-Host $line
    try {
        if ((Test-Path $logPath) -and ((Get-Item $logPath).Length -gt 2MB)) {
            Move-Item $logPath "$logPath.old" -Force
        }
        Add-Content -LiteralPath $logPath -Value $line
    }
    catch {}
}

function Read-State {
    if (Test-Path $statePath) {
        try { return Get-Content $statePath -Raw | ConvertFrom-Json } catch {}
    }
    return [pscustomobject]@{ last_version = $null; last_attempt = $null; last_attempt_version = $null; last_result = $null }
}

function Save-State($state) {
    try { $state | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $statePath -Encoding UTF8 } catch {}
}

function Get-RunningClient {
    $process = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $process) { return $null }

    $path = $null
    try { $path = $process.Path } catch {}
    if (-not $path) { return $null }

    $dir = Split-Path -Parent $path
    $name = Split-Path -Leaf $dir
    if ($name -notmatch '^version-[0-9a-fA-F]+$') { return $null }

    return [pscustomobject]@{ Process = $process; Version = $name; Path = $path }
}

function Ensure-Dumper {
    if (Test-Path $dumper) { return $true }
    Write-Log "dumper missing, building"
    Push-Location $toolDir
    try {
        & cmd /c build.bat | ForEach-Object { Write-Log "  $_" }
        return (Test-Path $dumper)
    }
    finally { Pop-Location }
}

function Push-Dump([string]$version) {
    git -C $root add offsets.json "$version/offsets.json"
    $status = git -C $root status --porcelain
    if (-not $status) {
        Write-Log "nothing to commit for $version"
        return $true
    }

    git -C $root commit -m "chore(offsets): auto rebase to $version" | ForEach-Object { Write-Log "  $_" }
    if ($NoPush) {
        Write-Log "commit created; push skipped (-NoPush)"
        return $true
    }

    $env:GCM_INTERACTIVE = "never"
    for ($attempt = 1; $attempt -le 3; ++$attempt) {
        $output = git -C $root push 2>&1
        if ($LASTEXITCODE -eq 0) {
            Write-Log "pushed $version"
            return $true
        }
        Write-Log "push attempt $attempt failed: $($output -join ' ')"
        git -C $root pull --rebase --autostash 2>&1 | ForEach-Object { Write-Log "  $_" }
        Start-Sleep -Seconds (5 * $attempt)
    }
    Write-Log "push failed; commit stays local"
    return $false
}

$mutex = New-Object System.Threading.Mutex($false, "Global\NIGHTFALL_OFFSETS_DAEMON")
if (-not $mutex.WaitOne(0)) {
    Write-Log "another daemon instance is already running"
    exit 0
}

Write-Log "daemon started (root $root)"

try {
    while ($true) {
        try {
            $client = Get-RunningClient
            if ($client) {
                $state = Read-State
                $version = $client.Version

                $cooldownHit = $false
                if ($state.last_attempt_version -eq $version -and $state.last_attempt) {
                    try {
                        $last = [datetime]::Parse($state.last_attempt)
                        $age = ((Get-Date) - $last).TotalSeconds
                        $cooldown = 120
                        if ($state.last_result -like "validation-failed*") { $cooldown = 1800 }
                        if ($age -lt $cooldown) { $cooldownHit = $true }
                    } catch {}
                }

                $needsRebase = ($state.last_version -ne $version)
                if (-not $needsRebase) {
                    # Re-dump when a structurally recovered offset is still unset
                    # for this version (e.g. the Animator animation container was
                    # added in this build but not in the stored dump yet).
                    try {
                        $current = Get-Content (Join-Path $root "offsets.json") -Raw | ConvertFrom-Json
                        $anim = $current.Offsets.Animator.ActiveAnimations
                        if (-not $anim) { $needsRebase = $true }
                    } catch { $needsRebase = $true }
                }

                if ($needsRebase -and -not $cooldownHit) {
                    if (-not (Ensure-Dumper)) {
                        Write-Log "cannot build the dumper; will retry"
                    }
                    else {
                        Write-Log "client $version detected, attempting rebase"
                        $tmp = Join-Path $env:TEMP "nightfall-auto-$version.json"
                        Remove-Item $tmp -ErrorAction SilentlyContinue

                        $output = & $dumper --offsets (Join-Path $root "offsets.json") --write $tmp 2>&1
                        $output | ForEach-Object { Write-Log "  $_" }
                        $code = $LASTEXITCODE

                        $state.last_attempt = (Get-Date).ToString("o")
                        $state.last_attempt_version = $version

                        if ($code -eq 0 -and (Test-Path $tmp)) {
                            $animOk = $false
                            try {
                                $dumped = Get-Content $tmp -Raw | ConvertFrom-Json
                                $animOk = ([int]$dumped.Offsets.Animator.ActiveAnimations) -gt 0
                            } catch {}
                            Copy-Item -LiteralPath $tmp -Destination (Join-Path $root "offsets.json") -Force
                            $pinDir = Join-Path $root $version
                            New-Item -ItemType Directory -Force $pinDir | Out-Null
                            Copy-Item -LiteralPath $tmp -Destination (Join-Path $pinDir "offsets.json") -Force

                            if ($animOk) {
                                $state.last_version = $version
                                $state.last_result = "ok"
                                Save-State $state
                                Write-Log "installed validated dump for $version"
                                Push-Dump $version | Out-Null
                            }
                            else {
                                $state.last_result = "anim-pending"
                                Save-State $state
                                Write-Log "${version}: in-game but animation container not recovered yet (retrying)"
                            }
                        }
                        elseif ($code -eq 6) {
                            $state.last_result = "not-in-game"
                            Save-State $state
                            Write-Log "${version}: client not in a game yet"
                        }
                        elseif ($code -eq 7) {
                            $state.last_result = "no-character"
                            Save-State $state
                            Write-Log "${version}: no character loaded yet (waiting)"
                        }
                        else {
                            $state.last_result = "validation-failed:$code"
                            Save-State $state
                            Write-Log "${version}: validation failed (exit $code); keeping the previous dump"
                        }
                    }
                }
            }
        }
        catch {
            Write-Log "error: $($_.Exception.Message)"
        }

        if ($Once) { break }
        Start-Sleep -Seconds ([Math]::Max(10, $IntervalSeconds))
    }
}
finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
