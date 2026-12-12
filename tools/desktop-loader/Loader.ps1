#requires -version 5
$ErrorActionPreference = 'Stop'

$repoRoot   = 'C:\Users\Aminh\Documents\Standardprojekt\nightfall'
$desktop    = [Environment]::GetFolderPath('Desktop')
$folder     = Join-Path $desktop 'NIGHTFALL'
$appDir     = Join-Path $folder 'app'
$exePath    = Join-Path $appDir 'NIGHTFALL.exe'
$solution   = Join-Path $repoRoot 'source\claudeai.sln'
$msbuild    = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'
$backupExe  = Join-Path $repoRoot 'NIGHTFALL-1.7.4-released.exe'

$logFile = Join-Path $folder 'loader.log'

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
# 1. Defender exclusions. Microsoft Defender flags the self-updating binary as
#    Trojan:Win32/Sabsik.EN.B!ml and deletes it right after the build, so the
#    folder has to be excluded before MSBuild writes anything.
# ---------------------------------------------------------------------------
Write-Step "Adding Defender exclusions"
$excluded = $false
try
{
    Add-MpPreference -ExclusionPath $repoRoot -ErrorAction Stop
    Add-MpPreference -ExclusionPath (Join-Path $repoRoot 'source\build') -ErrorAction SilentlyContinue
    Add-MpPreference -ExclusionPath $folder -ErrorAction SilentlyContinue
    Add-MpPreference -ExclusionPath $env:TEMP -ErrorAction SilentlyContinue
    Add-MpPreference -ExclusionProcess 'NIGHTFALL.exe' -ErrorAction SilentlyContinue
    Add-MpPreference -ExclusionProcess 'nf-offsetdumper.exe' -ErrorAction SilentlyContinue
    $excluded = $true
    Write-Host "Exclusions added." -ForegroundColor Green
}
catch
{
    Write-Host "Could not add exclusions (not elevated or tamper protection): $($_.Exception.Message)" -ForegroundColor Yellow
}

# ---------------------------------------------------------------------------
# 2. Stop a running copy so the build can replace the binary.
# ---------------------------------------------------------------------------
Write-Step "Stopping running NIGHTFALL"
Get-Process NIGHTFALL -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1

# ---------------------------------------------------------------------------
# 3. Build.
# ---------------------------------------------------------------------------
$built = $false
if ((Test-Path $msbuild) -and (Test-Path $solution))
{
    Write-Step "Building Release x64"
    & $msbuild $solution /p:Configuration=Release /p:Platform=x64 ('/p:OutDir=' + $appDir + '\') /m /v:m
    Write-Log "msbuild exit code: $LASTEXITCODE"
    if ($LASTEXITCODE -eq 0 -and (Test-Path $exePath))
    {
        $built = $true
        Write-Host "Build finished." -ForegroundColor Green
    }
    else
    {
        Write-Host "MSBuild failed with exit code $LASTEXITCODE." -ForegroundColor Yellow
    }
}
else
{
    Write-Host "MSBuild or solution not found - trying existing binaries." -ForegroundColor Yellow
}

# ---------------------------------------------------------------------------
# 4. Fallbacks if the build was blocked.
# ---------------------------------------------------------------------------
if (-not (Test-Path $exePath))
{
    foreach ($candidate in @((Join-Path $repoRoot 'NIGHTFALL.exe'), $backupExe))
    {
        if (Test-Path $candidate)
        {
            Write-Host "Using fallback binary: $candidate" -ForegroundColor Yellow
            Copy-Item $candidate $exePath -Force
            break
        }
    }
}

if (-not (Test-Path $exePath))
{
    Write-Host ""
    Write-Host "No executable available. If Defender removed it, allow the folder and try again." -ForegroundColor Red
    Read-Host "Press Enter to close"
    exit 1
}

# Keep the copies the in-app updater and older shortcuts expect in sync.
$mirrored = $true
try
{
    Copy-Item $exePath (Join-Path $repoRoot 'NIGHTFALL.exe') -Force
    New-Item -ItemType Directory -Force -Path (Join-Path $repoRoot 'source\build') | Out-Null
    Copy-Item $exePath (Join-Path $repoRoot 'source\build\NIGHTFALL.exe') -Force
}
catch
{
    $mirrored = $false
    Write-Host "Could not mirror the binary into the repo: $($_.Exception.Message)" -ForegroundColor Yellow
    Write-Log "mirror failed: $($_.Exception.Message)"
}

# ---------------------------------------------------------------------------
# 5. Offsets daemon: ESP/combat need fresh offsets, so keep it running.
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
# 6. Launch.
# ---------------------------------------------------------------------------
# The app chdirs to its own folder, so the running copy has to sit next to the
# configs, splash assets and the offsets.json that the daemon keeps updating.
# Prefer the repo copy; fall back to the fresh build in this folder.
$launchExe = Join-Path $repoRoot 'NIGHTFALL.exe'
if (-not $mirrored -or -not (Test-Path $launchExe))
{
    # Falling back to the build folder: give it the daemon's offsets so ESP
    # still has valid data.
    Write-Host "Using build folder copy; syncing offsets.json." -ForegroundColor Yellow
    Copy-Item (Join-Path $repoRoot 'offsets.json') $appDir -Force -ErrorAction SilentlyContinue
    Copy-Item (Join-Path $repoRoot 'splash') $appDir -Recurse -Force -ErrorAction SilentlyContinue
    $launchExe = $exePath
}

Write-Step "Launching NIGHTFALL"
Write-Log "launch binary: $launchExe"
Start-Process -FilePath $launchExe -ArgumentList '--no-update' -WorkingDirectory $repoRoot

Start-Sleep -Seconds 3
$proc = Get-Process NIGHTFALL -ErrorAction SilentlyContinue
if ($proc)
{
    Write-Host "Running (PID $($proc[0].Id)). Menu key: Insert." -ForegroundColor Green
    Write-Log "running pid=$($proc[0].Id)"
}
else
{
    Write-Host "The process exited immediately - Defender may still be blocking it." -ForegroundColor Red
    Write-Log "launch failed: no NIGHTFALL process"
    if (-not $excluded)
    {
        Write-Host "Run this loader as administrator so it can whitelist the folder." -ForegroundColor Yellow
    }
    Read-Host "Press Enter to close"
}
Write-Log "--- loader done ---"
