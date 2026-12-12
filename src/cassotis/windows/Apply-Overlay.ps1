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
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'nc_personal_ranker.pas') -Destination (Join-Path $SourceDirectory 'engine')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'nc_private_context.pas') -Destination (Join-Path $SourceDirectory 'dictionary')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'ziliu_engine.inc') -Destination (Join-Path $SourceDirectory 'engine')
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
# Thread count: keep the upstream default (available CPUs, capped by
# c_max_threads). A fixed 2-thread budget was only a test-VM resource limit.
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
    char_lm_host := TncCharLmHost.Create(runtime_directory, False, 0);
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

# Ziliu personal re-ranking (docs/MONTHLY-UPDATE.md). The only change to the
# ranking path: after the stock short-word tree score (and after the upstream
# diagnostic trace, which keeps printing the stock score), add the personal
# adjustment, which is 0 unless the host loaded a --personal-ranker file. The
# same call captures the group's features for the local usage log; unlike
# assigning nc_char_lm_short_trace it does not change which views are scored.
$lm = 'engine\nc_char_lm.pas'
Update-Pascal $lm 'uses Generics.Collections, Generics.Defaults, nc_types;' 'uses Generics.Collections, Generics.Defaults, nc_types, nc_personal_ranker;'
Update-Pascal $lm @"
                nc_char_lm_short_trace(line + #9 + FloatToStr(score, DefaultFormatSettings));
            end;
"@ @"
                nc_char_lm_short_trace(line + #9 + FloatToStr(score, DefaultFormatSettings));
            end;
            score := score + nc_personal_short_adjust(detail, with_context,
                candidates[at].text, score);
            original_scores[at] := score;
"@

# A user-dictionary patch may remove words; the service had no context-free
# entry point for the engine's existing remove_user_candidate.
Update-Pascal $service @"
        function ImportUserWords(const path: string; out entries, imported: Integer): Boolean; override;
"@ @"
        function ImportUserWords(const path: string; out entries, imported: Integer): Boolean; override;
        function RemoveUserWord(const pinyin: string; const text: string): Boolean;
"@
Update-Pascal $service @"
function TncEngineService.ImportUserWords(const path: string; out entries, imported: Integer): Boolean;
"@ @"
function TncEngineService.RemoveUserWord(const pinyin: string; const text: string): Boolean;
begin
    Result := (FEngine <> nil) and FEngine.remove_user_candidate(pinyin, text);
    if not Result then Exit;
    FContexts.ClearCompositions;
    FLoadedContextId := c_invalid_context_id;
    FEngine.Reset;
end;

function TncEngineService.ImportUserWords(const path: string; out entries, imported: Integer): Boolean;
"@

# The characters before the caret that a choice was made after are document
# text: keep them only as keyed hashes (nc_private_context.pas). Lookups are by
# equality, so the learned bonus is the same.
$dictionary = 'engine\nc_dictionary_sqlite.pas'
Update-Pascal $dictionary 'uses nc_chinese_script;' 'uses nc_chinese_script, nc_private_context;'
Update-Pascal $dictionary @"
    if execute_statement(insert_sql) and execute_statement(update_sql) then
    begin
        if m_context_query_choice_bonus_cache <> nil then
"@ @"
    context_value := nc_protect_context(context_value);
    if context_value = '' then Exit;
    if execute_statement(insert_sql) and execute_statement(update_sql) then
    begin
        if m_context_query_choice_bonus_cache <> nil then
"@
Update-Pascal $dictionary @"
    try
        if m_stmt_context_query_choice_bonus = nil then
"@ @"
    context_value := nc_protect_context(context_value);
    if context_value = '' then Exit;
    try
        if m_stmt_context_query_choice_bonus = nil then
"@

# Input habits the stock engine does not cover (ziliu_engine.inc): a single
# initial ranked by the text before it, a last syllable typed as its initial in
# a phrase that is no dictionary word, and one transposed pair of letters.
$engine = 'engine\nc_engine_intf.pas'
Update-Pascal $engine @"
        m_single_char_lm_logp: TArray<Single>;
"@ @"
        m_single_char_lm_logp: TArray<Single>;
        m_ziliu_heads: array of record key, text: string; end;
"@
Update-Pascal $engine @"
        function apply_mixed_abbreviation_top(var candidates: TncCandidateList;
"@ @"
        function ziliu_ranking_context: string;
        function ziliu_swap_trailing_ian(const value: string): string;
        function ziliu_apply_trailing_initial(var candidates: TncCandidateList;
            var source_indices: TArray<Integer>; const page_size: Integer): Boolean;
        function ziliu_offer_swapped_syllable(var candidates: TncCandidateList;
            var source_indices: TArray<Integer>; const page_size: Integer): Boolean;
        function apply_mixed_abbreviation_top(var candidates: TncCandidateList;
"@
Update-Pascal $engine @"
function TncEngine.build_tail_word_candidates(const syllables: TncPinyinParseResult;
"@ @"
{`$I ziliu_engine.inc}

function TncEngine.build_tail_word_candidates(const syllables: TncPinyinParseResult;
"@
# One letter is no syllable to the model ordering, and left before it runs.
Update-Pascal $engine @"
        not nc_is_canonical_pinyin_syllable(LowerCase(query)) then
        Exit;
    // Learned query choices keep their place.
"@ @"
        not (nc_is_canonical_pinyin_syllable(LowerCase(query)) or
        ((Length(query) = 1) and CharInSet(query[1], ['b'..'d', 'f'..'h', 'j'..'n', 'p'..'t', 'w'..'z']))) then
        Exit;
    // Learned query choices keep their place.
"@
Update-Pascal $engine @"
    if m_last_lookup_all_initial_fast then
    begin
        page_count := get_page_count_internal(page_size);
"@ @"
    if m_last_lookup_all_initial_fast then
    begin
        if (Length(normalized_pinyin) = 1) and not is_shuangpin_input then
            single_chars_lm_ordered := order_single_chars_by_lm(ziliu_ranking_context,
                normalized_pinyin);
        page_count := get_page_count_internal(page_size);
"@
Update-Pascal $engine @"
            if apply_mixed_abbreviation_top(Result, visible_source_indices,
                visible_page_size) then
                short_context_swapped := True;
"@ @"
            if apply_mixed_abbreviation_top(Result, visible_source_indices,
                visible_page_size) then
                short_context_swapped := True;
            if ziliu_offer_swapped_syllable(Result, visible_source_indices,
                visible_page_size) then
                short_context_swapped := True;
            if ziliu_apply_trailing_initial(Result, visible_source_indices,
                visible_page_size) then
                short_context_swapped := True;
"@
Update-Pascal $engine @"
        m_last_lookup_key := lookup_text;
        if is_compact_all_single_initial_query_text(lookup_text, 8) then
"@ @"
        if has_safe_trailing_initial_typing_state and
            not ((m_dictionary <> nil) and
            m_dictionary.lookup_mixed_abbreviation_words(lookup_text, mixed_abbreviation_words)) then
        begin
            normalized_lookup_text := ziliu_swap_trailing_ian(lookup_text);
            if normalized_lookup_text <> '' then
            begin
                m_last_lookup_normalized_from := lookup_text;
                lookup_text := normalized_lookup_text;
            end;
        end;
        m_last_lookup_key := lookup_text;
        if is_compact_all_single_initial_query_text(lookup_text, 8) then
"@
# Upstream stops correcting a transposed pair beyond eight letters, about three
# syllables. Parsing is cached; inputs up to here cost well under a millisecond.
Update-Pascal $engine @"
    if Length(value) > 8 then
    begin
        Exit;
    end;

    best_value := '';
"@ @"
    if Length(value) > 24 then
    begin
        Exit;
    end;

    best_value := '';
"@
