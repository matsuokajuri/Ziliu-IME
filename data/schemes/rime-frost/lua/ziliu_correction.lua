-- 字流：限制 librime 按键纠错（translator/enable_correction）放出的候选。
--
-- librime 会把每个字母都换成左右邻键再查词，一次输入最多放 4 个，连读得通的拼音也放，
-- 于是“nihao”会冒出“不好”。这里用候选的拼音（spelling_hints 写进注释）与实际按键
-- 比对，认出纠错候选：
--   * 这串字母读得通（全拼、夹首字母、末尾没打完都算）：一个都不放，候选与不开纠错时一致。
--   * 读不通，多半是按错了：只放换了一个键的候选，最多 limit 个。
-- 必须排在改写注释的滤镜之前。

local M = {}

local syllables = {}
for s in ([[
a ai an ang ao ba bai ban bang bao bei ben beng bi bian biao bie bin bing bo bu
ca cai can cang cao ce cen ceng cha chai chan chang chao che chen cheng chi chong chou chu
chua chuai chuan chuang chui chun chuo ci cong cou cu cuan cui cun cuo
da dai dan dang dao de dei den deng di dian diao die ding diu dong dou du duan dui dun duo
e ei en eng er fa fan fang fei fen feng fo fou fu
ga gai gan gang gao ge gei gen geng gong gou gu gua guai guan guang gui gun guo
ha hai han hang hao he hei hen heng hong hou hu hua huai huan huang hui hun huo
ji jia jian jiang jiao jie jin jing jiong jiu ju juan jue jun
ka kai kan kang kao ke kei ken keng kong kou ku kua kuai kuan kuang kui kun kuo
la lai lan lang lao le lei leng li lia lian liang liao lie lin ling liu long lou lu luan lue
lun luo lv lve ma mai man mang mao me mei men meng mi mian miao mie min ming miu mo mou mu
na nai nan nang nao ne nei nen neng ni nian niang niao nie nin ning niu nong nou nu nuan nue
nuo nv nve o ou pa pai pan pang pao pei pen peng pi pian piao pie pin ping po pou pu
qi qia qian qiang qiao qie qin qing qiong qiu qu quan que qun
ran rang rao re ren reng ri rong rou ru rua ruan rui run ruo
sa sai san sang sao se sen seng sha shai shan shang shao she shei shen sheng shi shou shu
shua shuai shuan shuang shui shun shuo si song sou su suan sui sun suo
ta tai tan tang tao te teng ti tian tiao tie ting tong tou tu tuan tui tun tuo
wa wai wan wang wei wen weng wo wu xi xia xian xiang xiao xie xin xing xiong xiu xu xuan xue xun
ya yan yang yao ye yi yin ying yo yong you yu yuan yue yun
za zai zan zang zao ze zei zen zeng zha zhai zhan zhang zhao zhe zhei zhen zheng zhi zhong zhou
zhu zhua zhuai zhuan zhuang zhui zhun zhuo zi zong zou zu zuan zui zun zuo
]]):gmatch("%a+") do
    syllables[s] = true
end
-- 方案本来就认的打反写法（huan→haun、zhi→hzi/zih）也算读得通。
local swapped = {}
for s in pairs(syllables) do
    for n = 2, #s - 1 do
        swapped[s:sub(1, n - 1) .. s:sub(n + 1, n + 1) .. s:sub(n, n) .. s:sub(n + 2)] = true
    end
    if s:match("^[zcs]h") then
        swapped["h" .. s:sub(1, 1) .. s:sub(3)] = true
        swapped[s:sub(1, 1) .. s:sub(3) .. "h"] = true
    end
end
local prefixes = {}
for s in pairs(syllables) do
    for n = 1, #s do prefixes[s:sub(1, n)] = true end
end

local function readable(keys)
    local length = #keys
    local reached = { [1] = true }
    for from = 1, length do
        if reached[from] then
            for to = from, math.min(from + 5, length) do
                local part = keys:sub(from, to)
                if syllables[part] or swapped[part] or (to == length and prefixes[part])
                    or part:match("^[bpmfdtnlgkhjqxrzcsyw]$") or part:match("^[zcs]h$") then
                    reached[to + 1] = true
                end
            end
        end
    end
    return reached[length + 1] == true
end

local function sorted(letters)
    local list = {}
    for c in letters:gmatch("%a") do list[#list + 1] = c end
    table.sort(list)
    return table.concat(list)
end

-- 方案的拼写规则允许的写法：首字母、打反、以及省掉部分韵母（ong→on/o、ou→o、eng→en、ang→ng）。
local shortened = { { "ng$", "n" }, { "ong$", "o" }, { "ou$", "o" }, { "[aeio]ng$", "ng" } }
local function spells(typed, reading)
    if typed == reading or typed == reading:sub(1, 1) then return true end
    if #typed == 2 and typed:match("^[zcs]h$") and reading:sub(1, 2) == typed then return true end
    local letters = sorted(typed)
    -- 打反不会动声母；e 与 r、u 与 i 互为邻键，re→er、dui→diu 是换了两个键，不是打反。
    local same_letters = letters == sorted(reading)
        and (typed:sub(1, 1) == reading:sub(1, 1) or reading:match("^[zcs]h") ~= nil)
        and not (typed == "dui" and reading == "diu")
    if same_letters then return true end
    for _, rule in ipairs(shortened) do
        local short, changed = reading:gsub(rule[1], rule[2])
        if changed > 0 and letters == sorted(short) then return true end
    end
    return false
end

-- 敲出的字母里，有几个不属于这个读音。
local function replaced_keys(typed, reading)
    typed, reading = typed:gsub("v", "u"), reading:gsub("v", "u")
    if spells(typed, reading) then return 0 end
    local left = {}
    for c in reading:gmatch("%a") do left[c] = (left[c] or 0) + 1 end
    local extra = 0
    for c in typed:gmatch("%a") do
        if (left[c] or 0) > 0 then left[c] = left[c] - 1 else extra = extra + 1 end
    end
    return math.max(extra, 1)
end

local function corrections_in(cand)
    local reading = cand.comment:match("^［(.-)］$")
    if not reading or reading == "" then return 0 end
    local next_reading = reading:gmatch("%a+")
    local count = 0
    for typed in cand.preedit:gmatch("%a+") do
        local expected = next_reading()
        if not expected then return 0 end
        count = count + replaced_keys(typed, expected)
    end
    return count
end

function M.init(env)
    env.limit = env.engine.schema.config:get_int("ziliu_correction/limit") or 2
end

function M.func(input, env)
    local keys = env.engine.context.input
    if not keys:match("^%l+$") then
        for cand in input:iter() do yield(cand) end
        return
    end

    if not readable(keys) then
        local shown = 0
        for cand in input:iter() do
            local count = corrections_in(cand)
            if count == 1 then shown = shown + 1 end
            if count == 0 or (count == 1 and shown <= env.limit) then yield(cand) end
        end
        return
    end

    -- 开纠错后 librime 还有两处会变，都还原：
    -- 排第一的词是纠错词时，它当作没有可靠的词，另拼几个整句放到最前；
    -- 后半截只有纠错才读得通的短词，它也会列出来。
    local function keep(cand)
        if corrections_in(cand) > 0 then return false end
        local rest = keys:sub(cand._end + 1)
        return rest == "" or readable(rest)
    end
    -- librime 只拼 3 个整句，可能全是纠错句；那就留下第一句，免得长句只剩半截。
    local function yield_sentences(sentences)
        local shown = false
        for _, sentence in ipairs(sentences) do
            if keep(sentence) then
                yield(sentence)
                shown = true
            end
        end
        if not shown and sentences[1] then yield(sentences[1]) end
    end

    local sentences, after_correction = {}, false
    for cand in input:iter() do
        if not sentences then
            if keep(cand) then yield(cand) end
        elseif cand.type == "sentence" then
            sentences[#sentences + 1] = cand
        elseif corrections_in(cand) > 0 then
            after_correction = true
        else
            local whole = cand._end == #keys
                and (cand.type == "phrase" or cand.type == "user_phrase")
            if not (after_correction and whole) then yield_sentences(sentences) end
            sentences = nil
            if keep(cand) then yield(cand) end
        end
    end
    if sentences then yield_sentences(sentences) end
end

return M
