#requires -version 5
$ErrorActionPreference = 'Stop'

# Path-relative repo root: this script lives in <repo>\tools\desktop-loader, so
# it works unchanged from any clone of the repo (canonical tree, workbench
# clone, ...). No machine-specific paths are hardcoded.
$repoRoot   = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$desktop    = [Environment]::GetFolderPath('Desktop')
$folder     = Join-Path $desktop 'NIGHTFALL'
$appDir     = Join-Path $folder 'app'
$appExe     = Join-Path $appDir 'NIGHTFALL.exe'
$repoExe    = Join-Path $repoRoot 'NIGHTFALL.exe'
$buildExe   = Join-Path $repoRoot 'source\build\NIGHTFALL.exe'
$solution   = Join-Path $repoRoot 'source\claudeai.sln'
$logFile    = Join-Path $folder 'loader.log'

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
    Write-Host "==> $text" -ForegroundColor Cyan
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

New-Item -ItemType Directory -Force -Path $appDir | Out-Null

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
# 3. Exe acquisition, never downgrading a newer local build:
#    a) any existing local exe (repo root, this loader's app folder, or
#       source\build) wins - its built-in SelfUpdate will fetch a newer
#       GitHub Release build on launch if one exists;
#    b) only with no local exe at all, download the latest Release asset;
#    c) only if that fails, build Release x64 from the (pulled) source.
# ---------------------------------------------------------------------------
$exePath = $null
foreach ($candidate in @($repoExe, $appExe, $buildExe))
{
    if (Test-Path $candidate) { $exePath = $candidate; break }
}
$downloadedLatest = $false

if ($exePath)
{
    Write-Step "Using local exe (no download - SelfUpdate checks GitHub on launch)"
    Write-Log "local exe: $exePath"
}
else
{
    Write-Step "No local exe - downloading latest GitHub Release"
    New-Item -ItemType Directory -Force -Path $appDir | Out-Null
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if ($gh)
    {
        try
        {
            Push-Location $repoRoot
            & gh release download --pattern 'NIGHTFALL.exe' --dir $appDir --clobber 2>&1 | ForEach-Object { Write-Log "gh: $_" }
            $downloadedLatest = ($LASTEXITCODE -eq 0) -and (Test-Path $appExe)
        }
        catch { Write-Log "gh download failed: $($_.Exception.Message)" }
        finally { Pop-Location }
    }
    if (-not $downloadedLatest)
    {
        # Fallback without gh: derive owner/repo from the origin remote and
        # fetch the release asset directly.
        try
        {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            $remote = (& git -C $repoRoot remote get-url origin 2>$null)
            $slug = $null
            if ($remote -match 'github\.com[:/]([^/]+)/([^/\s]+?)(?:\.git)?\s*$') { $slug = "$($Matches[1])/$($Matches[2])" }
            if ($slug)
            {
                $url = "https://github.com/$slug/releases/latest/download/NIGHTFALL.exe"
                Write-Log "downloading $url"
                Invoke-WebRequest -Uri $url -OutFile $appExe -UseBasicParsing
                $downloadedLatest = Test-Path $appExe
            }
            else { Write-Log "could not derive GitHub slug from origin remote" }
        }
        catch { Write-Log "release download failed: $($_.Exception.Message)" }
    }
    if ($downloadedLatest) { $exePath = $appExe; Write-Log "downloaded latest release exe: $exePath" }
}

if (-not $exePath)
{
    # Last resort: build from source.
    $msbuild = Find-MSBuild
    if ($msbuild -and (Test-Path $solution))
    {
        Write-Step "Building Release x64 ($msbuild)"
        & $msbuild $solution /p:Configuration=Release /p:Platform=x64 ('/p:OutDir=' + $appDir + '\') /m /v:m
        Write-Log "msbuild exit code: $LASTEXITCODE"
        if ($LASTEXITCODE -eq 0 -and (Test-Path $appExe)) { $exePath = $appExe }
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
    Write-Host "No executable available (no local exe, release download failed, build failed)." -ForegroundColor Red
    Write-Log "no executable available"
    Read-Host "Press Enter to close"
    exit 1
}

# Keep the copies the in-app updater and older shortcuts expect in sync
# (mirrors only the exe chosen above - never a downgrade of an existing one,
# because downloads only happen when no local exe exists at all).
$mirrored = $true
try
{
    Copy-Item $exePath $repoExe -Force
    New-Item -ItemType Directory -Force -Path (Join-Path $repoRoot 'source\build') | Out-Null
    Copy-Item $exePath $buildExe -Force
}
catch
{
    $mirrored = $false
    Write-Host "Could not mirror the binary into the repo: $($_.Exception.Message)" -ForegroundColor Yellow
    Write-Log "mirror failed: $($_.Exception.Message)"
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
# 5. Launch.
# ---------------------------------------------------------------------------
# The app chdirs to its own folder, so the running copy has to sit next to
# offsets.json, configs and splash assets. Prefer the repo copy (all data is
# already there, freshly pulled in step 2); fall back to the app-folder copy
# and sync the data files next to it.
$launchExe = $repoExe
if (-not $mirrored -or -not (Test-Path $launchExe))
{
    Write-Host "Using app-folder copy; syncing offsets/configs/splash next to it." -ForegroundColor Yellow
    Copy-Item (Join-Path $repoRoot 'offsets.json') $appDir -Force -ErrorAction SilentlyContinue
    if (Test-Path (Join-Path $repoRoot 'splash')) { Copy-Item (Join-Path $repoRoot 'splash') $appDir -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path (Join-Path $repoRoot 'configs')) { Copy-Item (Join-Path $repoRoot 'configs') $appDir -Recurse -Force -ErrorAction SilentlyContinue }
    $launchExe = $exePath
}

# Launch args: normally NO --no-update, so the built-in SelfUpdate can fetch
# a newer GitHub Release build on startup. Exception: when this run just
# downloaded the latest Release asset, pass --no-update to avoid double work.
$launchArgs = @()
if ($downloadedLatest) { $launchArgs = @('--no-update') }
Write-Step "Launching NIGHTFALL"
Write-Log "launch binary: $launchExe args: $($launchArgs -join ' ')"
Start-Process -FilePath $launchExe -ArgumentList $launchArgs -WorkingDirectory (Split-Path $launchExe -Parent)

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
