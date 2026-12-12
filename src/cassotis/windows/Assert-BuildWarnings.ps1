[CmdletBinding()]
param([Parameter(Mandatory)][string]$Log, [switch]$EmitBaseline)
$ErrorActionPreference = 'Stop'

# Native FPC 3.2.2 exposes diagnostics from the frozen upstream engine and RTL
# that Delphi does not. Inventory exactly named units, warning IDs and counts.
# 4046: RTL generic enumerator generation. 4104/4105: upstream ANSI/Wide
# conversions, run under UTF-8 as on upstream Linux. 5061/5089/5093: FPC
# managed type initialization diagnostics. 6018: upstream constant branches.
# First-party host and glue warnings always fail; no global suppression.
$seen = [ordered]@{}
foreach ($line in (Get-Content -LiteralPath $Log)) {
    if ($line -notmatch ' Warning: ') { continue }
    if ($line -match '\\src\\([a-z]+\\nc_[a-z0-9_]+\.pas)\(\d+,\d+\) Warning: \((4046|4104|4105|5061|5089|5093|6018)\)') {
        $unit = $Matches[1].ToLowerInvariant().Replace('\', '/')
        $code = $Matches[2]
        if ($unit -eq 'common/nc_windows_runtime.pas' -or $unit -eq 'host/nc_model_assets.pas' -or
            $unit -eq 'engine/nc_personal_ranker.pas' -or $unit -eq 'dictionary/nc_private_context.pas') {
            if ($EmitBaseline -and $unit -eq 'host/nc_model_assets.pas') { continue }
            throw "First-party/platform boundary compile warning: $line"
        }
        $key = "$unit $code"
    } elseif ($line -match '\\rtl-generics\\generics\.collections\.ppu:generics\.dictionaries\.inc\(191,92\) Warning: \(4046\) .*abstract method "(DoMoveNext|GetCurrent)"') {
        $key = 'fpc-3.2.2/rtl-generics/dictionaries.inc 4046'
    } elseif ($EmitBaseline -and $line -match '\\service\\ZiliuCassotisHost\.lpr\(') {
        continue
    } else {
        throw "Unbaselined native FPC warning: $line"
    }
    if ($seen.Contains($key)) { $seen[$key]++ } else { $seen[$key] = 1 }
}
if ($EmitBaseline) {
    foreach ($key in ($seen.Keys | Sort-Object)) { "$key $($seen[$key])" }
    return
}
$expected = @{}
foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'fpc-3.2.2-win64-warning-baseline.txt'))) {
    if ($line -match '^(.+ \d+) (\d+)$') { $expected.Add($Matches[1], [int]$Matches[2]) }
    else { throw "Invalid native FPC warning baseline row: $line" }
}
foreach ($key in $seen.Keys) {
    if ((-not $expected.ContainsKey($key)) -or ($seen[$key] -gt $expected[$key])) {
        throw "Native FPC warning baseline exceeded: $key ($($seen[$key]))."
    }
}