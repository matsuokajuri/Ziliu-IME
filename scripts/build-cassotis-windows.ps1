#requires -Version 7.2
[CmdletBinding()]
param([string]$OutputDirectory, [switch]$BootstrapOnly)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$cache = Join-Path $repo '.cache\cassotis'
$linuxPin = '9d2670bbcc0f04acc68b1e63fbec41ac958743e9'
$windowsPin = '6b389e8a29aec6f8b0a09f5c35952eeed12b0198'
$fpcName = 'fpc-3.2.2.x86_64-win64.tar'
$fpcUrl = 'https://downloads.freepascal.org/fpc/dist/3.2.2/x86_64-win64/' + $fpcName
$fpcHash = '10D776CF6E86DCCAB482B81285DA58A9CC8E0AA9C0558B78D3BF08D3981B4924'
$toolchain = Join-Path $cache 'toolchain'
$fpcTar = Join-Path $toolchain $fpcName
$fpcRoot = Join-Path $toolchain 'fpc-3.2.2-win64-portable'
$fpcBin = Join-Path $fpcRoot 'bin\x86_64-win64'
$compiler = Join-Path $fpcBin 'ppcx64.exe'

# Do not disturb the person using this computer, without idling on a memory
# threshold: run this script and everything it starts (tar, the single FPC
# compiler process; FPC compiles one unit at a time, so parallelism is 1) at
# below-normal CPU priority. Child processes inherit the priority class.
function Set-BackgroundPriority {
    $self = [Diagnostics.Process]::GetCurrentProcess()
    if ($self.PriorityClass -ne [Diagnostics.ProcessPriorityClass]::Idle) {
        $self.PriorityClass = [Diagnostics.ProcessPriorityClass]::BelowNormal
    }
}
function Assert-Admission {
    # Informational only: available memory includes reclaimable standby pages.
    $availableMiB = (Get-Counter '\Memory\Available MBytes' -ErrorAction SilentlyContinue).
        CounterSamples.CookedValue
    if ($availableMiB -and $availableMiB -lt 4096) {
        Write-Warning "Only $([int]$availableMiB) MiB available; compiling at below-normal priority."
    }
}
Set-BackgroundPriority
function Assert-PinnedHash([string]$Path, [string]$Sha) {
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash -ine $Sha) {
        throw "SHA-256 mismatch: $Path"
    }
}
function Invoke-Tar([string[]]$TarArgs) {
    & tar.exe @TarArgs
    if ($LASTEXITCODE -ne 0) { throw "Archive operation failed: $($TarArgs[0])" }
}
function Initialize-Compiler {
    [IO.Directory]::CreateDirectory($toolchain) | Out-Null
    if (-not (Test-Path -LiteralPath $fpcTar)) {
        $download = $fpcTar + '.' + [Guid]::NewGuid().ToString('N') + '.partial'
        Invoke-WebRequest -Uri $fpcUrl -OutFile $download -TimeoutSec 180
        Assert-PinnedHash $download $fpcHash
        [IO.File]::Move($download, $fpcTar)
    }
    Assert-PinnedHash $fpcTar $fpcHash
    if (-not (Test-Path -LiteralPath $compiler)) {
        if (Test-Path -LiteralPath $fpcRoot) { throw "Incomplete compiler directory: $fpcRoot" }
        if ([IO.DriveInfo]::new([IO.Path]::GetPathRoot($toolchain)).AvailableFreeSpace -lt 1GB) {
            throw 'At least 1 GiB of project-volume space is required for the portable compiler.'
        }
        Assert-Admission
        [IO.Directory]::CreateDirectory($fpcRoot) | Out-Null
        $innerEntry = 'fpc-3.2.2.x86_64-win64/binary.x86_64-win64.tar'
        Invoke-Tar @('-xf', $fpcTar, '-C', $fpcRoot, $innerEntry)
        $inner = Join-Path $fpcRoot $innerEntry
        $packages = @(
            'x86_64-win64-base.x86_64-linux.tar.gz',
            'units-fcl-base.x86_64-win64.tar.gz', 'units-fcl-json.x86_64-win64.tar.gz',
            'units-fcl-process.x86_64-win64.tar.gz', 'units-rtl-console.x86_64-win64.tar.gz',
            'units-rtl-extra.x86_64-win64.tar.gz', 'units-rtl-generics.x86_64-win64.tar.gz',
            'units-rtl-objpas.x86_64-win64.tar.gz', 'units-rtl-unicode.x86_64-win64.tar.gz',
            'units-winunits-base.x86_64-win64.tar.gz'
        )
        Invoke-Tar (@('-xf', $inner, '-C', $fpcRoot) + $packages)
        foreach ($package in $packages) {
            Invoke-Tar @('-xf', (Join-Path $fpcRoot $package), '-C', $fpcRoot)
        }
    }
    if ((& $compiler -n -iV) -ne '3.2.2' -or $LASTEXITCODE -ne 0) {
        throw 'The portable compiler did not report FPC 3.2.2.'
    }
}

Assert-Admission
Initialize-Compiler
if ($BootstrapOnly) { Write-Output $compiler; return }
$upstream = Join-Path $cache 'linux'
$native = Join-Path $cache 'ime'
if ((& git --no-optional-locks -C $upstream rev-parse HEAD) -ne $linuxPin -or $LASTEXITCODE -ne 0) {
    throw 'Cassotis Linux checkout does not match the required pin.'
}
if ((& git --no-optional-locks -C $native rev-parse HEAD) -ne $windowsPin -or $LASTEXITCODE -ne 0) {
    throw 'Cassotis Windows checkout does not match the required pin.'
}
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $cache ('windows-host-' + [Guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $OutputDirectory.StartsWith($cache + '\', [StringComparison]::OrdinalIgnoreCase) -or
    (Test-Path -LiteralPath $OutputDirectory)) {
    throw 'OutputDirectory must be a new directory under the project .cache\cassotis.'
}
$src = Join-Path $OutputDirectory 'src'
$units = Join-Path $OutputDirectory 'units'
$stage = Join-Path $OutputDirectory 'stage'
[IO.Directory]::CreateDirectory($units) | Out-Null
[IO.Directory]::CreateDirectory($stage) | Out-Null
$sourceTar = Join-Path $OutputDirectory 'upstream-source.tar'
& git --no-optional-locks -C $upstream archive --format=tar "--output=$sourceTar" $linuxPin src LICENSE
if ($LASTEXITCODE -ne 0) { throw 'Unable to construct pinned source overlay.' }
Invoke-Tar @('-xf', $sourceTar, '-C', $OutputDirectory)
& (Join-Path $repo 'src\cassotis\windows\Apply-Overlay.ps1') -SourceDirectory $src

Assert-Admission
# -n avoids ambient configuration. Use the same narrowly scoped FPC 3.2.2
# diagnostic suppressions as upstream (2091 and 4110); audit pinned Windows RTL/engine warnings.
$compilerArgs = @(
    '-n', '-Twin64', '-Mdelphiunicode', '-FcUTF8', '-CF64', '-vm2091', '-vm4110',
    '-O2', '-g', '-gl', '-Si', '-vewbq', "-FD$fpcBin", "-FE$stage", "-FU$units",
    ('-Fu' + (Join-Path $fpcRoot 'units\x86_64-win64\*')),
    ('-Fu' + (Join-Path $fpcRoot 'lib\fpc\3.2.2\units\x86_64-win64\*')),
    '-oZiliuCassotisHost.exe'
)
foreach ($unit in @('common', 'engine', 'dictionary', 'ipc', 'service', 'host')) {
    $compilerArgs += '-Fu' + (Join-Path $src $unit)
}
$log = Join-Path $OutputDirectory 'compile.log'
& $compiler @compilerArgs (Join-Path $src 'service\ZiliuCassotisHost.lpr') 2>&1 |
    Tee-Object -FilePath $log
if ($LASTEXITCODE -ne 0) { throw "Native Cassotis compile failed: $log" }
& (Join-Path $repo 'src\cassotis\windows\Assert-BuildWarnings.ps1') -Log $log

$dict = Join-Path $cache 'portable\cassotis-ime-linux-2.8.0-x86_64\root\usr\share\cassotis-ime'
$runtime = Join-Path $native 'out'
$assets = @(
    @((Join-Path $dict 'dict_sc.db'), 'dict_sc.db', 'F7C599F92282034D3D4AF95CA27E6DBB9E5708D0265471A8D273C335A4FAA904'),
    @((Join-Path $dict 'dict_tc.db'), 'dict_tc.db', 'E1263F9D3810C2B53B5EB710CE15DE8170B1B2A43BE1DFC8A0FCE0D4D115DAC9'),
    @((Join-Path $native 'third_party\sqlite\win64\sqlite3.dll'), 'sqlite3.dll', 'FAACD7FC2D16CFD4551D9082C6BFE064C86AAF23745393CA65E212DC19D62DFE'),
    @((Join-Path $runtime 'onnxruntime.dll'), 'onnxruntime.dll', '4CB41E89B8BF30578E1DD95E9C40292D61974A4BFCD666409302C4F0C5AA8CE0'),
    @((Join-Path $runtime 'onnxruntime_providers_shared.dll'), 'onnxruntime_providers_shared.dll', '3B164F0019863266971843BACA9551F015DB7E502E2D9C4575F74C6A2BBBB78A'),
    @((Join-Path $runtime 'cassotis_pinyin_transformer_ort.dll'), 'cassotis_pinyin_transformer_ort.dll', ''),
    @((Join-Path $runtime 'char_lm\char_lm.onnx'), 'char_lm\char_lm.onnx', '15DFEB8F116CBAB8AF6875198468D27B1AFFCA372E138B5A912D9AB043A1117E'),
    @((Join-Path $runtime 'char_lm\char_lm_vocab.bin'), 'char_lm\char_lm_vocab.bin', '376C19B415024A2350083CA7C229BBE9F1D11191E562EF8EE174FD3AFE7EC120'),
    @((Join-Path $runtime 'char_lm\pinyin_readings.json'), 'char_lm\pinyin_readings.json', '77A7CB4BC2B4159D78AF78D25032F30DE0F22376F3DFB961C85FE16F05877433'),
    @((Join-Path $runtime 'char_lm\runtime_manifest.json'), 'char_lm\runtime_manifest.json', '203E2351B83C14C25A20BDA3994CB94A45D27FA5F0E6576983EF39C312EE1F4B')
)
[IO.Directory]::CreateDirectory((Join-Path $stage 'char_lm')) | Out-Null
$records = [ordered]@{}
foreach ($item in $assets) {
    $sourceHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $item[0]).Hash
    if ($item[2] -and $sourceHash -ine $item[2]) { throw "Unexpected staged input hash: $($item[0])" }
    $dest = Join-Path $stage $item[1]
    Copy-Item -LiteralPath $item[0] -Destination $dest
    Assert-PinnedHash $dest $sourceHash
    $records.Add($item[1], $sourceHash)
}
$records.Add('ZiliuCassotisHost.exe', (Get-FileHash -LiteralPath (Join-Path $stage 'ZiliuCassotisHost.exe')).Hash)
[ordered]@{windows_ime_sha=$windowsPin; linux_engine_sha=$linuxPin; fpc_tar_sha256=$fpcHash; files=$records} |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $stage 'stage-manifest.json') -Encoding utf8
Write-Output "Native stage: $stage"