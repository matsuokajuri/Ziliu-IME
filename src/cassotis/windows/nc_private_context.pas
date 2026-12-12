unit nc_private_context;

{ Ziliu: the engine remembers which word was chosen after which two to four
  characters (dict_user_context_query_choice). Those characters are document
  text and upstream stores them in clear. Here the table holds only
  HMAC-SHA256 values under a random key that Windows encrypts for this user
  (DPAPI) in "<user dictionary>.ctxkey". The lookup is by equality, so ranking
  is unchanged. Without the key nothing is stored: fail closed. }
{$codepage utf8}
{$mode delphiunicode}
{$H+}

interface

{ Loads or creates the key and converts rows written in clear by an earlier
  version, removing their remains from the file. Call before the engine opens
  the dictionary. Never raises. }
procedure nc_private_context_open(const user_db: UnicodeString);
{ '' when no key is available. }
function nc_protect_context(const text: UnicodeString): UnicodeString;

implementation

uses Windows, SysUtils, Classes, nc_sqlite;

const
    c_prefix = 'h1:';
    c_key_size = 32;
    c_crypt_ui_forbidden = 1;
    c_hash_hmac = 8;
    c_system_preferred_rng = 2;
    c_replace_existing = 1;
    c_write_through = 8;

type
    TBlob = record
        size: DWORD;
        data: PByte;
    end;
    TDigest = array[0..31] of Byte;

function CryptProtectData(constref input: TBlob; description: PWideChar; entropy, reserved,
    prompt: Pointer; flags: DWORD; out output: TBlob): BOOL; stdcall;
    external 'crypt32.dll' name 'CryptProtectData';
function CryptUnprotectData(constref input: TBlob; description, entropy, reserved,
    prompt: Pointer; flags: DWORD; out output: TBlob): BOOL; stdcall;
    external 'crypt32.dll' name 'CryptUnprotectData';
function BCryptGenRandom(algorithm: Pointer; buffer: PByte; size, flags: ULONG): LongInt; stdcall;
    external 'bcrypt.dll' name 'BCryptGenRandom';
function BCryptOpenAlgorithmProvider(out algorithm: Pointer; id, implementation_name: PWideChar;
    flags: ULONG): LongInt; stdcall; external 'bcrypt.dll' name 'BCryptOpenAlgorithmProvider';
function BCryptHash(algorithm: Pointer; secret: PByte; secret_size: ULONG; input: PByte;
    input_size: ULONG; output: PByte; output_size: ULONG): LongInt; stdcall;
    external 'bcrypt.dll' name 'BCryptHash';

var
    g_algorithm: Pointer = nil;
    g_key: array[0..c_key_size - 1] of Byte;
    g_ready: Boolean = False;

function read_key(const path: UnicodeString): Boolean;
var
    stream: TFileStream;
    bytes: TBytes;
    input, output: TBlob;
begin
    Result := False;
    if not FileExists(path) then Exit;
    stream := TFileStream.Create(UTF8Encode(path), fmOpenRead or fmShareDenyWrite);
    try
        if (stream.Size < 16) or (stream.Size > 4096) then Exit;
        SetLength(bytes, stream.Size);
        stream.ReadBuffer(bytes[0], Length(bytes));
    finally
        stream.Free;
    end;
    input.size := Length(bytes);
    input.data := @bytes[0];
    if not CryptUnprotectData(input, nil, nil, nil, nil, c_crypt_ui_forbidden, output) then Exit;
    if output.size = c_key_size then
    begin
        Move(output.data^, g_key[0], c_key_size);
        Result := True;
    end;
    FillChar(output.data^, output.size, 0);
    LocalFree(HLOCAL(output.data));
end;

function create_key(const path: UnicodeString): Boolean;
var
    stream: TFileStream;
    input, output: TBlob;
    temporary: UnicodeString;
begin
    Result := False;
    if BCryptGenRandom(nil, @g_key[0], c_key_size, c_system_preferred_rng) <> 0 then Exit;
    input.size := c_key_size;
    input.data := @g_key[0];
    if not CryptProtectData(input, nil, nil, nil, nil, c_crypt_ui_forbidden, output) then Exit;
    temporary := path + '.tmp';
    try
        stream := TFileStream.Create(UTF8Encode(temporary), fmCreate);
        try
            stream.WriteBuffer(output.data^, output.size);
        finally
            stream.Free;
        end;
        Result := MoveFileExW(PWideChar(temporary), PWideChar(path),
            c_replace_existing or c_write_through);
    finally
        LocalFree(HLOCAL(output.data));
    end;
end;

function nc_protect_context(const text: UnicodeString): UnicodeString;
const
    hex_digits: UnicodeString = '0123456789abcdef';
var
    bytes: UTF8String;
    digest: TDigest;
    idx: Integer;
begin
    Result := '';
    if (not g_ready) or (text = '') then Exit;
    bytes := UTF8Encode(text);
    if BCryptHash(g_algorithm, @g_key[0], c_key_size, @bytes[1], Length(bytes), @digest[0],
        SizeOf(digest)) <> 0 then Exit;
    // 128 bits are plenty for equality.
    SetLength(Result, 32);
    for idx := 0 to 15 do
    begin
        Result[idx * 2 + 1] := hex_digits[(digest[idx] shr 4) + 1];
        Result[idx * 2 + 2] := hex_digits[(digest[idx] and $0F) + 1];
    end;
    Result := c_prefix + Result;
end;

procedure convert_rows(const user_db: UnicodeString);
var
    connection: TncSqliteConnection;
    stmt: Psqlite3_stmt;
    rows: array of Int64;
    texts: array of UnicodeString;
    idx: Integer;
    converted: UnicodeString;
    ok: Boolean;
begin
    rows := nil;
    texts := nil;
    connection := TncSqliteConnection.Create(user_db);
    try
        if not connection.Open then Exit;
        stmt := nil;
        // Fails on a new dictionary without the table: nothing to convert.
        if not connection.Prepare('SELECT rowid, context_suffix FROM ' +
            'dict_user_context_query_choice WHERE substr(context_suffix, 1, 3) <> ''' +
            c_prefix + '''', stmt) then Exit;
        while connection.Step(stmt) = SQLITE_ROW do
        begin
            SetLength(rows, Length(rows) + 1);
            SetLength(texts, Length(texts) + 1);
            rows[High(rows)] := connection.ColumnInt64(stmt, 0);
            texts[High(texts)] := connection.ColumnText(stmt, 1);
        end;
        connection.Finalize(stmt);
        if Length(rows) = 0 then Exit;
        connection.Exec('PRAGMA secure_delete=ON');
        if not connection.Exec('BEGIN IMMEDIATE') then Exit;
        ok := True;
        for idx := 0 to High(rows) do
        begin
            converted := nc_protect_context(texts[idx]);
            stmt := nil;
            if converted = '' then
                ok := ok and connection.Prepare(
                    'DELETE FROM dict_user_context_query_choice WHERE rowid = ?1', stmt) and
                    connection.BindInt64(stmt, 1, rows[idx])
            else
                ok := ok and connection.Prepare(
                    'UPDATE OR REPLACE dict_user_context_query_choice SET context_suffix = ?2 ' +
                    'WHERE rowid = ?1', stmt) and connection.BindInt64(stmt, 1, rows[idx]) and
                    connection.BindText(stmt, 2, converted);
            ok := ok and (connection.Step(stmt) = SQLITE_DONE);
            if stmt <> nil then connection.Finalize(stmt);
        end;
        if not ok then
        begin
            connection.Exec('ROLLBACK');
            Exit;
        end;
        // Rewrite the file and empty the write-ahead log: no clear text stays
        // behind in free pages.
        if connection.Exec('COMMIT') then
        begin
            connection.Exec('VACUUM');
            connection.Exec('PRAGMA wal_checkpoint(TRUNCATE)');
        end;
    finally
        connection.Free;
    end;
end;

procedure nc_private_context_open(const user_db: UnicodeString);
begin
    g_ready := False;
    if user_db = '' then Exit;
    try
        if BCryptOpenAlgorithmProvider(g_algorithm, 'SHA256', nil, c_hash_hmac) = 0 then
            g_ready := read_key(user_db + '.ctxkey') or create_key(user_db + '.ctxkey');
    except
        g_ready := False;
    end;
    try
        if FileExists(user_db) then convert_rows(user_db);
    except
        // The dictionary itself reports an unusable file when it opens it.
    end;
end;

end.
