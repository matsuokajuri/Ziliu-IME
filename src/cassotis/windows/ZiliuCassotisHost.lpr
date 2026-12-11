program ZiliuCassotisHost;

{ Native Windows transport for the Cassotis Free Pascal engine.
  CSIM 1.0 byte frames are carried over private inherited stdio pipes;
  diagnostics go exclusively to stderr. }
{$codepage utf8}
{$mode delphiunicode}
{$H+}
{$apptype console}

uses
    Windows,
    SysUtils,
    nc_version,
    nc_ipc_protocol,
    nc_ipc_dispatcher,
    nc_engine_service,
    nc_windows_runtime;

type
    TArgVector = array[0..15] of PWideChar;
    PArgVector = ^TArgVector;

    TLaunchOptions = record
        simplified_db: UnicodeString;
        traditional_db: UnicodeString;
        user_db: UnicodeString;
    end;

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

procedure parse_options(out options: TLaunchOptions; out version_only: Boolean);
var
    args: PArgVector;
    count, index: LongInt;
    key, value: UnicodeString;
    found_sc, found_tc, found_user: Boolean;
begin
    version_only := False;
    options := Default(TLaunchOptions);
    args := CommandLineToArgvW(GetCommandLineW, count);
    if args = nil then raise Exception.Create('Unable to read command line');
    try
        if (count = 2) and (UnicodeString(args^[1]) = '--version') then
        begin
            version_only := True;
            Exit;
        end;
        if (count <> 8) or (UnicodeString(args^[1]) <> '--stdio') then
            raise Exception.Create('Usage: ZiliuCassotisHost --stdio --dictionary SC ' +
                '--dictionary-traditional TC --user-dictionary USER');
        found_sc := False;
        found_tc := False;
        found_user := False;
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
            else
                raise Exception.Create('Missing, duplicate or invalid local dictionary argument');
            Inc(index, 2);
        end;
        if not (found_sc and found_tc and found_user) then
            raise Exception.Create('All dictionary arguments are required');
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

function read_request(const input: THandle; out request: TncIpcEnvelope): Boolean;
var
    bytes: TBytes;
    payload_size: DWord;
    consumed: SizeInt;
    error_text: UnicodeString;
begin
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
    if (not nc_try_decode_ipc_frame(bytes, request, consumed, error_text)) or
        (consumed <> Length(bytes)) then
        raise EncIpcProtocolError.Create('Invalid CSIM frame');
    Result := True;
end;

procedure serve_stdio(const options: TLaunchOptions);
var
    service: TncEngineService;
    dispatcher: TncIpcDispatcher;
    input, output: THandle;
    request, response: TncIpcEnvelope;
begin
    input := GetStdHandle(STD_INPUT_HANDLE);
    output := GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(input) <> FILE_TYPE_PIPE) or (GetFileType(output) <> FILE_TYPE_PIPE) then
        raise Exception.Create('The native Cassotis host requires inherited stdin/stdout pipes');
    nc_set_runtime_cpu_budget;
    if not FileExists(options.simplified_db) or not FileExists(options.traditional_db) then
        raise Exception.Create('A base dictionary is missing');
    service := TncEngineService.Create(options.simplified_db, options.traditional_db,
        options.user_db);
    try
        if not service.DictionaryReady then
            raise Exception.Create('Base dictionary open failed');
        if (options.user_db <> '') and not service.UserDictionaryReady then
            raise Exception.Create('Private user dictionary open failed');
        dispatcher := TncIpcDispatcher.Create(service);
        try
            while not dispatcher.ShutdownRequested and read_request(input, request) do
            begin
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
    version_only: Boolean;
begin
    // Upstream FPC source was built under a UTF-8 locale. Use the same
    // conversion code page for existing Pascal string boundaries on Windows.
    SetMultiByteConversionCodePage(CP_UTF8);
    try
        parse_options(options, version_only);
        if version_only then
            WriteLn(c_engine_version)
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