<#
.SYNOPSIS
  Measures the first-choice hit rate of the built engines on the fixed evaluation set.

.DESCRIPTION
  Runs tools/eval (ZiliuEval.exe) from existing build trees. Each run uses a fresh,
  disposable engine state under the output directory: it never reads or writes the
  user's dictionaries, never selects a candidate (so nothing is learned), and does not
  install, register or start the input method.

  Default build trees: build/windows-x64 (Rime, default) and build/windows-cassotis
  (experimental Cassotis). Engines whose build tree is missing are skipped.
#>
param(
  [ValidateSet('rime', 'cassotis')]
  [string[]] $Engine = @('rime', 'cassotis'),
  [string] $Config = 'Release',
  [string] $Cases = (Join-Path $PSScriptRoot '..\data\eval\ziliu-eval-v1.tsv'),
  [string] $OutDir = (Join-Path $PSScriptRoot ("..\build\eval\" + (Get-Date -Format 'yyyyMMdd-HHmmss')))
)

$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$trees = @{ rime = 'build\windows-x64'; cassotis = 'build\windows-cassotis' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$failed = $false

foreach ($name in $Engine) {
  $exe = Join-Path $root (Join-Path $trees[$name] "bin\$Config\ZiliuEval.exe")
  if (-not (Test-Path $exe)) {
    Write-Warning "skip ${name}: $exe not built"
    continue
  }
  $state = Join-Path $OutDir "state-$name"
  & $exe --engine $name --cases $Cases --state $state `
         --report (Join-Path $OutDir "$name-cases.tsv") --json (Join-Path $OutDir "$name-summary.json")
  if ($LASTEXITCODE -ne 0) { $failed = $true }
  # Engine state is disposable; keep only the reports.
  Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $state
}

Write-Host "Reports: $((Resolve-Path $OutDir).Path)"
if ($failed) { exit 1 }
