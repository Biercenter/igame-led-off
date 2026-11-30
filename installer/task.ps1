# ============================================================
#  GpuLedOff task helper
#  Called by the installer / uninstaller with no visible window.
#  Modes: install | uninstall
#  Exit codes: 0 = ok, 10 = register failed, 11 = verify failed
# ============================================================
param([string]$Mode = 'install')

$ErrorActionPreference = 'Stop'
$Task = 'GpuLedOff_Boot'
$Dst  = Join-Path $env:ProgramData 'GpuLedOff'
$Exe  = Join-Path $Dst 'GpuLedOff.exe'
$Me   = [Security.Principal.WindowsIdentity]::GetCurrent().Name

function Remove-TaskIfExists {
    $t = Get-ScheduledTask -TaskName $Task -ErrorAction SilentlyContinue
    if ($t) {
        Unregister-ScheduledTask -TaskName $Task -Confirm:$false -ErrorAction SilentlyContinue
    }
}

# Older builds wrote a log file there and locked the folder down with a deny ACE.
# The current program keeps no log at all, so drop the ACE and the log file but
# keep the folder: it now holds the user's settings.ini.
function Clear-OldLog {
    $logDir = Join-Path $env:LOCALAPPDATA 'GpuLedOff'
    if (-not (Test-Path -LiteralPath $logDir)) { return }
    try {
        $acl = Get-Acl -LiteralPath $logDir
        $changed = $false
        foreach ($ace in @($acl.Access)) {
            if ($ace.AccessControlType -eq 'Deny') {
                [void]$acl.RemoveAccessRule($ace)
                $changed = $true
            }
        }
        if ($changed) { Set-Acl -LiteralPath $logDir -AclObject $acl }
    } catch { }
    Remove-Item (Join-Path $logDir 'GpuLedOff.log') -Force -ErrorAction SilentlyContinue
    try {
        if ((Get-ChildItem -LiteralPath $logDir -Force | Measure-Object).Count -eq 0) {
            Remove-Item -LiteralPath $logDir -Force -ErrorAction SilentlyContinue
        }
    } catch { }
}

if ($Mode -eq 'uninstall') {
    try { Remove-TaskIfExists } catch { }
    try { Clear-OldLog } catch { }
    exit 0
}

# ---------------- install ----------------
try {
    Remove-TaskIfExists
    try { Clear-OldLog } catch { }

    $act = New-ScheduledTaskAction -Execute $Exe -WorkingDirectory $Dst
    $trg = New-ScheduledTaskTrigger -AtLogOn -User $Me
    $trg.Delay = 'PT2S'
    $prn = New-ScheduledTaskPrincipal -UserId $Me -LogonType Interactive -RunLevel Highest
    $set = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -MultipleInstances Queue -ExecutionTimeLimit (New-TimeSpan -Minutes 5) -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1)
    $set.Hidden = $true

    Register-ScheduledTask -TaskName $Task -Action $act -Trigger $trg -Principal $prn -Settings $set -Description 'Turn off iGame GPU LED and motherboard ARGB at logon' -Force -ErrorAction Stop | Out-Null

    if (-not (Get-ScheduledTask -TaskName $Task -ErrorAction SilentlyContinue)) { exit 11 }
} catch {
    exit 10
}

exit 0
