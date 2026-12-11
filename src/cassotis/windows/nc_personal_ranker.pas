unit nc_personal_ranker;

{ Ziliu: personal adjustment for the short-word choice ranker.

  The stock LightGBM trees (nc_short_context_gbdt, nc_short_with_context_gbdt)
  are unchanged. A small boosted ensemble trained on this user's own choices
  is added to the stock score of every short-word candidate. The file format
  and every validation rule match ziliu::core::ranker::Parse
  (src/core/src/personal_ranker.cpp); any violation leaves no model loaded.

  The same call optionally captures the features of each scored group so the
  Broker can log them (ordinary host only). Nothing here touches the disk
  except the one read of the model file at start-up. }

{$codepage utf8}
{$mode delphiunicode}
{$H+}

interface

const
    c_personal_detail_count = 36;
    c_personal_feature_count = c_personal_detail_count + 1;  // Keep '37' in the loader.

{ Loads a model; False (and no model) on any error. }
function nc_personal_ranker_load(const path: string): Boolean;
function nc_personal_ranker_tree_count: Integer;
{ Adjustment for one candidate; 0 without a model. Captures when enabled. }
function nc_personal_short_adjust(const detail: array of Double;
    const with_context: Boolean; const text: string; const base_score: Double): Double;
procedure nc_personal_capture_enable(const enabled: Boolean);
{ Clears the captured groups; the host calls it before requests that change
  the input (text, backspace, reset), not before paging. }
procedure nc_personal_capture_begin_request;
{ Groups of the latest request that scored any: "G<TAB>0|1" then rows
  "R<TAB>text<TAB>36 features<TAB>stock score", LF separated. }
function nc_personal_capture_text: string;
{ Splits on one separator character, keeping empty fields. }
function nc_split_text(const text: string; const separator: Char): TArray<string>;
{ Whole file as UTF-8 text; False on any read error or when over the limit. }
function nc_read_utf8_file(const path: string; const limit: Int64; out text: string): Boolean;

implementation

uses SysUtils, Classes, Math;

const
    c_magic = 'ziliu-personal-ranker v1';
    c_max_trees = 256;
    c_max_nodes = 255;
    c_max_leaf = 4.0;
    c_max_adjust = 3.0;
    c_max_file_bytes = 1024 * 1024;
    c_max_capture_groups = 32;

type
    TPersonalNode = record
        leaf: Boolean;
        feature: Integer;
        threshold: Double;
        left, right: Integer;
        value: Double;
    end;

var
    g_nodes: array of TPersonalNode;   // All trees, concatenated.
    g_roots: array of Integer;          // First node of each tree.
    g_capture: Boolean = False;
    g_lines: array of string;
    g_line_count: Integer = 0;
    g_groups: Integer = 0;
    g_format: TFormatSettings;

function nc_split_text(const text: string; const separator: Char): TArray<string>;
var
    start, idx, count: Integer;
begin
    Result := nil;
    count := 0;
    start := 1;
    for idx := 1 to Length(text) + 1 do
        if (idx > Length(text)) or (text[idx] = separator) then
        begin
            SetLength(Result, count + 1);
            Result[count] := Copy(text, start, idx - start);
            Inc(count);
            start := idx + 1;
        end;
end;

function nc_read_utf8_file(const path: string; const limit: Int64; out text: string): Boolean;
var
    stream: TFileStream;
    raw: RawByteString;
begin
    Result := False;
    text := '';
    try
        stream := TFileStream.Create(UTF8Encode(path), fmOpenRead or fmShareDenyWrite);
        try
            if (stream.Size < 0) or (stream.Size > limit) then Exit;
            SetLength(raw, stream.Size);
            if stream.Size > 0 then
                stream.ReadBuffer(raw[1], stream.Size);
        finally
            stream.Free;
        end;
    except
        Exit;
    end;
    SetCodePage(raw, CP_UTF8, False);
    text := UTF8Decode(raw);
    Result := True;
end;

procedure add_line(const line: string);
begin
    if g_line_count = Length(g_lines) then
        SetLength(g_lines, Max(64, 2 * g_line_count));
    g_lines[g_line_count] := line;
    Inc(g_line_count);
end;

function only_digits(const value: string): Boolean;
var ch: Char;
begin
    Result := value <> '';
    for ch in value do
        if not CharInSet(ch, ['0'..'9']) then Exit(False);
end;

function parse_count(const value: string; const limit: Integer; out count: Integer): Boolean;
begin
    Result := only_digits(value) and (Length(value) <= 6) and
        TryStrToInt(UTF8Encode(value), count) and (count >= 0) and (count <= limit);
end;

function parse_real(const value: string; out number: Double): Boolean;
var ch: Char;
begin
    Result := False;
    if value = '' then Exit;
    for ch in value do
        if not CharInSet(ch, ['0'..'9', '+', '-', '.', 'e', 'E']) then Exit;
    Result := TryStrToFloat(UTF8Encode(value), number, g_format) and not IsNan(number) and
        not IsInfinite(number);
end;

function split_words(const line: string; out words: TArray<string>): Boolean;
var word: string;
begin
    words := nc_split_text(line, ' ');
    Result := Length(words) > 0;
    for word in words do
        if word = '' then Exit(False);
end;

function nc_personal_ranker_load(const path: string): Boolean;
var
    text: string;
    lines, words: TArray<string>;
    at, tree, node, tree_count, node_count, base: Integer;
    nodes: array of TPersonalNode;
    roots: array of Integer;
    item: TPersonalNode;
    idx: Integer;

    function next_words: Boolean;
    begin
        Result := (at < Length(lines)) and split_words(lines[at], words);
        Inc(at);
    end;

begin
    Result := False;
    SetLength(g_nodes, 0);
    SetLength(g_roots, 0);
    if not nc_read_utf8_file(path, c_max_file_bytes, text) or (text = '') then Exit;
    for idx := 1 to Length(text) do
        if (Ord(text[idx]) > 127) or ((Ord(text[idx]) < 32) and (text[idx] <> #10)) then
            Exit;  // ASCII and LF only.
    if text[Length(text)] <> #10 then Exit;
    lines := nc_split_text(Copy(text, 1, Length(text) - 1), #10);
    at := 0;
    if (Length(lines) < 4) or (lines[0] <> c_magic) then Exit;
    at := 1;
    if not next_words or (Length(words) <> 2) or (words[0] <> 'features') or
        (words[1] <> '37') then Exit;
    if not next_words or (Length(words) <> 2) or (words[0] <> 'trees') or
        not parse_count(words[1], c_max_trees, tree_count) then Exit;
    SetLength(roots, tree_count);
    nodes := nil;
    for tree := 0 to tree_count - 1 do
    begin
        if not next_words or (Length(words) <> 2) or (words[0] <> 'tree') or
            not parse_count(words[1], c_max_nodes, node_count) or (node_count = 0) then Exit;
        base := Length(nodes);
        roots[tree] := base;
        for node := 0 to node_count - 1 do
        begin
            if not next_words then Exit;
            item := Default(TPersonalNode);
            if (words[0] = 'l') and (Length(words) = 2) then
            begin
                item.leaf := True;
                if not parse_real(words[1], item.value) or (Abs(item.value) > c_max_leaf) then Exit;
            end
            else if (words[0] = 's') and (Length(words) = 5) then
            begin
                item.leaf := False;
                if not parse_count(words[1], c_personal_feature_count - 1, item.feature) or
                    not parse_real(words[2], item.threshold) or
                    not parse_count(words[3], c_max_nodes, item.left) or
                    not parse_count(words[4], c_max_nodes, item.right) or
                    (item.left <= node) or (item.right <= node) or
                    (item.left >= node_count) or (item.right >= node_count) then Exit;
                Inc(item.left, base);
                Inc(item.right, base);
            end
            else
                Exit;
            nodes := nodes + [item];
        end;
    end;
    if (at + 1 <> Length(lines)) or (lines[at] <> 'end') then Exit;
    g_nodes := nodes;
    g_roots := roots;
    Result := True;
end;

function nc_personal_ranker_tree_count: Integer;
begin
    Result := Length(g_roots);
end;

procedure capture(const features: array of Double; const with_context: Boolean;
    const text: string; const base_score: Double);
var
    line: string;
    idx: Integer;
begin
    // detail[6] is the candidate's index in its group: 0 opens a group.
    if features[6] = 0 then
    begin
        if g_groups >= c_max_capture_groups then Exit;
        Inc(g_groups);
        if with_context then add_line('G' + #9 + '1') else add_line('G' + #9 + '0');
    end;
    if g_groups = 0 then Exit;
    line := 'R' + #9;
    for idx := 1 to Length(text) do
        if (text[idx] = #9) or (text[idx] = #10) or (text[idx] = #13) then
            line := line + ' '
        else
            line := line + text[idx];
    for idx := 0 to c_personal_detail_count - 1 do
        line := line + #9 + UTF8Decode(FloatToStr(features[idx], g_format));
    add_line(line + #9 + UTF8Decode(FloatToStr(base_score, g_format)));
end;

function nc_personal_short_adjust(const detail: array of Double;
    const with_context: Boolean; const text: string; const base_score: Double): Double;
var
    x: array[0..c_personal_feature_count - 1] of Double;
    idx, tree, at: Integer;
begin
    Result := 0.0;
    if Length(detail) <> c_personal_detail_count then Exit;
    for idx := 0 to c_personal_detail_count - 1 do
        x[idx] := detail[idx];
    x[c_personal_detail_count] := Ord(with_context);
    if g_capture then
        capture(detail, with_context, text, base_score);
    for tree := 0 to High(g_roots) do
    begin
        at := g_roots[tree];
        while not g_nodes[at].leaf do
            if x[g_nodes[at].feature] <= g_nodes[at].threshold then
                at := g_nodes[at].left
            else
                at := g_nodes[at].right;
        Result := Result + g_nodes[at].value;
    end;
    Result := EnsureRange(Result, -c_max_adjust, c_max_adjust);
end;

procedure nc_personal_capture_enable(const enabled: Boolean);
begin
    g_capture := enabled;
end;

procedure nc_personal_capture_begin_request;
begin
    g_line_count := 0;
    g_groups := 0;
end;

function nc_personal_capture_text: string;
var idx: Integer;
begin
    Result := '';
    for idx := 0 to g_line_count - 1 do
        Result := Result + g_lines[idx] + #10;
end;

initialization
    g_format := DefaultFormatSettings;
    g_format.DecimalSeparator := '.';
    g_format.ThousandSeparator := #0;

end.
