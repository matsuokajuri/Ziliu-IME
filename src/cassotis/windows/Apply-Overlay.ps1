# Pinned transformation for Cassotis Linux Free Pascal v2.8.0 only.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$SourceDirectory)
$ErrorActionPreference = 'Stop'
$utf8 = [Text.UTF8Encoding]::new($false, $true)
function Update-Pascal([string]$Path, [string]$Before, [string]$After) {
    $file = Join-Path $SourceDirectory $Path
    $text = [IO.File]::ReadAllText($file, $utf8).Replace("`r`n", "`n")
    $Before = $Before.Replace("`r`n", "`n")
    $After = $After.Replace("`r`n", "`n")
    $index = $text.IndexOf($Before, [StringComparison]::Ordinal)
    if ($index -lt 0 -or $text.IndexOf($Before, $index + $Before.Length,
        [StringComparison]::Ordinal) -ge 0) {
        throw "Pinned Pascal overlay anchor missing or ambiguous: $file"
    }
    [IO.File]::WriteAllText($file, $text.Substring(0, $index) + $After +
        $text.Substring($index + $Before.Length), $utf8)
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'ZiliuCassotisHost.lpr') -Destination (Join-Path $SourceDirectory 'service')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'nc_windows_runtime.pas') -Destination (Join-Path $SourceDirectory 'common')
$charLm = 'host\nc_char_lm_host.pas'
$repair = 'host\nc_lm_repair_host.pas'
$sqlite = 'dictionary\nc_sqlite.pas'
$assets = 'host\nc_model_assets.pas'
$service = 'service\nc_engine_service.pas'

# DLLs are loaded from the host folder, not PATH and not the current directory.
Update-Pascal $charLm 'uses fpjson, nc_model_assets, nc_types, nc_platform_compat;' 'uses fpjson, nc_model_assets, nc_types, nc_platform_compat, nc_windows_runtime;'
Update-Pascal $repair 'uses fpjson, Character, Math, nc_model_assets, nc_char_lm_host, nc_char_lm;' 'uses fpjson, Character, Math, nc_model_assets, nc_char_lm_host, nc_char_lm, nc_windows_runtime;'
$oldLoad = @"
m_module := LoadLibrary(UTF8Encode(IncludeTrailingPathDelimiter(m_directory) +
            'libcassotis_pinyin_transformer_ort.so'));
"@
$newLoad = "m_module := nc_load_runtime_library('cassotis_pinyin_transformer_ort.dll');"
Update-Pascal $charLm $oldLoad $newLoad
Update-Pascal $repair $oldLoad $newLoad
Update-Pascal $sqlite "implementation`n`nfunction GetModuleDirectory" "implementation`n`nuses nc_windows_runtime;`n`nfunction GetModuleDirectory"
Update-Pascal $sqlite '    Result := ExtractFileDir(ExpandFileName(ParamStr(0)));' '    Result := nc_runtime_directory;'
Update-Pascal $sqlite '    FLibraryHandle := LoadLibrary(library_name);' @"
    if not nc_paths_equal(library_name, IncludeTrailingPathDelimiter(nc_runtime_directory) +
        'sqlite3.dll') then Exit(False);
    FLibraryHandle := nc_load_runtime_library('sqlite3.dll');
"@

# SHA-256 is native Windows BCrypt, not an external shell or executable.
Update-Pascal $assets 'uses jsonparser, Process;' 'uses jsonparser, Windows, nc_windows_runtime;'
Update-Pascal $assets @"
var stream: TFileStream; value: TJSONData;
begin
    stream := TFileStream.Create(UTF8Encode(path), fmOpenRead or fmShareDenyWrite);
    try
        value := GetJSON(stream);
    finally stream.Free; end;
"@ @"
var stream: THandleStream; value: TJSONData; file_handle: THandle;
begin
    file_handle := nc_open_read_file(path);
    if file_handle = INVALID_HANDLE_VALUE then
        raise Exception.Create('Unable to open model manifest');
    try
        stream := THandleStream.Create(file_handle);
        try
            value := GetJSON(stream);
        finally
            stream.Free;
        end;
    finally
        CloseHandle(file_handle);
    end;
"@
Update-Pascal $assets @"
var output: AnsiString; idx: Integer;
begin
    Result := False;
    if (Length(expected) <> 64) or not FileExists(path) then Exit;
    for idx := 1 to Length(expected) do
        if not CharInSet(expected[idx], ['0'..'9', 'a'..'f', 'A'..'F']) then Exit;
    // Verification runs only on the optional loader thread, never per key.
    // RunCommand drains its pipes while the child is running and checks status.
    if not RunCommand('/usr/bin/sha256sum', ['--', UTF8Encode(path)], output,
        [poNoConsole]) then Exit;
    Result := SameText(Copy(output, 1, 64), UTF8Encode(expected));
end;
"@ @"
begin
    Result := nc_file_sha256_matches(path, expected);
end;
"@

# Synchronous initialization makes the first PONG require both full models.
# Do not change scorer logic, ranking parameters, timeouts, or dictionaries.
Update-Pascal $charLm @"
    Result := nc_available_cpu_count;
    if Result < 1 then Result := 1;
    // Bound x86 worker synchronization without starving the shared 150M model.
    // Explicit diagnostic thread counts still bypass this production default.
    if Result > c_max_threads then Result := c_max_threads;
"@ @"
    Result := 2;
    if Result > c_max_threads then Result := c_max_threads;
"@
Update-Pascal $service '    nc_shortcut;' '    nc_shortcut, nc_windows_runtime;'
Update-Pascal $service '    char_lm_host: TncCharLmHost;' "    char_lm_host: TncCharLmHost;`n    repair_host: TncLmRepairHost;"
Update-Pascal $service @"
    runtime_directory := ExtractFileDir(ParamStr(0));
    FLocalRepair := TncLmRepairHost.Create(
        runtime_directory, True);
"@ @"
    runtime_directory := nc_runtime_directory;
    repair_host := TncLmRepairHost.Create(runtime_directory, False);
    FLocalRepair := repair_host;
    if not repair_host.ready then
        raise Exception.Create('Native character LM repair initialization failed');
"@
Update-Pascal $service @"
    char_lm_host := TncCharLmHost.Create(runtime_directory, True);
    FCharLm := char_lm_host;
"@ @"
    char_lm_host := TncCharLmHost.Create(runtime_directory, False, 2);
    FCharLm := char_lm_host;
    if not char_lm_host.char_lm_ready then
        raise Exception.Create('Native character LM initialization failed');
"@

# Do not probe Unix library names or any ambient DLL/search path on Windows.
# If staged, OpenCC 1.1.9's native C ABI and the same s2t/t2s dictionaries are
# used. Until then the absence follows the upstream non-conversion fallback.
$scriptConverter = 'common\nc_chinese_script.pas'
Update-Pascal $scriptConverter 'uses SysUtils, Dynlibs, SyncObjs;' 'uses SysUtils, Dynlibs, SyncObjs, nc_windows_runtime;'
Update-Pascal $scriptConverter @"
procedure initialize_converter;
const
    libraries: array[0..2] of AnsiString =
        ('libopencc.so.1.1', 'libopencc.so.2', 'libopencc.so.1');
var
    name: AnsiString;
    private_path: string;
begin
    if g_attempted then Exit;
    g_attempted := True;
    for name in libraries do
    begin
        g_library := LoadLibrary(name);
        if g_library <> NilHandle then Break;
    end;
    if open_converter('') then Exit;
    release_converter;

    // Read-only distributions can use the portable bundle without /usr writes
    // or changing the desktop framework's process-wide library search path.
    private_path := IncludeTrailingPathDelimiter(
        ExtractFilePath(ExpandFileName(ParamStr(0))) + 'opencc');
    g_dependency := LoadLibrary(UTF8Encode(private_path + 'libmarisa.so'));
    if g_dependency = NilHandle then Exit;
    g_library := LoadLibrary(UTF8Encode(private_path + 'libopencc.so'));
    if not open_converter(private_path) then release_converter;
end;
"@ @"
procedure initialize_converter;
var
    private_path: string;
begin
    if g_attempted then Exit;
    g_attempted := True;
    private_path := IncludeTrailingPathDelimiter(
        IncludeTrailingPathDelimiter(nc_runtime_directory) + 'opencc');
    g_library := nc_load_runtime_library('opencc.dll');
    if not open_converter(private_path) then release_converter;
end;
"@