# 选词日志、统计与评测

目的：为日后每月根据真实使用改进排序打基础——先产出用户词库补丁，以后可能重训言泉末端的
梯度提升树。本轮只做记录、脱敏统计和固定评测，不改排序，不改言泉上游代码，不切换默认内核。

## 1. 选词日志（只在本机）

- **记录点**：Broker 的 `SessionHost`（`src/core/src/session_host.cpp`）。TIP 不写日志、不碰磁盘。
- **何时记录**：普通会话里每次选词（空格、数字键、部分选词）记一条 `S` 事件；有未上屏拼音时
  被重置（Esc，或回车上屏原始字母——Broker 无法区分）记一条 `C` 事件。
- **字段**（`ziliu::core::usage::Event`）：时间、引擎、进程随机 run、会话号、组合序号、键入的
  拼音（含 `'`、反映退格）、引擎预编辑串、页码、页内序号、每页条数、所选候选、上屏文字、
  是否部分选词、本次组合内退格次数、**前文长度**（只存长度，从不存文字）、从首键到选词的毫秒数、
  繁体开关、当前页候选（最多 9 个）。
- **不记录**：
  - 受限会话：声明 `IS_PRIVATE` 的输入框、设置“高级 > 隐私程序”里列出的程序——`SessionHost`
    对 `restricted` 会话完全不追踪；
  - 密码/PIN 输入框和 TSF 禁用的上下文——它们根本不经过输入法，按键不会到 Broker；
  - 输入框前文的内容。
- **开关**：`settings.ini` 的 `usage_log=true|false`（默认开），设置程序“高级 > 隐私 > 选词日志”。
  关闭后已入队的事件也会丢弃；已有文件不自动删除，可手动删除整个目录。
- **存放**：`%LocalAppData%\Ziliu\UsageLog\selection-YYYY-MM.zlog`（测试可用
  `ZILIU_USAGE_LOG_DIR` 改位置）。目录为受保护 DACL，只允许当前用户和 SYSTEM；每行一条事件，
  先编码为单行文本，再用 DPAPI（`CryptProtectData`，当前用户、固定附加熵）加密后 Base64。
  文件被复制到别的账户或机器上无法解密。超过 6 个月的月份文件由写入线程删除。
- **性能**：请求线程只把事件放进有界队列（4096 条，满则丢弃）；后台线程以条件变量等待、不轮询，
  按批读取设置、加密并追加。

“删除重打”的判定：Broker 看不到组合之外的退格，因此在统计阶段推断——同一会话里，上一次组合
整体选了词 A，60 秒内下一次组合拼音相同而选了不同的词 B，计为一次纠正（B 记入 `corrections`）。
组合内的退格另计 `backspaces`。

## 2. 本地脱敏统计 → Google Drive

```powershell
build\windows-x64\bin\Release\ZiliuUsageStats.exe              # 全部月份
build\windows-x64\bin\Release\ZiliuUsageStats.exe --month 2026-12
build\windows-x64\bin\Release\ZiliuUsageStats.exe --print-drive # 只显示输出位置
```

- 输出位置：自动寻找卷标为 “Google Drive” 的盘（Google Drive for desktop）里的“我的云端硬盘”
  文件夹（各语言名称，本机为 `G:\マイドライブ`），写入其中的 `Ziliu-Stats\`；找不到则退出码 3，
  可用 `--out` 指定。工具本身不联网，同步由 Google Drive 客户端完成。
- `usage-YYYY-MM.json`：事件数、选词数、首选率、名次分布、按引擎/前文长度/拼音长度的首选率、
  组合内退格率、纠正率、选词耗时中位数。
- `word-picks-YYYY-MM.tsv`：1–4 个汉字的词，在非首位被选中或纠正后选中，且出现至少
  `--min-count`（默认 2）次；列为拼音、词、非首位次数、纠正次数、平均名次、当时的首选（截断）。
  这是用户词库补丁的原料。
- 永不输出：整句或更长的上屏、预编辑串、候选页、前文、会话号，也不输出长句的拼音。
- 建议每月初运行一次（可用 Windows 任务计划程序；本轮未自动创建）。

## 3. 固定评测集与基线

- 评测集：`data/eval/ziliu-eval-v1.tsv`，175 条，分类 word 48、phrase 20、sentence 25、
  context 34（同音词靠前文消歧，成对出现）、modern 18、hard 30（同音陷阱长句、领域词、成语）。
  v1 冻结：不改已有用例（新增请建 v2），不为通过某条用例加词或加规则；它是开发基准，
  不是 [言泉接入](CASSOTIS.md) 所说的最终独立验收集。
- 工具：`tools/eval`（`ZiliuEval.exe`）。每条用例：重置 → 传前文 → 逐键输入 → 读第一页
  （9 个）候选 → 重置。从不选词上屏，因此不学习；引擎状态放在每次新建的一次性目录里，
  不读写用户词库，也不安装、注册或启动输入法。
- 运行：

```powershell
pwsh -NoProfile -File scripts\run-eval.ps1          # Rime 与言泉（已构建者）
pwsh -NoProfile -File scripts\run-eval.ps1 -Engine cassotis
```

  报告写到 `build\eval\<时间>\`：`<引擎>-summary.json` 与逐条 `<引擎>-cases.tsv`。

### 基线（2026-12-12，主机 Release 构建，v1 175 条）

| 引擎 | 首选 | 前三 | 第一页 | 备注 |
| --- | --- | --- | --- | --- |
| Rime（默认，雾凇拼音） | 152/175 = 86.9% | 93.7% | 96.6% | context 17/34，hard 25/30，sentence 24/25 |
| 言泉 2.8.0（实验构建） | 175/175 = 100% | 100% | 100% | 约 58 秒（含模型冷启动） |

Rime 不使用前文，因此 context 类大约一半落空；言泉在这份集合上已到顶，后续改进主要看真实日志的
首选率和纠正率，v1 用来防止回退。

## 每月自动更新

统计导出、个人排序器重训、补丁拾取与验证后替换由 `ZiliuUpdate.exe` 每月运行，见
[每月自动更新](MONTHLY-UPDATE.md)。言泉构建下，选词事件额外带一组排序特征（`z2` 行，只在本机、
从不进入统计）；旧的 `z1` 行照常读取。

## 尚未做

- 真实应用中的日志验收（虚拟机内，按 AGENTS.md 由自动化完成），尚未进行。
