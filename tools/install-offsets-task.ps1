param(
    [switch]$Uninstall
)

# Installs (or removes) the always-on offsets daemon at logon.
#
# Preferred: a Windows Scheduled Task. Some machines block task creation even
# for the current user ("Access denied"); in that case we fall back to a hidden
# WScript launcher in the user's Startup folder plus an HKCU Run entry. Both are
# per-user and need no elevation. The daemon holds a global mutex, so a double
# start is harmless.

$ErrorActionPreference = "Stop"
$taskName = "NIGHTFALL Offsets Daemon"
$root = Split-Path -Parent $PSScriptRoot
$daemon = Join-Path $PSScriptRoot "offsets-daemon.ps1"
$launcher = Join-Path $PSScriptRoot "offsets-daemon.vbs"
$startup = [Environment]::GetFolderPath("Startup")
$startupLink = Join-Path $startup "NIGHTFALL Offsets Daemon.vbs"
$runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$runValue = "wscript.exe `"$launcher`""

if ($Uninstall) {
    try { Unregister-ScheduledTask -TaskName $taskName -Confirm:$false } catch {}
    schtasks.exe /Delete /TN $taskName /F 2>$null | Out-Null
    Remove-Item -LiteralPath $startupLink -ErrorAction SilentlyContinue
    Remove-ItemProperty -Path $runKey -Name $taskName -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $launcher -ErrorAction SilentlyContinue
    Write-Host "Removed all NIGHTFALL offsets autostart entries."
    exit 0
}

if (-not (Test-Path $daemon)) {
    throw "Missing $daemon"
}

# Hidden launcher used by both the Startup folder and the Run key.
$vbs = @"
Set sh = CreateObject("WScript.Shell")
sh.CurrentDirectory = "$root"
sh.Run "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File ""$daemon""", 0, False
"@
Set-Content -LiteralPath $launcher -Value $vbs -Encoding ASCII

$powerShell = Join-Path $env:SystemRoot "System32\WindowsPowerShell\v1.0\powershell.exe"
$arguments = "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$daemon`""
$installed = $false

try {
    $action = New-ScheduledTaskAction -Execute $powerShell -Argument $arguments -WorkingDirectory $root
    $trigger = New-ScheduledTaskTrigger -AtLogOn
    $principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Limited
    $settings = New-ScheduledTaskSettingsSet `
        -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable `
        -MultipleInstances IgnoreNew -ExecutionTimeLimit ([TimeSpan]::Zero)

    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger `
        -Principal $principal -Settings $settings -Force `
        -Description "Keeps NIGHTFALL offsets rebased from the live Roblox client." | Out-Null

    Start-ScheduledTask -TaskName $taskName
    Write-Host "Registered and started scheduled task: $taskName"
    $installed = $true
}
catch {
    Write-Warning "Scheduled task creation failed ($($_.Exception.Message)); using per-user logon launcher."
}

if (-not $installed) {
    Copy-Item -LiteralPath $launcher -Destination $startupLink -Force
    Set-ItemProperty -Path $runKey -Name $taskName -Value $runValue
    Write-Host "Installed hidden logon launcher:"
    Write-Host "  $startupLink"
    Write-Host "  $runKey\$taskName"
}

# Start it now, hidden.
Start-Process -FilePath "wscript.exe" -ArgumentList "`"$launcher`"" -WindowStyle Hidden
Write-Host "Started NIGHTFALL offsets daemon."
Write-Host "Log: $PSScriptRoot\offsets-daemon.log"
