<#
.SYNOPSIS
  Registers, disables, enables or removes the "Ziliu Monthly Update" scheduled task.

.DESCRIPTION
  The task runs ZiliuUpdate.exe (docs/MONTHLY-UPDATE.md) for the current user:
  on the 1st of every month at 10:37, only while this user is logged on (the raw
  log is DPAPI-encrypted for this user and Google Drive for desktop is mounted in
  the user's session), without elevation, without a window, at below-normal
  priority. A run missed because the computer was off or the user was logged off
  starts as soon as possible afterwards (StartWhenAvailable), e.g. after the next
  boot and logon. It never wakes the computer.

  Stop it at any time:
    pwsh -File scripts\register-monthly-update.ps1 -Disable     (keep, but never run)
    pwsh -File scripts\register-monthly-update.ps1 -Unregister  (remove)
  or in Task Scheduler (taskschd.msc) > Task Scheduler Library > "Ziliu Monthly Update".
#>
[CmdletBinding(DefaultParameterSetName = 'Register')]
param(
  [Parameter(ParameterSetName = 'Register')]
  [string] $Executable = (Join-Path $PSScriptRoot '..\build\windows-cassotis\bin\Release\ZiliuUpdate.exe'),
  [Parameter(ParameterSetName = 'Disable')] [switch] $Disable,
  [Parameter(ParameterSetName = 'Enable')] [switch] $Enable,
  [Parameter(ParameterSetName = 'Unregister')] [switch] $Unregister
)

$ErrorActionPreference = 'Stop'
$name = 'Ziliu Monthly Update'

if ($Unregister) {
  Unregister-ScheduledTask -TaskName $name -Confirm:$false
  Write-Host "Removed '$name'."
  return
}
if ($Disable) {
  Disable-ScheduledTask -TaskName $name | Out-Null
  Write-Host "Disabled '$name' (re-enable with -Enable)."
  return
}
if ($Enable) {
  Enable-ScheduledTask -TaskName $name | Out-Null
  Write-Host "Enabled '$name'."
  return
}

$exe = (Resolve-Path -LiteralPath $Executable).Path
$user = [Security.Principal.WindowsIdentity]::GetCurrent().Name
$escape = { param($text) [Security.SecurityElement]::Escape($text) }
# First boundary: the 1st of next month (a past boundary could count as missed).
$start = (Get-Date -Day 1 -Hour 10 -Minute 37 -Second 0).AddMonths(1).ToString('yyyy-MM-ddTHH:mm:ss')

# Monthly calendar triggers are only available through task XML.
$xml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.4" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>Ziliu input method: monthly local statistics export, personal ranker retraining, user-dictionary patch pickup and verified update. Raw logs never leave this computer. Disable: scripts\register-monthly-update.ps1 -Disable</Description>
    <URI>\$(& $escape $name)</URI>
  </RegistrationInfo>
  <Triggers>
    <CalendarTrigger>
      <StartBoundary>$start</StartBoundary>
      <Enabled>true</Enabled>
      <ScheduleByMonth>
        <DaysOfMonth><Day>1</Day></DaysOfMonth>
        <Months>
          <January /><February /><March /><April /><May /><June />
          <July /><August /><September /><October /><November /><December />
        </Months>
      </ScheduleByMonth>
    </CalendarTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>$(& $escape $user)</UserId>
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <AllowHardTerminate>true</AllowHardTerminate>
    <StartWhenAvailable>true</StartWhenAvailable>
    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>
    <IdleSettings>
      <StopOnIdleEnd>false</StopOnIdleEnd>
      <RestartOnIdle>false</RestartOnIdle>
    </IdleSettings>
    <AllowStartOnDemand>true</AllowStartOnDemand>
    <Enabled>true</Enabled>
    <Hidden>false</Hidden>
    <RunOnlyIfIdle>false</RunOnlyIfIdle>
    <WakeToRun>false</WakeToRun>
    <ExecutionTimeLimit>PT2H</ExecutionTimeLimit>
    <Priority>7</Priority>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>$(& $escape $exe)</Command>
      <Arguments>--run</Arguments>
      <WorkingDirectory>$(& $escape (Split-Path -Parent $exe))</WorkingDirectory>
    </Exec>
  </Actions>
</Task>
"@

Register-ScheduledTask -TaskName $name -Xml $xml -Force | Out-Null
$task = Get-ScheduledTask -TaskName $name
$info = Get-ScheduledTaskInfo -TaskName $name
Write-Host "Registered '$name' for $user."
Write-Host "  Runs: $exe --run"
Write-Host "  Next run: $($info.NextRunTime)  (missed runs start when the computer is next available)"
Write-Host "  State: $($task.State)"
Write-Host "Stop it: pwsh -File scripts\register-monthly-update.ps1 -Disable   (or -Unregister)"
