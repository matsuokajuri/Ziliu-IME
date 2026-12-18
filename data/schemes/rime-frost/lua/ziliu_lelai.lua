-- 字流：只敲一个 l 时，前两位固定是“了”和“来”，学习记录不能把别的字顶上来。
--
-- 谁在第一位看光标前最多四个字（字流写进会话属性 ziliu_left_context，不落盘）：在表里找
-- 能对上的最长结尾，“通过”→了，“你过”→来；句读之后不会是“了”，先出“来”；拿不准一律
-- “了”在前。判断错了，要的字也总在第二位。
-- 表由 scripts/build-lelai-table.py 生成，是简体的；前文先转成简体再查，“你過”也能对上。

local M = {}

local after_pause = { ["，"] = true, ["。"] = true, ["！"] = true, ["？"] = true, ["；"] = true,
                      ["："] = true, ["\n"] = true, ["\r"] = true }

local function load_table()
    local name = "/lua/ziliu_lelai_data.txt"
    local file = io.open(rime_api.get_user_data_dir() .. name, "r")
        or io.open(rime_api.get_shared_data_dir() .. name, "r")
    local answers = {}
    if not file then return answers end
    for line in file:lines() do
        local label, texts = line:match("^([^#\t]+)\t(.*)$")
        if label then
            for text in texts:gmatch("%S+") do answers[text] = label end
        end
    end
    file:close()
    return answers
end

local function simplified(text)
    if M.converter == nil then
        local loaded, converter = pcall(function() return Opencc("tw2s.json") end)
        M.converter = loaded and converter or false
    end
    if not M.converter then return text end
    local converted, result = pcall(function() return M.converter:convert(text) end)
    return converted and result or text
end

local function first_choice(answers, context)
    local characters = {}
    for _, code in utf8.codes(context) do characters[#characters + 1] = utf8.char(code) end
    local count = #characters
    if count == 0 then return "了" end
    if after_pause[characters[count]] then return "来" end
    for start = math.max(1, count - 3), count do
        local answer = answers[table.concat(characters, "", start, count)]
        if answer then return answer end
    end
    return "了"
end

function M.init(env)
    M.answers = M.answers or load_table()
end

function M.func(input, env)
    local context = env.engine.context
    if context.input ~= "l" then
        for cand in input:iter() do yield(cand) end
        return
    end
    local found, others = {}, {}
    local iterate, state, control = input:iter()
    while not (found["了"] and found["来"]) and #others < 200 do
        control = iterate(state, control)
        if control == nil then break end
        if (control.text == "了" or control.text == "来") and not found[control.text] then
            found[control.text] = control
        else
            others[#others + 1] = control
        end
    end
    local first = first_choice(M.answers, simplified(context:get_property("ziliu_left_context") or ""))
    for _, text in ipairs({ first, first == "了" and "来" or "了" }) do
        if found[text] then yield(found[text]) end
    end
    for _, cand in ipairs(others) do yield(cand) end
    if control ~= nil then
        for cand in iterate, state, control do yield(cand) end
    end
end

return M
