unit nc_windows_runtime;

{ Windows-only executable-relative runtime loading and streaming SHA-256.
  This is platform glue for the Cassotis v2.8.0 Free Pascal engine. }
{$codepage utf8}
{$mode delphiunicode}
{$H+}

interface

uses Windows;

function nc_runtime_directory: UnicodeString;
function nc_open_read_file(const path: UnicodeString): THandle;
function nc_paths_equal(const a, b: UnicodeString): Boolean;
function nc_load_runtime_library(const leaf: UnicodeString): HMODULE;
function nc_file_sha256_matches(const path, expected: UnicodeString): Boolean;
procedure nc_set_runtime_cpu_budget;

implementation

uses SysUtils;

const
    c_load_library_search_dll_load_dir = $00000100;
    c_load_library_search_system32 = $00000800;
    c_sha256_block_size = 64 * 1024;
    c_min_host_memory = QWord(8) shl 30;

type
    TBCryptHandle = Pointer;
    TNtStatus = LongInt;

    { Win64 JOBOBJECT_EXTENDED_LIMIT_INFORMATION, from the Windows SDK.
      A process-commit limit is stricter than a resident-memory target. }
    {$push}
    {$packrecords c}
    TNativeMemoryStatus = record
        length, load: DWORD;
        total_phys, available_phys, total_page_file, available_page_file,
            total_virtual, available_virtual, available_extended_virtual: QWord;
    end;

    TJobBasicLimits = record
        process_user_time, job_user_time: Int64;
        flags: DWORD;
        min_working_set, max_working_set: PtrUInt;
        active_process_limit: DWORD;
        affinity: PtrUInt;
        priority_class, scheduling_class: DWORD;
    end;

    TJobLimits = record
        basic: TJobBasicLimits;
        io_counters: array[0..5] of QWord;
        process_memory, job_memory, peak_process_memory, peak_job_memory: PtrUInt;
    end;
    {$pop}

function nc_memory_status(var status: TNativeMemoryStatus): BOOL; stdcall;
    external 'kernel32.dll' name 'GlobalMemoryStatusEx';
function nc_job_create(attributes: Pointer; name: PWideChar): THandle; stdcall;
    external 'kernel32.dll' name 'CreateJobObjectW';
function nc_job_set_info(job: THandle; info_class: DWORD; info: Pointer;
    length: DWORD): BOOL; stdcall;
    external 'kernel32.dll' name 'SetInformationJobObject';
function nc_job_assign(job, process: THandle): BOOL; stdcall;
    external 'kernel32.dll' name 'AssignProcessToJobObject';
function nc_affinity_get(process: THandle; process_mask, system_mask: PPtrUInt): BOOL;
    stdcall; external 'kernel32.dll' name 'GetProcessAffinityMask';

function BCryptOpenAlgorithmProvider(out algorithm: TBCryptHandle;
    algorithm_id, implementation_name: PWideChar; flags: ULONG): TNtStatus;
    stdcall; external 'bcrypt.dll' name 'BCryptOpenAlgorithmProvider';
function BCryptGetProperty(object_handle: TBCryptHandle; property_name: PWideChar;
    output: PByte; output_size: ULONG; out bytes_written: ULONG;
    flags: ULONG): TNtStatus;
    stdcall; external 'bcrypt.dll' name 'BCryptGetProperty';
function BCryptCreateHash(algorithm: TBCryptHandle; out hash: TBCryptHandle;
    hash_object: PByte; object_size: ULONG; secret: PByte;
    secret_size, flags: ULONG): TNtStatus;
    stdcall; external 'bcrypt.dll' name 'BCryptCreateHash';
function BCryptHashData(hash: TBCryptHandle; data: PByte; data_size,
    flags: ULONG): TNtStatus; stdcall; external 'bcrypt.dll' name 'BCryptHashData';
function BCryptFinishHash(hash: TBCryptHandle; data: PByte; data_size,
    flags: ULONG): TNtStatus; stdcall; external 'bcrypt.dll' name 'BCryptFinishHash';
function BCryptDestroyHash(hash: TBCryptHandle): TNtStatus;
    stdcall; external 'bcrypt.dll' name 'BCryptDestroyHash';
function BCryptCloseAlgorithmProvider(algorithm: TBCryptHandle;
    flags: ULONG): TNtStatus;
    stdcall; external 'bcrypt.dll' name 'BCryptCloseAlgorithmProvider';

function nc_runtime_directory: UnicodeString;
var
    path: array[0..32767] of WideChar;
    count: DWORD;
    full_path: UnicodeString;
begin
    count := GetModuleFileNameW(0, @path[0], Length(path));
    if (count = 0) or (count >= Length(path)) then
        raise Exception.Create('Unable to locate host executable');
    SetString(full_path, PWideChar(@path[0]), count);
    Result := ExtractFileDir(full_path);
end;

function nc_compare_ordinal(a: PWideChar; a_count: LongInt;
    b: PWideChar; b_count: LongInt; ignore_case: LongInt): LongInt; stdcall;
    external 'kernel32.dll' name 'CompareStringOrdinal';

function nc_paths_equal(const a, b: UnicodeString): Boolean;
begin
    Result := nc_compare_ordinal(PWideChar(a), Length(a), PWideChar(b),
        Length(b), 1) = 2; // CSTR_EQUAL
end;

function nc_open_read_file(const path: UnicodeString): THandle;
begin
    Result := CreateFileW(PWideChar(path), GENERIC_READ, FILE_SHARE_READ,
        nil, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL or FILE_FLAG_SEQUENTIAL_SCAN, 0);
end;

function nc_load_runtime_library(const leaf: UnicodeString): HMODULE;
var
    path: UnicodeString;
begin
    if (leaf = '') or (ExtractFileName(leaf) <> leaf) or
        (Pos(':', leaf) > 0) then Exit(0);
    path := IncludeTrailingPathDelimiter(nc_runtime_directory) + leaf;
    Result := LoadLibraryExW(PWideChar(path), 0,
        c_load_library_search_dll_load_dir or c_load_library_search_system32);
end;

function nc_file_sha256_matches(const path, expected: UnicodeString): Boolean;
const
    hex_digits: UnicodeString = '0123456789abcdef';
var
    file_handle: THandle;
    algorithm, hash: TBCryptHandle;
    object_size, returned_size, bytes_read: ULONG;
    hash_object, buffer: TBytes;
    digest: array[0..31] of Byte;
    actual: UnicodeString;
    index: Integer;
begin
    Result := False;
    if Length(expected) <> 64 then Exit;
    algorithm := nil;
    hash := nil;
    file_handle := nc_open_read_file(path);
    if file_handle = INVALID_HANDLE_VALUE then Exit;
    try
        if BCryptOpenAlgorithmProvider(algorithm, 'SHA256', nil, 0) <> 0 then Exit;
        if BCryptGetProperty(algorithm, 'ObjectLength', PByte(@object_size),
            SizeOf(object_size), returned_size, 0) <> 0 then Exit;
        if (returned_size <> SizeOf(object_size)) or (object_size = 0) or
            (object_size > 1024 * 1024) then Exit;
        SetLength(hash_object, object_size);
        if BCryptCreateHash(algorithm, hash, @hash_object[0], object_size,
            nil, 0, 0) <> 0 then Exit;
        SetLength(buffer, c_sha256_block_size);
        repeat
            if not ReadFile(file_handle, buffer[0], Length(buffer), bytes_read,
                nil) then Exit;
            if bytes_read = 0 then Break;
            if BCryptHashData(hash, @buffer[0], bytes_read, 0) <> 0 then Exit;
        until False;
        if BCryptFinishHash(hash, @digest[0], SizeOf(digest), 0) <> 0 then Exit;
        SetLength(actual, 64);
        for index := Low(digest) to High(digest) do
        begin
            actual[index * 2 + 1] := hex_digits[(digest[index] shr 4) + 1];
            actual[index * 2 + 2] := hex_digits[(digest[index] and $0F) + 1];
        end;
        Result := SameText(UTF8Encode(actual), UTF8Encode(expected));
    finally
        if hash <> nil then BCryptDestroyHash(hash);
        if algorithm <> nil then BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file_handle);
    end;
end;

procedure nc_set_runtime_cpu_budget;
var
    memory: TNativeMemoryStatus;
    process_mask, system_mask, chosen, bit: PtrUInt;
    index, count: Integer;
    job: THandle;
    limits: TJobLimits;
begin
    FillChar(memory, SizeOf(memory), 0);
    memory.length := SizeOf(memory);
    if (not nc_memory_status(memory)) or
        (memory.available_phys < c_min_host_memory) then
        raise Exception.Create('Admission requires at least 8 GiB of available physical memory');
    if not nc_affinity_get(GetCurrentProcess, @process_mask, @system_mask) then
        raise Exception.Create('Unable to inspect process CPU affinity');
    chosen := 0;
    count := 0;
    for index := 0 to (SizeOf(PtrUInt) * 8) - 1 do
    begin
        bit := PtrUInt(1) shl index;
        if (process_mask and bit) = 0 then Continue;
        chosen := chosen or bit;
        Inc(count);
        if count = 2 then Break;
    end;
    if (count = 0) or not SetProcessAffinityMask(GetCurrentProcess, chosen) then
        raise Exception.Create('Unable to cap host CPU affinity');

    job := nc_job_create(nil, nil);
    if job = 0 then raise Exception.Create('Unable to create isolated host memory job');
    try
        FillChar(limits, SizeOf(limits), 0);
        limits.basic.flags := $00000100; // JOB_OBJECT_LIMIT_PROCESS_MEMORY
        limits.process_memory := PtrUInt(4) shl 30;
        if not nc_job_set_info(job, 9, @limits, SizeOf(limits)) or
            not nc_job_assign(job, GetCurrentProcess) then
            raise Exception.Create('Unable to enforce the 4 GiB host memory limit');
    finally
        // Windows retains a job while an assigned process is active.
        CloseHandle(job);
    end;
end;

end.