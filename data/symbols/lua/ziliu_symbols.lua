-- 字流：打拼音出特殊符号和表情，固定排在第五位及之后，前四位的词不动。
--
-- 来源有两个：
--   1. ziliu_symbols_data.txt 和 ziliu_symbols_emoji.txt 按拼音查（pai→π、genhao→√），最后一个
--      音节可以只打声母；
--   2. 方案自带的表情词表：前四个候选里有完全对上的词（至少两个字）才出，最多两个。
-- 必须是最后一个滤镜，这样数的就是用户看到的位置。候选不足四个时只能排在它们后面。

local M = {}

local kept_first = 4
local limit = { full = 8, partial = 2, words = 2 }
local emoji_config = { wanxiang = "wanxiang_emoji.json" }  -- 其他方案是 emoji.json

local function add(index, key, entry)
    local list = index[key]
    if not list then
        list = {}
        index[key] = list
    end
    list[#list + 1] = entry
end

local function load_table(name)
    local path = "/lua/" .. name
    local file = io.open(rime_api.get_user_data_dir() .. path, "r")
        or io.open(rime_api.get_shared_data_dir() .. path, "r")
    if not file then return end
    for line in file:lines() do
        local reading, word, symbols = line:match("^(%l[%l ]*)\t([^\t]+)\t(.+)$")
        if reading then
            local head, last = reading:match("^(.*) (%l+)$")
            if head then head = head:gsub(" ", "") end
            for symbol in symbols:gmatch("%S+") do
                local entry = { text = symbol, word = word }
                add(M.full, (reading:gsub(" ", "")), entry)
                if head then
                    add(M.partial, head .. last:sub(1, 1), entry)
                    if last:match("^[zcs]h") then add(M.partial, head .. last:sub(1, 2), entry) end
                end
            end
        end
    end
    file:close()
end

-- 返回词表里该词对应的表情；没有词表或没有这个词时返回空表。
local function emoji_for(word, env)
    if M.emoji == nil then
        local config = emoji_config[env.engine.schema.schema_id] or "emoji.json"
        local loaded, converter = pcall(function() return Opencc(config) end)
        M.emoji = loaded and converter or false
    end
    if not M.emoji then return {} end
    local converted, forms = pcall(function() return M.emoji:convert_word(word) end)
    return converted and type(forms) == "table" and forms or {}
end

-- 没有汉字，也不是英文或数字：方案自己排进前四位的 ²、＞ 之类。
local function is_symbol(text)
    local plain = true
    for _, code in utf8.codes(text) do
        -- 私用区的字符只有个别字体才有字形。
        if code >= 0xE000 and code <= 0xF8FF or code >= 0xF0000 then return false end
        if code >= 0x2E80 and code <= 0xD7FF or code >= 0xF900 and code <= 0xFAFF
            or code >= 0x20000 and code <= 0x3FFFF then
            return false
        end
        if code > 0x7F then plain = false end
    end
    return not plain or not text:match("%w")
end

function M.init(env)
    if M.full then return end
    M.full, M.partial = {}, {}
    load_table("ziliu_symbols_data.txt")
    load_table("ziliu_symbols_emoji.txt")
end

function M.func(input, env)
    local keys = env.engine.context.input
    if not keys:match("^[%l']+$") then
        for cand in input:iter() do yield(cand) end
        return
    end

    local next_candidate, state = input:iter()
    local function iterate() return next_candidate(state) end
    local ahead = {}
    while #ahead < kept_first do
        local cand = iterate()
        if not cand then break end
        ahead[#ahead + 1] = cand
    end
    if #ahead == 0 then return end

    local start = ahead[1].start
    local typed = keys:sub(start + 1):gsub("'", "")
    local found, seen = {}, {}
    local function take(text, word, count, maximum)
        if count >= maximum or seen[text] then return count end
        seen[text] = true
        found[#found + 1] = Candidate("symbol", start, #keys, text, word)
        return count + 1
    end
    local full, count = M.full[typed], 0
    for _, entry in ipairs(full or M.partial[typed] or {}) do
        count = take(entry.text, entry.word, count, full and limit.full or limit.partial)
    end
    count = 0
    for _, cand in ipairs(ahead) do
        local word = cand:get_genuine().text
        if cand._end == #keys and (utf8.len(word) or 0) >= 2 then
            for _, form in ipairs(emoji_for(word, env)) do
                if is_symbol(form) then count = take(form, word, count, limit.words) end
            end
        end
    end

    -- 前四位只留词：方案自己排在那里的符号挪到第五位之后，重复的去掉。
    local shown, moved = 0, {}
    local function ordinary(cand)
        if seen[cand.text] then return end
        if shown < kept_first and is_symbol(cand.text) then
            moved[#moved + 1] = cand
            return
        end
        yield(cand)
        shown = shown + 1
    end
    for _, cand in ipairs(ahead) do ordinary(cand) end
    while #found + #moved > 0 and shown < kept_first do
        local cand = iterate()
        if not cand then break end
        ordinary(cand)
    end
    for _, cand in ipairs(found) do yield(cand) end
    for _, cand in ipairs(moved) do yield(cand) end
    for cand in iterate do ordinary(cand) end
end

return M
