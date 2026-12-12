{ Ziliu additions to TncEngine, included into nc_engine_intf.pas by
  Apply-Overlay.ps1 (docs/CASSOTIS.md). They only use upstream lookups and the
  shared character language model; no word, weight or rule table of their own. }

const
    c_ziliu_tail_choices = 3;       // Full readings offered for a cut last syllable.
    c_ziliu_tail_characters = 48;   // Characters the model is asked about.
    c_ziliu_remembered_heads = 16;

function ziliu_is_initial(const value: Char): Boolean;
begin
    Result := CharInSet(value, ['b', 'p', 'm', 'f', 'd', 't', 'n', 'l', 'g', 'k', 'h',
        'j', 'q', 'x', 'r', 'z', 'c', 's', 'y', 'w']);
end;

function TncEngine.ziliu_ranking_context: string;
begin
    if m_segment_left_context <> '' then
        Result := m_segment_left_context
    else if m_external_left_context <> '' then
        Result := m_external_left_context
    else
        Result := m_left_context;
end;

{ One transposed pair at the end of "...bain" (bian), which upstream takes for
  "bai" and the initial of a next syllable still being typed. Corrected only
  when the corrected tail ends in a dictionary word of two to four syllables. }
function TncEngine.ziliu_swap_trailing_ian(const value: string): string;
var
    swapped, suffix: string;
    syllables: TncPinyinParseResult;
    words: TncCandidateList;
    count, idx: Integer;
begin
    Result := '';
    if (m_dictionary = nil) or (Length(value) < 6) or
        (Copy(value, Length(value) - 2, 3) <> 'ain') or
        not CharInSet(value[Length(value) - 3],
        ['b', 'p', 'm', 'd', 't', 'n', 'l', 'j', 'q', 'x']) then
        Exit;
    swapped := Copy(value, 1, Length(value) - 3) + 'ian';
    if not is_full_pinyin_key(swapped) then Exit;
    syllables := get_effective_compact_pinyin_syllables(swapped);
    for count := Min(4, Length(syllables)) downto 2 do
    begin
        suffix := '';
        for idx := Length(syllables) - count to High(syllables) do
            suffix := suffix + syllables[idx].text;
        if m_dictionary.lookup_exact_full_pinyin(suffix, words) then
            for idx := 0 to High(words) do
                if (Trim(words[idx].comment) = '') and
                    (get_candidate_text_unit_count(Trim(words[idx].text)) = count) then
                    Exit(swapped);
    end;
end;

{ Whole syllables and one last syllable typed as its initial ("jintiant"):
  upstream finds these only when all of it is one dictionary word. Otherwise
  keep the reading already settled for the whole syllables and let the shared
  model choose the character that follows. The partial choices stay behind. }
function TncEngine.ziliu_apply_trailing_initial(var candidates: TncCandidateList;
    var source_indices: TArray<Integer>; const page_size: Integer): Boolean;
var
    key, prefix, tail, head, context, before, last: string;
    syllables: TncPinyinParseResult;
    words, characters: TncCandidateList;
    readings: TncOneKeyCompletionList;
    following: TArray<string>;
    texts, asked: TArray<string>;
    weights: TArray<Integer>;
    next_texts: TArray<Integer>;
    logp, query_logp: TArray<Single>;
    scores: TArray<Double>;
    query_model: IncCharLmQuery;
    idx, best, picked, last_length: Integer;
    value: TncCandidate;
    chosen: array[0..c_ziliu_tail_choices - 1] of string;

    procedure add_character(const text: string; const weight: Integer);
    var
        at: Integer;
    begin
        if (text = '') or (get_candidate_text_unit_count(text) <> 1) or
            (Length(texts) >= c_ziliu_tail_characters) then Exit;
        for at := 0 to High(texts) do
            if texts[at] = text then Exit;
        // The lists are by first letter or by what follows: check the reading.
        if not m_dictionary.lookup_words_starting_with(text, 1, 1, 1, readings) or
            (Length(readings) = 0) or
            (Copy(readings[0].full_pinyin, 1, Length(tail)) <> tail) then Exit;
        texts := texts + [text];
        weights := weights + [weight];
    end;

    procedure remember(const settled: string);
    var
        at: Integer;
    begin
        for at := 0 to High(m_ziliu_heads) do
            if m_ziliu_heads[at].key = context + #1 + key then
            begin
                m_ziliu_heads[at].text := settled;
                Exit;
            end;
        if Length(m_ziliu_heads) >= c_ziliu_remembered_heads then
            Delete(m_ziliu_heads, 0, 1);
        SetLength(m_ziliu_heads, Length(m_ziliu_heads) + 1);
        m_ziliu_heads[High(m_ziliu_heads)].key := context + #1 + key;
        m_ziliu_heads[High(m_ziliu_heads)].text := settled;
    end;

begin
    Result := False;
    if (m_dictionary = nil) or (m_char_lm = nil) or (not m_char_lm_short_enabled) or
        (m_page_index <> 0) or m_candidate_navigation_started or (Length(candidates) = 0) or
        (Length(candidates) <> Length(source_indices)) or
        (Pos('''', m_composition_text) > 0) or is_shuangpin_input or
        is_fuzzy_pinyin_active then
        Exit;
    key := normalize_pinyin_text(m_composition_text);
    context := ziliu_ranking_context;
    if is_full_pinyin_key(key) then
    begin
        head := Trim(candidates[0].text);
        syllables := get_effective_compact_pinyin_syllables(key);
        if (Length(syllables) >= 2) and (Trim(candidates[0].comment) = '') and
            (get_candidate_text_unit_count(head) = Length(syllables)) then
            remember(head);
        Exit;
    end;
    // A repaired typing error has its own reading of these keys.
    if (m_last_lookup_normalized_from <> '') or (Length(key) < 4) then Exit;
    tail := Copy(key, Length(key), 1);
    if (tail = 'h') and CharInSet(key[Length(key) - 1], ['z', 'c', 's']) then
        tail := Copy(key, Length(key) - 1, 2)
    else if not ziliu_is_initial(tail[1]) then
        Exit;
    prefix := Copy(key, 1, Length(key) - Length(tail));
    if not is_full_pinyin_key(prefix) then Exit;
    syllables := get_effective_compact_pinyin_syllables(prefix);
    if Length(syllables) < 2 then Exit;
    if m_dictionary.lookup_mixed_abbreviation_words(key, words) and (Length(words) > 0) then
        Exit;

    head := '';
    for idx := High(m_ziliu_heads) downto 0 do
        if m_ziliu_heads[idx].key = context + #1 + prefix then
        begin
            head := m_ziliu_heads[idx].text;
            Break;
        end;
    if (head = '') and (normalize_pinyin_text(Trim(candidates[0].comment)) = tail) then
        head := Trim(candidates[0].text);
    if get_candidate_text_unit_count(head) <> Length(syllables) then Exit;
    // While an initial is pending, upstream pins the settled reading, or the
    // start of it, to the first place. Give way to the user's own word there.
    if m_has_forced_visible_top_candidate and (candidates[0].source = cs_user) and
        (Trim(candidates[0].text) <> head) then Exit;

    // What usually follows these two characters, then the initial's own list.
    if (Length(head) >= 2) and m_dictionary.lookup_next_characters(
        Copy(head, Length(head) - 1, 2), 32, following) then
        for idx := 0 to High(following) do
            add_character(following[idx], 0);
    if m_dictionary.lookup(Copy(tail, 1, 1), characters) then
        for idx := 0 to Min(High(characters), 95) do
            if Trim(characters[idx].comment) = '' then
                add_character(Trim(characters[idx].text), characters[idx].dict_weight);
    if (Length(texts) = 0) or not Supports(m_char_lm, IncCharLmQuery, query_model) then Exit;

    last_length := 1;
    if (Length(head) >= 2) and (Ord(head[Length(head)]) >= $DC00) and
        (Ord(head[Length(head)]) <= $DFFF) then
        last_length := 2;
    before := context + Copy(head, 1, Length(head) - last_length);
    last := Copy(head, Length(head) - last_length + 1, last_length);
    SetLength(next_texts, 1);
    next_texts[0] := 0;
    asked := Copy(texts);
    if (query_model.score_texts_query(before, [last], 1, 128, next_texts, asked, Length(asked),
        logp, query_logp) < 1) or (Length(query_logp) <> Length(texts)) then
        Exit;
    SetLength(scores, Length(texts));
    for idx := 0 to High(texts) do
        scores[idx] := query_logp[idx];
    picked := 0;
    while picked < Min(c_ziliu_tail_choices, Length(texts)) do
    begin
        best := 0;
        for idx := 1 to High(scores) do
            if scores[idx] > scores[best] then best := idx;
        if scores[best] <= c_char_lm_no_logp / 2 then Break;
        chosen[picked] := head + texts[best];
        scores[best] := c_char_lm_no_logp * 2;
        Inc(picked);
    end;
    // The best full reading leads, the settled words alone stay second.
    for idx := 0 to picked - 1 do
    begin
        value := Default(TncCandidate);
        value.text := chosen[idx];
        value.source := cs_rule;
        promote_char_lm_candidate(candidates, source_indices, value, -1, page_size, 0,
            IfThen(idx = 0, 0, idx + 1));
    end;
    Result := picked > 0;
end;

{ "bain" alone is an abbreviation of real words (bai n), so those keep the
  first place; the syllable it was probably meant to be follows. }
function TncEngine.ziliu_offer_swapped_syllable(var candidates: TncCandidateList;
    var source_indices: TArray<Integer>; const page_size: Integer): Boolean;
var
    key: string;
    characters: TncCandidateList;
    idx: Integer;
begin
    Result := False;
    key := normalize_pinyin_text(m_composition_text);
    if (m_dictionary = nil) or (m_page_index <> 0) or m_candidate_navigation_started or
        (Length(candidates) = 0) or (Length(candidates) <> Length(source_indices)) or
        is_shuangpin_input or (Length(key) <> 4) or (Copy(key, 2, 3) <> 'ain') or
        not CharInSet(key[1], ['b', 'p', 'm', 'd', 't', 'n', 'l', 'j', 'q', 'x']) or
        not m_dictionary.lookup(key[1] + 'ian', characters) then
        Exit;
    for idx := Min(1, High(characters)) downto 0 do
        if Trim(characters[idx].comment) = '' then
        begin
            promote_char_lm_candidate(candidates, source_indices, characters[idx], -1,
                page_size, 0, 1);
            Result := True;
        end;
end;

