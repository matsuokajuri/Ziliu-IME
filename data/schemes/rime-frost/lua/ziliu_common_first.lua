-- 字流：几个常用单字的全拼，首选固定为最常用的字，选过一次“歌”“离”不会再把“个”“里”挤下去。
--
-- 只管整串输入正好是下面这些拼音的时候；只把一个字提到第一位，其余候选的顺序不动（照常学习）。
-- ge、shi 另看光标前最多四个字（ziliu_left_context，不落盘）：表里能对上的最长结尾说该用
-- “歌”“时”时才换。表由 scripts/build-lelai-table.py 生成。其余几个字用同样的表回放日志，
-- 没有变好，所以不看前文；ta、nage 两种办法都没有变好，没有列入（docs/RIME-SCHEMES.md）。

local M = {}

local default = { zai = "在", ba = "把", you = "有", li = "里", ge = "个", shi = "是" }

local function load_table()
    local name = "/lua/ziliu_common_first_data.txt"
    local file = io.open(rime_api.get_user_data_dir() .. name, "r")
        or io.open(rime_api.get_shared_data_dir() .. name, "r")
    local answers = {}
    if not file then return answers end
    for line in file:lines() do
        local keys, label, texts = line:match("^(%l+)\t([^\t]+)\t(.*)$")
        if keys then
            answers[keys] = answers[keys] or {}
            for text in texts:gmatch("%S+") do answers[keys][text] = label end
        end
    end
    file:close()
    return answers
end

local function simplified(text)
    if text == "" then return text end
    if M.converter == nil then
        local loaded, converter = pcall(function() return Opencc("tw2s.json") end)
        M.converter = loaded and converter or false
    end
    if not M.converter then return text end
    local converted, result = pcall(function() return M.converter:convert(text) end)
    return converted and result or text
end

local function first_choice(keys, context)
    local answers = M.answers[keys]
    if answers then
        local characters = {}
        for _, code in utf8.codes(simplified(context)) do
            characters[#characters + 1] = utf8.char(code)
        end
        local count = #characters
        for start = math.max(1, count - 3), count do
            local answer = answers[table.concat(characters, "", start, count)]
            if answer then return answer end
        end
    end
    return default[keys]
end

function M.init(env)
    M.answers = M.answers or load_table()
end

function M.func(input, env)
    local context = env.engine.context
    local keys = context.input
    if not default[keys] then
        for cand in input:iter() do yield(cand) end
        return
    end
    local wanted = first_choice(keys, context:get_property("ziliu_left_context") or "")
    local before = {}
    local iterate, state, control = input:iter()
    while #before < 200 do
        control = iterate(state, control)
        if control == nil then break end
        if control.text == wanted then
            yield(control)
            break
        end
        before[#before + 1] = control
    end
    for _, cand in ipairs(before) do yield(cand) end
    if control ~= nil then
        for cand in iterate, state, control do yield(cand) end
    end
end

return M
