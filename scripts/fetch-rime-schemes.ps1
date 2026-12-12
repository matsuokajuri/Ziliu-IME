<#
.SYNOPSIS
  Downloads the pinned releases of the additional Rime schemes into
  .cache\rime-schemes: Rime Frost (GPL-3.0) and Wanxiang (CC BY 4.0) with its
  language model. Rime Ice is the third_party submodule.

.DESCRIPTION
  Files come only from the projects' own GitHub releases and must match the
  SHA-256 below. The build stages a scheme when its folder exists.
#>
$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '..\.cache\rime-schemes'
$downloads = Join-Path $root 'dl'
New-Item -ItemType Directory -Force -Path $downloads | Out-Null
$github = 'https://github.com'
$files = @(
  @{ Url = "$github/gaboolic/rime-frost/releases/download/1.0.6/rime-frost-schemas.zip"
     Sha = 'ef588b6ed789e07125869cc6612961de849b1947dc352e6a8364e91d67ce0a4a'; Folder = 'frost' },
  @{ Url = "$github/amzxyz/rime-wanxiang/releases/download/v18.3.0/rime-wanxiang-base.zip"
     Sha = 'b27218b5f5a417c5f18324d0a02f94e9b51aa9069564c400f435e07077febf9a'; Folder = 'wanxiang' },
  # The LTS tag is updated in place: a new model fails the check until reviewed.
  @{ Url = "$github/amzxyz/RIME-LMDG/releases/download/LTS/wanxiang-lts-zh-hans.gram"
     Sha = '9dee9f9135e46dd953cfd4d233d566d839f2447738503d6047211b2313ef8bf6' }
)
foreach ($file in $files) {
  $path = Join-Path $downloads (Split-Path -Leaf $file.Url)
  if (-not (Test-Path -LiteralPath $path)) {
    Invoke-WebRequest -Uri $file.Url -OutFile "$path.partial"
    Move-Item -LiteralPath "$path.partial" -Destination $path
  }
  if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $file.Sha) {
    throw "SHA-256 mismatch: $path"
  }
  if ($file.Folder -and -not (Test-Path -LiteralPath (Join-Path $root $file.Folder))) {
    Expand-Archive -LiteralPath $path -DestinationPath (Join-Path $root $file.Folder)
  }
}
Write-Host "Rime schemes ready in $((Resolve-Path $root).Path)"
