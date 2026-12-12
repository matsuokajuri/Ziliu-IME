# 每月自动更新

> **2026-12-13 现状**：日常使用已换回 Rime。计划任务照常运行，但 Rime 构建目前只做第 1 步（统计导出）和报告；
> 排序器重训、补丁和热替换只适用于言泉。结合日志微调 Rime 的流程尚未实现。

本机、无感、可回滚的每月流程。原始日志只在本机；云端只看到脱敏统计，只回送“用户词库补丁”这种纯数据。
不切换默认内核：排序器和补丁只作用于言泉构建（`ZILIU_ENABLE_CASSOTIS`），默认的 Rime 构建只做统计导出和报告。

## 一次运行做什么（`ZiliuUpdate.exe --run`）

| 步骤 | 内容 | 跳过条件（写进报告） |
| --- | --- | --- |
| 1. 统计导出 | 同 [选词日志](USAGE-LOG.md) 第 2 节，写到 `<我的云端硬盘>\Ziliu-Stats` | 找不到 Google Drive |
| 2. 重训排序器 | 用本机原始日志训练个人短词排序器（下节） | 带特征的选词 < 300 条，或其中与原排序首选不同的 < 30 条，或在留出数据上没有变好 |
| 3. 拾取补丁 | 读 `Ziliu-Stats\patches\` 里最新的、未处理过的补丁 | 没有文件、已处理过、格式不对（整份忽略） |
| 4. 验证 | 新旧两套各起一个私有言泉宿主，跑评测集和最近一周日志 | 最近 7 天整句选词 < 30 条（下月再试） |
| 5. 报告 | `Ziliu-Stats\reports\update-YYYYMMDD-HHMMSS.txt`，本机另存一份 | — |

**替换规则**：候选版本在 `ziliu-eval-v1` 上的首选命中数**不少于**当前版本，**且**在最近一周日志上的首选命中数
**严格多于**当前版本，才暂存为待安装；否则保留当前版本。验证用的是两份用户词库**副本**，只输入、不上屏，
所以不学习；副本在验证后删除。最近一周日志按拼音重放，没有前文（日志只存前文长度），新旧两边条件相同。

报告只有计数、比率、文件名、决定和原因，不含任何词、句子或拼音。

## 个人排序器（言泉最后一层 GBDT 的增量）

- 言泉对短词候选组用 LightGBM lambdarank 树打分（`nc_short_context_gbdt` / `nc_short_with_context_gbdt`，
  各 400 棵树，训练于几十万组语料）。这些树不改。个人排序器是一组小树，在**原排序分数之上加分**：
  相当于从原模型的分数继续做梯度提升，只用你的选择训练。
- 特征：上游 `nc_char_lm_choose_short` 的 36 个特征（顺序同上游）+ 是否带前文，共 37 个。
- 训练：`ziliu::core::ranker::Train`，组内 softmax 交叉熵、牛顿步，深度 3、学习率 0.1、L2 5、每叶至少 20 行，
  最多 60 棵；按时间顺序最新的 25% 留出，只保留让留出损失下降的树（早停），留出上没有改进就不产出模型。
  确定性，无随机数。单棵叶值限 ±1，总加分限 ±3：个人模型只能微调，不能完全推翻原排序。
- 训练数据来自日志：言泉构建下，Broker 在你选词时向宿主取回本次输入打分过的特征组（私有请求，见下），
  保留含所选词的最后一组，随事件加密写入本机日志（`z2` 行）。受限会话、隐私程序、密码框不记录，同 USAGE-LOG。
  特征组从不进入统计或报告。
- 文件格式（`ranker\active.zpr`，C++ `ranker::Parse` 与 Pascal `nc_personal_ranker` 规则一致，任何不符即不加载）：

```text
ziliu-personal-ranker v1
features 37
trees <T>                       0..256
tree <M>                        每棵 1..255 个节点，0 号为根
s <特征> <阈值> <左> <右>        x[特征] <= 阈值 走左；子节点编号必须大于自身且小于 M
l <叶值>                         |叶值| <= 4
end
```

### 对言泉上游代码的改动（单独提交，均为构建时覆盖层 `src/cassotis/windows/Apply-Overlay.ps1`）

1. `nc_char_lm.pas` 短词选择 `choose()`：在原树分数（及上游诊断追踪）之后加一行
   `score := score + nc_personal_short_adjust(...)`。没有加载个人模型时加 0，排序与原版一致。
   不使用上游的 `nc_char_lm_short_trace` 采集特征——给它赋值会让上游总是多算一遍带前文的视图，从而改变排序。
2. `nc_engine_service.pas` 加公开方法 `RemoveUserWord`（调用引擎已有的 `remove_user_candidate`），供补丁删词。
3. 新单元 `nc_personal_ranker.pas`（字流自有）。宿主入口 `ZiliuCassotisHost.lpr`（字流自有）新增可选参数
   `--personal-ranker`、`--user-patch`，私有 CSIM 请求 200/201 取回特征组，`--ziliu-features` 报告能力。
   Broker 只对报告了能力的宿主使用这些扩展，旧宿主不受影响。

## 用户词库补丁格式（云端按此生成）

- 位置与文件名：`<我的云端硬盘>\Ziliu-Stats\patches\user-dict-patch-YYYYMMDD.v1.tsv`（日期为生成日）。
  每次运行只看文件名最新的一份；已处理过的（按 SHA-256 记录在本机 `%LocalAppData%\Ziliu\Update\processed-patches.txt`）不再处理。
- 编码：UTF-8（可有 BOM），LF 或 CRLF，≤ 256 KiB，不得含 NUL。
- 第 1 行必须是 `ziliu-user-dict-patch<TAB>v1`。之后空行和 `#` 开头的行忽略。
- 数据行恰好 4 列，TAB 分隔：`操作 拼音 词 权重`

| 操作 | 含义 | 权重列 |
| --- | --- | --- |
| `add` | 该词权重增加 N（不存在则新建） | 1–50 |
| `set` | 先删除该词，再以权重 N 加入 | 1–50 |
| `remove` | 删除该用户词 | 必须为空 |

- 拼音：小写 a–z，音节间可用单个 `'` 分隔（不能开头、结尾或连续），1–48 个字母。
- 词：1–16 个汉字，不得含拉丁字母、数字、标点或空格。
- 每个（拼音，词）最多出现一次；最多 2000 行。
- **任何一处不符合，整份文件忽略**并在报告里写明第几行、什么问题。补丁是纯数据：不会被执行，只能增删用户词和权重。

示例：

```text
ziliu-user-dict-patch	v1
# 2026-12 月度统计生成
add	you'xiang	邮箱	3
set	ziliu	字流	10
remove	youxiang	又想	
```

云端的输入就是 `Ziliu-Stats\word-picks-YYYY-MM.tsv`：反复被选在非首位、或删除重打后才选中的短词，
适合 `add`；不应把补丁做成通用词库。

## 安装：对正在用的输入法无感

1. 更新工具只**暂存**：写好 `%LocalAppData%\Ziliu\Cassotis\update\staged\`（原子改名）后触发命名事件
   `Local\Ziliu.Cassotis.UpdateStaged`。
2. Broker（言泉构建）有一个后台线程等这个事件，平时不轮询。有待安装内容时，每分钟看一次是否空闲：
   **3 分钟没有输入请求且没有未上屏的拼音**，才停下普通宿主、换文件、再后台启动。
   正在输入时绝不替换；TIP 在新宿主就绪前缓冲按键（约 1 秒），此时用户本就没在打字。
3. 换文件时先备份：`backup\user.db(+ -wal)` 与 `ranker\previous.zpr`（或记录“之前没有排序器”）。
   补丁作为 `--user-patch` 只在这次启动时应用一次（删词走 `RemoveUserWord`，加词走言泉自己的导入）。
4. 新宿主 60 秒内没能就绪，Broker 自动回滚到备份。
5. Broker 没在运行时，下次启动会先安装再启动宿主。受限（无学习）宿主不加载个人排序器。

## 回滚与状态

```powershell
build\windows-cassotis\bin\Release\ZiliuUpdate.exe --rollback
build\windows-cassotis\bin\Release\ZiliuUpdate.exe --status
```

`--rollback` 记下请求并通知 Broker，空闲时恢复上一版用户词库和排序器。只保留上一版，回滚一次后回滚点用完；
回滚会撤销自上次更新以来用户词库里的新学习。安装与回滚记录在 `%LocalAppData%\Ziliu\Cassotis\update\history.log`。

## 计划任务

```powershell
pwsh -File scripts\register-monthly-update.ps1             # 注册（默认指向言泉实验构建的 ZiliuUpdate.exe）
pwsh -File scripts\register-monthly-update.ps1 -Disable    # 停用（保留任务）
pwsh -File scripts\register-monthly-update.ps1 -Enable
pwsh -File scripts\register-monthly-update.ps1 -Unregister # 删除
```

任务名 **Ziliu Monthly Update**：每月 1 日 10:37，仅在你登录时以普通权限运行（原始日志用你的 DPAPI 密钥加密，
Drive 也挂在你的会话里），无窗口、低优先级，最长 2 小时，不唤醒电脑。错过（关机或未登录）就在下次可运行时补跑
（`StartWhenAvailable`）。也可在“任务计划程序”库里找到同名任务停用或删除。可执行文件路径写在任务里；
移动或重新安装后重新运行注册脚本。

## 本机文件

| 路径 | 内容 |
| --- | --- |
| `%LocalAppData%\Ziliu\UsageLog\` | 加密原始日志（见 USAGE-LOG） |
| `%LocalAppData%\Ziliu\Cassotis\ranker\`、`backup\`、`update\` | 排序器、回滚点、暂存与历史 |
| `%LocalAppData%\Ziliu\Update\reports\`、`last-run.txt` | 每次运行的报告 |
| `%LocalAppData%\Ziliu\Update\processed-patches.txt` | 已处理补丁的 SHA-256 与结果 |

## 局限

- 只覆盖短词选择（≤ 8 个候选的组）；长句选择的 GBDT（`nc_long_choice_gbdt`）未做个人化。
- 日志不存前文文字，所以“最近一周”验证按无前文重放；评测集里的前文用例照常检验。
- 数据量门槛是保守的经验值；少量日志时会连续几个月只记录“数据不足”。
- 真实输入法内的热替换体验尚未在虚拟机里验收（本轮不在主机上做输入法或 GUI 测试）。
