#requires -version 5
$ErrorActionPreference = 'Stop'

# Path-relative repo root: this script lives in <repo>\tools\desktop-loader, so
# it works unchanged from any clone of the repo (canonical tree, workbench
# clone, ...). No machine-specific paths are hardcoded.
#
# SINGLE-EXE RULE: there is exactly one launchable NIGHTFALL.exe for this
# project - the repo-root copy. No Desktop/app copy, no source\build copy is
# ever launched or kept in sync. Downloads write straight to the repo root;
# the build fallback stages into a temp folder, copies the exe to the repo
# root, and deletes the staged copy. A stale source\build\NIGHTFALL.exe
# (dev-build artifact) is removed before launch so it can never be run by
# accident.
$repoRoot   = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$repoExe    = Join-Path $repoRoot 'NIGHTFALL.exe'
$stageDir   = Join-Path $env:TEMP 'nightfall-loader-build'
$stageExe   = Join-Path $stageDir 'NIGHTFALL.exe'
$buildExe   = Join-Path $repoRoot 'source\build\NIGHTFALL.exe'
$solution   = Join-Path $repoRoot 'source\claudeai.sln'
$logFile    = Join-Path $env:TEMP 'nightfall-loader.log'

function Write-Log([string]$text)
{
    try
    {
        Add-Content -LiteralPath $logFile -Value ("[{0}] {1}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $text) -Encoding UTF8
    }
    catch { }
    Write-Host $text
}

function Write-Step([string]$text)
{
    Write-Host ""
    Write-Log "==> $text"
}

trap
{
    $message = "ERROR: $($_.Exception.Message) at $($_.InvocationInfo.ScriptLineNumber)"
    Write-Host $message -ForegroundColor Red
    Write-Log $message
    Read-Host "Press Enter to close"
    exit 1
}

# Last-resort MSBuild discovery (only used by the build fallback below):
# VS2022 via vswhere first, then the well-known install locations.
function Find-MSBuild
{
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere)
    {
        $found = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' 2>$null | Select-Object -First 1
        if ($found -and (Test-Path $found)) { return $found }
    }
    foreach ($candidate in @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\MSBuild.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe')))
    {
        if (Test-Path $candidate) { return $candidate }
    }
    return $null
}

Write-Log "--- loader start ---"

# The app manifest requires administrator, and only an elevated loader can stop
# a running instance and replace its binary. Re-launch elevated if needed.
$isAdmin = ([Security.Principal.WindowsPrincipal] `
    [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin)
{
    Write-Host "Requesting administrator rights..." -ForegroundColor Yellow
    Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath
    )
    exit
}

Write-Host "NIGHTFALL loader" -ForegroundColor Magenta
Write-Host "Repo: $repoRoot"

# ---------------------------------------------------------------------------
# 1. Stop a running copy so its binary can be replaced / relaunched cleanly.
# ---------------------------------------------------------------------------
Write-Step "Stopping running NIGHTFALL"
Get-Process NIGHTFALL -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1

# ---------------------------------------------------------------------------
# 2. Git sync: fast-forward pull of the current branch. Never force or reset:
#    a dirty tree (uncommitted local edits) or a diverged branch is logged
#    and the local copy is used as-is.
# ---------------------------------------------------------------------------
if (Test-Path (Join-Path $repoRoot '.git'))
{
    Write-Step "Syncing repo (git fetch + pull --ff-only)"
    try
    {
        & git -C $repoRoot fetch --quiet 2>&1 | ForEach-Object { Write-Log "git fetch: $_" }
        $dirty = (& git -C $repoRoot status --porcelain 2>$null)
        if ($dirty)
        {
            Write-Host "Repo has uncommitted changes - skipping pull, using local copy." -ForegroundColor Yellow
            Write-Log "git pull skipped: dirty working tree"
        }
        else
        {
            $pullOut = (& git -C $repoRoot pull --ff-only 2>&1)
            $pullOut | ForEach-Object { Write-Log "git pull: $_" }
            if ($LASTEXITCODE -ne 0)
            {
                Write-Host "Git pull failed (diverged?) - continuing with local copy." -ForegroundColor Yellow
                Write-Log "git pull failed with exit code $LASTEXITCODE"
            }
        }
    }
    catch
    {
        Write-Host "Git sync failed ($($_.Exception.Message)) - continuing with local copy." -ForegroundColor Yellow
        Write-Log "git sync failed: $($_.Exception.Message)"
    }
}
else
{
    Write-Log "no .git in repo root - skipping git sync"
}

# ---------------------------------------------------------------------------
# 3. Exe acquisition - exactly one launchable copy: the repo-root exe.
#    a) an existing repo-root exe wins - its built-in SelfUpdate will fetch
#       a newer GitHub Release build on launch if one exists;
#    b) only with no repo-root exe, download the latest Release asset
#       directly to the repo root;
#    c) only if that fails, build Release x64 from the (pulled) source into
#       a temp staging dir, copy the exe to the repo root, delete the
#       staged copy. No second launchable copy is ever kept.
# ---------------------------------------------------------------------------
$exePath = $null
if (Test-Path $repoExe) { $exePath = $repoExe }
$downloadedLatest = $false

if ($exePath)
{
    Write-Step "Using repo-root exe (no download - SelfUpdate checks GitHub on launch)"
    Write-Log "local exe: $exePath"
}
else
{
    Write-Step "No repo-root exe - downloading latest GitHub Release to repo root"
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if ($gh)
    {
        try
        {
            Push-Location $repoRoot
            & gh release download --pattern 'NIGHTFALL.exe' --dir $repoRoot --clobber 2>&1 | ForEach-Object { Write-Log "gh: $_" }
            $downloadedLatest = ($LASTEXITCODE -eq 0) -and (Test-Path $repoExe)
        }
        catch { Write-Log "gh download failed: $($_.Exception.Message)" }
        finally { Pop-Location }
    }
    if (-not $downloadedLatest)
    {
        # Fallback without gh: derive owner/repo from the origin remote, or
        # use the canonical repo slug when this tree has no .git (a downloaded
        # repo archive has no origin remote, which used to dead-end here).
        $defaultSlug = 'pathscrossways-cloud/NIGHTFALL'
        $slug = $null
        try
        {
            $remote = (& git -C $repoRoot remote get-url origin 2>$null)
            if ($remote -match 'github\.com[:/]([^/]+)/([^/\s]+?)(?:\.git)?\s*$') { $slug = "$($Matches[1])/$($Matches[2])" }
        }
        catch { }
        if (-not $slug)
        {
            $slug = $defaultSlug
            Write-Log "no origin remote - using canonical repo $slug"
        }
        $url = "https://github.com/$slug/releases/latest/download/NIGHTFALL.exe"
        $dlTmp = Join-Path $env:TEMP 'nightfall-loader-download.exe'
        try
        {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            Remove-Item -LiteralPath $dlTmp -Force -ErrorAction SilentlyContinue
            Write-Log "downloading $url"
            try
            {
                Invoke-WebRequest -Uri $url -OutFile $dlTmp -UseBasicParsing
            }
            catch
            {
                Write-Log "Invoke-WebRequest failed: $($_.Exception.Message) - trying curl.exe"
                $curl = Get-Command curl.exe -ErrorAction SilentlyContinue
                if ($curl)
                {
                    & $curl.Source -L -sS --fail -o $dlTmp $url 2>&1 | ForEach-Object { Write-Log "curl: $_" }
                }
                else { throw }
            }
            if (Test-Path -LiteralPath $dlTmp)
            {
                $len = (Get-Item -LiteralPath $dlTmp).Length
                $isPe = $false
                if ($len -gt 100000)
                {
                    $fs = [System.IO.File]::OpenRead($dlTmp)
                    try
                    {
                        $magic = New-Object byte[] 2
                        [void]$fs.Read($magic, 0, 2)
                        $isPe = ($magic[0] -eq 0x4D -and $magic[1] -eq 0x5A)
                    }
                    finally { $fs.Close() }
                }
                if ($isPe)
                {
                    Move-Item -LiteralPath $dlTmp -Destination $repoExe -Force
                    $downloadedLatest = $true
                }
                else { Write-Log "downloaded file invalid (bytes=$len pe=$isPe)" }
            }
        }
        catch { Write-Log "release download failed: $($_.Exception.Message)" }
    }
    if ($downloadedLatest) { $exePath = $repoExe; Write-Log "downloaded latest release exe: $exePath" }
}

if (-not $exePath)
{
    # Last resort: build from source into a temp staging dir, copy the exe
    # to the repo root, delete the staged copy (single-exe rule).
    $msbuild = Find-MSBuild
    if ($msbuild -and (Test-Path $solution))
    {
        Write-Step "Building Release x64 ($msbuild)"
        New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
        & $msbuild $solution /p:Configuration=Release /p:Platform=x64 ('/p:OutDir=' + $stageDir + '\') /m /v:m
        Write-Log "msbuild exit code: $LASTEXITCODE"
        if ($LASTEXITCODE -eq 0 -and (Test-Path $stageExe))
        {
            Copy-Item $stageExe $repoExe -Force
            Remove-Item $stageExe -Force -ErrorAction SilentlyContinue
            if (Test-Path $repoExe) { $exePath = $repoExe }
        }
        else { Write-Host "MSBuild failed with exit code $LASTEXITCODE." -ForegroundColor Yellow }
    }
    else
    {
        Write-Log "no MSBuild/solution found for build fallback"
    }
}

if (-not $exePath)
{
    Write-Host ""
    Write-Host "No executable available (no repo-root exe, release download failed, build failed)." -ForegroundColor Red
    Write-Log "no executable available"
    Read-Host "Press Enter to close"
    exit 1
}

# Single-exe enforcement: remove a stale dev-build copy so it can never be
# launched by accident (dev builds recreate source\build\NIGHTFALL.exe;
# copy it to the repo root and delete it after local builds).
if (Test-Path $buildExe)
{
    Write-Log "removing stale build-output exe: $buildExe"
    Remove-Item $buildExe -Force -ErrorAction SilentlyContinue
}

# ---------------------------------------------------------------------------
# 4. Offsets daemon: ESP/combat need fresh offsets, so keep it running.
#    (It derives its repo root from its own script path, so it always dumps
#    into whichever tree this loader was launched from.)
# ---------------------------------------------------------------------------
$daemon = Join-Path $repoRoot 'tools\offsets-daemon.ps1'
if (Test-Path $daemon)
{
    $daemonRunning = $false
    try
    {
        $daemonRunning = [bool](Get-CimInstance Win32_Process -Filter "Name='powershell.exe'" -ErrorAction SilentlyContinue |
            Where-Object { $_.CommandLine -like '*offsets-daemon.ps1*' })
    }
    catch { }

    if (-not $daemonRunning)
    {
        Write-Step "Starting offsets daemon"
        Start-Process -FilePath 'powershell.exe' -ArgumentList @(
            '-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden',
            '-File', $daemon
        ) -WindowStyle Hidden
    }
    else
    {
        Write-Host "Offsets daemon already running." -ForegroundColor Green
    }
}

# ---------------------------------------------------------------------------
# 5. Launch the one repo-root exe (it sits next to offsets.json, configs and
#    splash assets; the app also chdirs to its own folder).
# ---------------------------------------------------------------------------
$launchExe = $repoExe

# Launch args: normally NO --no-update, so the built-in SelfUpdate can fetch
# a newer GitHub Release build on startup. Exception: when this run just
# downloaded the latest Release asset, pass --no-update to avoid double work.
$launchArgs = @()
if ($downloadedLatest) { $launchArgs = @('--no-update') }
Write-Step "Launching NIGHTFALL"
Write-Log "launch binary: $launchExe args: $($launchArgs -join ' ')"
if ($launchArgs.Count -gt 0)
{
    Start-Process -FilePath $launchExe -ArgumentList $launchArgs -WorkingDirectory (Split-Path $launchExe -Parent)
}
else
{
    # PS 5.1 rejects an empty -ArgumentList array; launch without the parameter.
    Start-Process -FilePath $launchExe -WorkingDirectory (Split-Path $launchExe -Parent)
}

Start-Sleep -Seconds 3
$proc = Get-Process NIGHTFALL -ErrorAction SilentlyContinue
if ($proc)
{
    Write-Host "Running (PID $($proc[0].Id)). Menu key: Insert." -ForegroundColor Green
    Write-Log "running pid=$($proc[0].Id)"
}
else
{
    Write-Host "The process exited immediately." -ForegroundColor Red
    Write-Log "launch failed: no NIGHTFALL process"
    # If SelfUpdate swapped the binary, the relaunched copy may take a moment;
    # give it one last chance before reporting failure.
    Start-Sleep -Seconds 3
    $proc = Get-Process NIGHTFALL -ErrorAction SilentlyContinue
    if ($proc)
    {
        Write-Host "Running after self-update swap (PID $($proc[0].Id))." -ForegroundColor Green
        Write-Log "running after swap pid=$($proc[0].Id)"
    }
    else
    {
        Read-Host "Press Enter to close"
    }
}
Write-Log "--- loader done ---"
