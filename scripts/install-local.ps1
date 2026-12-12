<#
.SYNOPSIS
  Installs a local build side by side under Program Files and registers it as
  the system's Ziliu text service. Local use only: neither package is meant to
  be redistributed (docs/CASSOTIS.md; releases use package-alpha.ps1).

.DESCRIPTION
  1. -Stage (no elevation): collects the Release outputs of the Rime build (or of
     -Engine cassotis) into build\install-stage with a SHA-256 manifest.
  2. -Install (elevated): copies the verified payload into a NEW directory
     %ProgramFiles%\Ziliu\<Name>, runs ZiliuRegister install and confirms the
     registered path. On failure the previous registration is restored.
     Earlier version directories are kept for rollback. User data is not touched.
  3. -Autostart (no elevation): starts the registered Broker at logon, like the
     alpha installer does.

  Run the monthly-update registration afterwards with the installed executable.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true, ParameterSetName = 'Stage')] [switch] $Stage,
  [Parameter(ParameterSetName = 'Stage')] [ValidateSet('rime', 'cassotis')]
  [string] $Engine = 'rime',
  [Parameter(Mandatory = $true, ParameterSetName = 'Install')] [switch] $Install,
  [Parameter(Mandatory = $true, ParameterSetName = 'Autostart')] [switch] $Autostart,
  [Parameter(ParameterSetName = 'Install', Mandatory = $true)]
  [ValidatePattern('^(rime|cassotis)-[a-z0-9-]+$')] [string] $Name
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$stageRoot = Join-Path $root 'build\install-stage'
$payload = Join-Path $stageRoot 'payload'
$manifest = Join-Path $stageRoot 'manifest.sha256'
$clsid = 'Registry::HKEY_LOCAL_MACHINE\Software\Classes\CLSID\{7B9C1D3D-9D4E-4F02-A9A6-3EBA99CDE7B1}\InprocServer32'

function Get-TipPath {
  if (Test-Path -LiteralPath $clsid) { (Get-Item -LiteralPath $clsid).GetValue('') }
}
function Assert-Manifest([string] $Directory) {
  $lines = @(Get-Content -LiteralPath $manifest)
  foreach ($line in $lines) {
    $hash, $relative = $line -split '  ', 2
    $file = Join-Path $Directory $relative
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $hash) {
      throw "Hash mismatch: $file"
    }
  }
  if (@(Get-ChildItem -LiteralPath $Directory -Recurse -File -Force).Count -ne $lines.Count) {
    throw "Unexpected files in $Directory"
  }
}

if ($Stage) {
  $tree = @{ rime = 'windows-x64'; cassotis = 'windows-cassotis' }[$Engine]
  $bin = Join-Path $root "build\$tree\bin"
  $release = Join-Path $bin 'Release'
  if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
  New-Item -ItemType Directory -Path $payload | Out-Null
  foreach ($file in 'ZiliuBroker.exe', 'ZiliuRegister.exe', 'ZiliuTIP.dll', 'ZiliuUpdate.exe',
           'ZiliuUsageStats.exe') {
    Copy-Item -LiteralPath (Join-Path $release $file) -Destination $payload
  }
  foreach ($file in Get-Content (Join-Path $PSScriptRoot 'release\winui-self-contained-x64.txt')) {
    if ($file.Trim()) { Copy-Item -LiteralPath (Join-Path $bin $file.Trim()) -Destination $payload }
  }
  # WinUI resource directories: XAML assets and per-locale satellite files.
  Get-ChildItem -LiteralPath $bin -Directory |
    Where-Object { $_.Name -eq 'Microsoft.UI.Xaml' -or
                   $_.Name -match '^[A-Za-z]{2,3}(?:-[A-Za-z0-9]{2,8}){1,2}$' } |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $payload -Recurse }
  Copy-Item -LiteralPath (Join-Path $root 'data\eval') -Destination $payload -Recurse
  if ($Engine -eq 'rime') {
    Copy-Item -LiteralPath (Join-Path $release 'rime.dll') -Destination $payload
    foreach ($scheme in Get-ChildItem -LiteralPath (Join-Path $release 'data') -Directory) {
      $rime = New-Item -ItemType Directory -Path (Join-Path $payload "data\$($scheme.Name)")
      # Deployment caches, repository files and tools are not part of the data.
      Get-ChildItem -LiteralPath $scheme.FullName -Force |
        Where-Object { $_.Name -notin '.git', '.github', 'build', 'scripts', 'custom', 'AGENTS.md' } |
        ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $rime -Recurse }
    }
  } else {
    Copy-Item -LiteralPath (Join-Path $release 'cassotis') -Destination $payload -Recurse
  }
  Copy-Item -LiteralPath (Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY_NOTICES.md') `
    -Destination $payload
  if ($Engine -eq 'cassotis') {
    # The runtime must match the manifest the host build produced.
    $runtime = Get-Content -Raw (Join-Path $payload 'cassotis\stage-manifest.json') | ConvertFrom-Json
    foreach ($entry in $runtime.files.PSObject.Properties) {
      $actual = (Get-FileHash -LiteralPath (Join-Path $payload "cassotis\$($entry.Name)")).Hash
      if ($actual -ne $entry.Value) { throw "Cassotis runtime hash mismatch: $($entry.Name)" }
    }
  }
  Get-ChildItem -LiteralPath $payload -Recurse -File | Sort-Object FullName | ForEach-Object {
    "$((Get-FileHash -LiteralPath $_.FullName).Hash)  $($_.FullName.Substring($payload.Length + 1))"
  } | Set-Content -LiteralPath $manifest -Encoding utf8
  $files = @(Get-ChildItem -LiteralPath $payload -Recurse -File)
  Write-Host "Staged $($files.Count) files in $payload"
  return
}

if ($Autostart) {
  $broker = Join-Path (Split-Path -Parent (Get-TipPath)) 'ZiliuBroker.exe'
  if (-not (Test-Path -LiteralPath $broker)) { throw "No Broker beside the registered TIP: $broker" }
  Set-ItemProperty -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' `
    -Name 'ZiliuBroker' -Value "`"$broker`"" -Type String
  Write-Host "Broker starts at logon: $broker"
  return
}

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Run -Install from an elevated PowerShell.'
}
$log = Join-Path $stageRoot 'install.log'
Start-Transcript -LiteralPath $log -Force | Out-Null
try {
  $target = Join-Path $env:ProgramFiles "Ziliu\$Name"
  if (Test-Path -LiteralPath $target) { throw "Refusing to overwrite $target" }
  Assert-Manifest $payload
  $previous = Get-TipPath
  Copy-Item -LiteralPath $payload -Destination $target -Recurse
  Assert-Manifest $target
  $tip = Join-Path $target 'ZiliuTIP.dll'
  & (Join-Path $target 'ZiliuRegister.exe') install
  $code = $LASTEXITCODE
  if ($code -ne 0 -or (Get-TipPath) -ne $tip) {
    $message = "Registration failed (exit $code)."
    if ($previous) {
      # ZiliuRegister registers the DLL beside itself: borrow it for the old directory.
      $oldRegister = Join-Path (Split-Path -Parent $previous) 'ZiliuRegister.exe'
      if (-not (Test-Path -LiteralPath $oldRegister)) {
        Copy-Item -LiteralPath (Join-Path $target 'ZiliuRegister.exe') -Destination $oldRegister
      }
      & $oldRegister install
      $message += " Previous registration restored: $((Get-TipPath) -eq $previous)."
    }
    throw $message
  }
  [ordered]@{
    previous = $previous
    installed = $tip
    source_commit = (& git -C $root -c "safe.directory=$($root.Replace('\', '/'))" rev-parse HEAD)
    manifest_sha256 = (Get-FileHash -LiteralPath $manifest).Hash
    utc = [DateTime]::UtcNow.ToString('o')
  } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $target 'install-receipt.json') -Encoding utf8
  Write-Host "INSTALLED $tip"
} catch {
  Write-Host "FAILED $_"
  throw
} finally {
  Stop-Transcript | Out-Null
}
