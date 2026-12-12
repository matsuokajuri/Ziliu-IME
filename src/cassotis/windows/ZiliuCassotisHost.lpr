program ZiliuCassotisHost;

{ Native Windows transport for the Cassotis Free Pascal engine.
  CSIM 1.0 byte frames are carried over private inherited stdio pipes;
  diagnostics go exclusively to stderr.

  Ziliu extensions (docs/MONTHLY-UPDATE.md), all optional:
  --personal-ranker FILE  additive personal short-word ranker (nc_personal_ranker)
  --user-patch FILE       verified user-dictionary instructions applied once at
                          start, before the first PONG ("R/A" lines)
  CSIM type 200           returns the captured short-word ranking groups of the
                          latest input change (ordinary host only) as type 201 }
{$codepage utf8}
{$mode delphiunicode}
{$H+}
{$apptype console}

uses
    Windows,
    SysUtils,
    Classes,
    nc_version,
    nc_ipc_protocol,
    nc_ipc_dispatcher,
    nc_engine_service,
    nc_personal_ranker,
    nc_private_context,
    nc_windows_runtime;

type
    TArgVector = array[0..15] of PWideChar;
    PArgVector = ^TArgVector;

    TLaunchOptions = record
        simplified_db: UnicodeString;
        traditional_db: UnicodeString;
        user_db: UnicodeString;
        personal_ranker: UnicodeString;
        user_patch: UnicodeString;
    end;

const
    c_ziliu_trace_request = 200;
    c_ziliu_trace_response = 201;

function CommandLineToArgvW(command_line: PWideChar;
    out argument_count: LongInt): PArgVector;
    stdcall; external 'shell32.dll' name 'CommandLineToArgvW';

procedure write_stderr(const message_text: UnicodeString);
var
    encoded: UTF8String;
    written: DWORD;
begin
    encoded := UTF8Encode(message_text + LineEnding);
    if Length(encoded) <> 0 then
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), encoded[1],
            Length(encoded), written, nil);
end;

function absolute_local_path(const path: UnicodeString): Boolean;
begin
    Result := (Length(path) >= 3) and
        CharInSet(path[1], ['a'..'z', 'A'..'Z']) and
        (path[2] = ':') and CharInSet(path[3], ['\', '/']);
end;

procedure parse_options(out options: TLaunchOptions; out version_only: Boolean;
    out features_only: Boolean);
var
    args: PArgVector;
    count, index: LongInt;
    key, value: UnicodeString;
    found_sc, found_tc, found_user, found_ranker, found_patch: Boolean;
begin
    version_only := False;
    features_only := False;
    options := Default(TLaunchOptions);
    args := CommandLineToArgvW(GetCommandLineW, count);
    if args = nil then raise Exception.Create('Unable to read command line');
    try
        if (count = 2) and (UnicodeString(args^[1]) = '--version') then
        begin
            version_only := True;
            Exit;
        end;
        // Lets the Broker use the extensions only with a host that has them.
        if (count = 2) and (UnicodeString(args^[1]) = '--ziliu-features') then
        begin
            features_only := True;
            Exit;
        end;
        if (count < 8) or (count > 12) or Odd(count) or (UnicodeString(args^[1]) <> '--stdio') then
            raise Exception.Create('Usage: ZiliuCassotisHost --stdio --dictionary SC ' +
                '--dictionary-traditional TC --user-dictionary USER ' +
                '[--personal-ranker FILE] [--user-patch FILE]');
        found_sc := False;
        found_tc := False;
        found_user := False;
        found_ranker := False;
        found_patch := False;
        index := 2;
        while index < count do
        begin
            key := UnicodeString(args^[index]);
            value := UnicodeString(args^[index + 1]);
            if (key = '--dictionary') and not found_sc and absolute_local_path(value) then
            begin
                found_sc := True;
                options.simplified_db := value;
            end
            else if (key = '--dictionary-traditional') and not found_tc and
                absolute_local_path(value) then
            begin
                found_tc := True;
                options.traditional_db := value;
            end
            else if (key = '--user-dictionary') and not found_user and
                ((value = '') or absolute_local_path(value)) then
            begin
                found_user := True;
                options.user_db := value;
            end
            else if (key = '--personal-ranker') and not found_ranker and
                absolute_local_path(value) then
            begin
                found_ranker := True;
                options.personal_ranker := value;
            end
            else if (key = '--user-patch') and not found_patch and absolute_local_path(value) then
            begin
                found_patch := True;
                options.user_patch := value;
            end
            else
                raise Exception.Create('Missing, duplicate or invalid local dictionary argument');
            Inc(index, 2);
        end;
        if not (found_sc and found_tc and found_user) then
            raise Exception.Create('All dictionary arguments are required');
        if found_patch and (options.user_db = '') then
            raise Exception.Create('A user patch needs a user dictionary');
        if (options.user_db <> '') and
            (nc_paths_equal(ExpandFileName(options.user_db), ExpandFileName(options.simplified_db)) or
            nc_paths_equal(ExpandFileName(options.user_db), ExpandFileName(options.traditional_db))) then
            raise Exception.Create('The writable user dictionary must be separate from base dictionaries');
    finally
        LocalFree(HLOCAL(args));
    end;
end;

function read_exact(const input: THandle; var bytes: TBytes; const start, count: SizeInt;
    const allow_initial_eof: Boolean): Boolean;
var
    cursor, target: SizeInt;
    received, failure: DWORD;
begin
    cursor := start;
    target := start + count;
    while cursor < target do
    begin
        received := 0;
        if not ReadFile(input, bytes[cursor], DWORD(target - cursor), received, nil) then
        begin
            failure := GetLastError;
            if (failure <> ERROR_BROKEN_PIPE) and (failure <> ERROR_HANDLE_EOF) then
                raise Exception.Create('Unable to read inherited input pipe');
        end;
        if received = 0 then
        begin
            if (cursor = start) and allow_initial_eof then Exit(False);
            raise EncIpcProtocolError.Create('Truncated CSIM frame');
        end;
        Inc(cursor, received);
    end;
    Result := True;
end;

procedure write_exact(const output: THandle; const bytes: TBytes);
var
    cursor: SizeInt;
    sent: DWORD;
begin
    cursor := 0;
    while cursor < Length(bytes) do
    begin
        if (not WriteFile(output, bytes[cursor], DWORD(Length(bytes) - cursor),
            sent, nil)) or (sent = 0) then
            raise Exception.Create('Unable to write inherited output pipe');
        Inc(cursor, sent);
    end;
end;

function read_u64(const bytes: TBytes; const offset: SizeInt): QWord;
var idx: Integer;
begin
    Result := 0;
    for idx := 7 downto 0 do
        Result := (Result shl 8) or bytes[offset + idx];
end;

procedure put_u32(var bytes: TBytes; const offset: SizeInt; const value: DWord);
begin
    bytes[offset] := value and $FF;
    bytes[offset + 1] := (value shr 8) and $FF;
    bytes[offset + 2] := (value shr 16) and $FF;
    bytes[offset + 3] := (value shr 24) and $FF;
end;

{ Ziliu private request: the captured ranking groups as one UTF-8 string
  (u32 length + bytes), echoing the request's id, context and generation. }
function trace_response(const request: TBytes): TBytes;
var
    text: UTF8String;
    idx: Integer;
begin
    Result := nil;
    text := UTF8Encode(nc_personal_capture_text);
    SetLength(Result, c_ipc_header_size + 4 + Length(text));
    for idx := 0 to c_ipc_header_size - 1 do
        Result[idx] := request[idx];
    Result[8] := c_ziliu_trace_response and $FF;
    Result[9] := c_ziliu_trace_response shr 8;
    put_u32(Result, 12, c_ipc_flag_response);
    put_u32(Result, 40, 4 + Length(text));
    put_u32(Result, c_ipc_header_size, Length(text));
    for idx := 1 to Length(text) do
        Result[c_ipc_header_size + 3 + idx] := Byte(text[idx]);
end;

function read_request(const input: THandle; out request: TncIpcEnvelope;
    out private_response: TBytes): Boolean;
var
    bytes: TBytes;
    payload_size: DWord;
    consumed: SizeInt;
    error_text: UnicodeString;
begin
    private_response := nil;
    SetLength(bytes, c_ipc_header_size);
    if not read_exact(input, bytes, 0, c_ipc_header_size, True) then Exit(False);
    if (bytes[0] <> Ord('C')) or (bytes[1] <> Ord('S')) or
        (bytes[2] <> Ord('I')) or (bytes[3] <> Ord('M')) then
        raise EncIpcProtocolError.Create('Invalid CSIM magic');
    payload_size := DWord(bytes[40]) or (DWord(bytes[41]) shl 8) or
        (DWord(bytes[42]) shl 16) or (DWord(bytes[43]) shl 24);
    if payload_size > c_ipc_max_payload_size then
        raise EncIpcProtocolError.Create('Oversized CSIM frame');
    SetLength(bytes, c_ipc_header_size + payload_size);
    read_exact(input, bytes, c_ipc_header_size, payload_size, False);
    if (bytes[8] = c_ziliu_trace_request) and (bytes[9] = 0) then
    begin
        if (payload_size <> 0) or (bytes[4] <> 1) or (bytes[5] <> 0) or
            (read_u64(bytes, 16) = 0) then
            raise EncIpcProtocolError.Create('Invalid private CSIM frame');
        private_response := trace_response(bytes);
        Exit(True);
    end;
    if (not nc_try_decode_ipc_frame(bytes, request, consumed, error_text)) or
        (consumed <> Length(bytes)) then
        raise EncIpcProtocolError.Create('Invalid CSIM frame');
    Result := True;
end;

{ Applies verified "R<TAB>pinyin<TAB>word" / "A<TAB>pinyin<TAB>word<TAB>n" lines:
  removals through the engine, additions through its own word import. }
procedure apply_user_patch(const service: TncEngineService; const path: UnicodeString);
var
    text, import_text, import_path: UnicodeString;
    fields, lines: TArray<UnicodeString>;
    line: UnicodeString;
    count, entries, imported: Integer;
    encoded: UTF8String;
    stream: TFileStream;
begin
    if not nc_read_utf8_file(path, 4 * 1024 * 1024, text) then
        raise Exception.Create('Unable to read the user patch');
    import_text := '';
    lines := nc_split_text(text, #10);
    for line in lines do
    begin
        if line = '' then Continue;
        fields := nc_split_text(line, #9);
        if (Length(fields) = 3) and (fields[0] = 'R') and (fields[1] <> '') and
            (fields[2] <> '') then
            service.RemoveUserWord(fields[1], fields[2])  // Absent words are fine.
        else if (Length(fields) = 4) and (fields[0] = 'A') and (fields[1] <> '') and
            (fields[2] <> '') and TryStrToInt(UTF8Encode(fields[3]), count) and (count >= 1) and
            (count <= 50) then
            import_text := import_text + fields[2] + #9 + fields[1] + #9 + fields[3] + #10
        else
            raise Exception.Create('Invalid user patch instruction');
    end;
    if import_text = '' then Exit;
    import_path := path + '.import';
    encoded := UTF8Encode(import_text);
    stream := TFileStream.Create(UTF8Encode(import_path), fmCreate);
    try
        stream.WriteBuffer(encoded[1], Length(encoded));
    finally
        stream.Free;
    end;
    try
        if not service.ImportUserWords(import_path, entries, imported) then
            raise Exception.Create('User patch import failed');
    finally
        Windows.DeleteFileW(PWideChar(import_path));
    end;
end;

procedure serve_stdio(const options: TLaunchOptions);
var
    service: TncEngineService;
    dispatcher: TncIpcDispatcher;
    input, output: THandle;
    request, response: TncIpcEnvelope;
    private_response: TBytes;
    key: Integer;
begin
    input := GetStdHandle(STD_INPUT_HANDLE);
    output := GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(input) <> FILE_TYPE_PIPE) or (GetFileType(output) <> FILE_TYPE_PIPE) then
        raise Exception.Create('The native Cassotis host requires inherited stdin/stdout pipes');
    nc_set_runtime_cpu_budget;
    if not FileExists(options.simplified_db) or not FileExists(options.traditional_db) then
        raise Exception.Create('A base dictionary is missing');
    // Before the engine opens it: convert contexts stored in clear.
    nc_private_context_open(options.user_db);
    service := TncEngineService.Create(options.simplified_db, options.traditional_db,
        options.user_db);
    try
        if not service.DictionaryReady then
            raise Exception.Create('Base dictionary open failed');
        if (options.user_db <> '') and not service.UserDictionaryReady then
            raise Exception.Create('Private user dictionary open failed');
        // The personal ranker and feature capture belong to the user's own
        // (learning) host only; the no-learning restricted host gets neither.
        if (options.personal_ranker <> '') and (options.user_db <> '') and
            not nc_personal_ranker_load(options.personal_ranker) then
            write_stderr('Personal ranker rejected; using the stock ranker');
        nc_personal_capture_enable(options.user_db <> '');
        if options.user_patch <> '' then
            apply_user_patch(service, options.user_patch);
        dispatcher := TncIpcDispatcher.Create(service);
        try
            while not dispatcher.ShutdownRequested and
                read_request(input, request, private_response) do
            begin
                if private_response <> nil then
                begin
                    write_exact(output, private_response);
                    Continue;
                end;
                // Input changes start a fresh capture; paging keeps it.
                if request.message_type = imt_process_key then
                begin
                    key := -1;
                    if Length(request.payload) >= 6 then
                        key := request.payload[4] or (request.payload[5] shl 8);
                    if (key = 0) or (key = 1) then
                        nc_personal_capture_begin_request;
                end
                else if request.message_type = imt_reset_context then
                    nc_personal_capture_begin_request;
                dispatcher.DispatchRequest(request, response);
                write_exact(output, nc_encode_ipc_frame(response));
            end;
        finally
            dispatcher.Free;
        end;
    finally
        service.Free;
    end;
end;

var
    options: TLaunchOptions;
    version_only, features_only: Boolean;
begin
    // Upstream FPC source was built under a UTF-8 locale. Use the same
    // conversion code page for existing Pascal string boundaries on Windows.
    SetMultiByteConversionCodePage(CP_UTF8);
    try
        parse_options(options, version_only, features_only);
        if version_only then
            WriteLn(c_engine_version)
        else if features_only then
            WriteLn('ziliu-host-features 1 personal-ranker user-patch ranking-trace')
        else
            serve_stdio(options);
    except
        on e: Exception do
        begin
            write_stderr(UnicodeString(e.Message));
            Halt(2);
        end;
    end;
end.