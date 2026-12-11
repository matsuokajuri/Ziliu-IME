# 输入框前文可行性探针

日期：2026-09-23。对应上下文候选排序设计中的小实验 B。

## 边界

- 不接模型，不改变候选排序，不注册或部署开发 TIP，不修改主机输入法。
- 只扩展已有 `ziliu_alpha_input_scope_host` 测试程序；它不进入产品包。
- 仅在现有隔离 guest 中运行，使用程序自己创建的两个普通 Rich Edit 输入框和固定合成文字。
- 不读取实际用户文档；不通过 OCR、UIA 或窗口文本冒充 TSF 前文读取成功。
- 这是同步快照读取实验。未验证 `OnEndEdit` 通知、浏览器复用上下文、搜索框或实际生产 TIP 的端到端行为。

## 预先确定的检查

1. A/B 两个字段的 document/context COM identity 能否区别；返回 A 后身份是否仍相同。保留 canonical `IUnknown` 引用避免地址复用，证据只输出本次进程内编号。
2. 在只读 TSF edit session 中检查普通 scope 后，读取选区起点之前最多 128 个 UTF-16 code unit；不包括选区或光标后的文字。
3. A → B → A、移动光标、选择、替换、删除、清空时，快照与固定预期一致。
4. 读取失败、未知 scope、缺失 focused context 均明确失败，不能等价于有效的空前文。
5. 有界执行、自动退出、输出每步 HRESULT 与结果。编译成功不算宿主能力通过。

128 code unit 只是此探针的读取上限，不是最终模型 token 窗口合同。

## 本轮已核实的环境

- VM：`ziliu-compat-20260913` / `C35593B3-6EFD-4652-8C35-50C1D2DE6355`。
- 起始 CIM `EnabledState=3`；通过已有 exact-VM `RequestStateChange(2)` 启动，随后确认 `EnabledState=2`。
- 当前 VM NIC 返回 IPv4 `172.22.232.0`；其既有 CUA `/status` 返回 `ok`，截图显示正常 Windows 桌面。
- guest hostname：`USERCUA-NQG4SL2`；`whoami` 返回 `usercua-nqg4sl2\user`；会话查询输出 console 1 Active。组合身份查询命令退出码为 1，不能把其退出码报告为成功。
- 没有变更网络、登录配置、CUA、VM 配置或主机键鼠状态。
- 本轮 artifact：`build/context-field-probe/20260923T130530Z/`。

## 实验结果

**结论：PARTIAL / BLOCKED，不满足实验 B 的完整通过条件。**

| 检查 | 实际结果 |
| --- | --- |
| 目标构建 | PASS，Release，`ZILIU_ENABLE_RIME=OFF`，MSVC `/W4 /WX` |
| A/B 字段身份 | PASS，仅本 fixture；A document/context = 1/2，B = 3/4 |
| 返回 A 的身份稳定性 | PASS，后续记录始终为 1/2 |
| 实际 TSF 光标/选区 | 7/7 与预期一致，包含选择、移动、替换、删除和清空 |
| 同步只读 edit session | 7/7 RequestEditSession 与 DoEditSession 返回 S_OK |
| scope 属性读取 | 7/7 GetAppProperty 成功，但 GetValue 返回 `0x80004005` (`E_FAIL`) |
| 前文读取 | BLOCKED；ShiftStart/GetText 未执行，`0x8000000A` 是初始化的 E_PENDING，不是 GetText 的调用返回值 |
| 整体 gate | 0/7 完整步骤通过；进程退出码 1，`allStepsPassed=false` |
| 生产 TIP / Edge / Notepad / Search | NOT RUN，不推导为支持或不支持 |

七个记录依次为 `A_selected_suffix`、`B_caret_end`、`A_return`、`A_caret_move`、
`A_replace`、`A_delete`、`A_clear`。读取失败时输出的空 `actualPrefix` 不能被解释为真实空文本。

共运行两次：

1. 首次 binary SHA-256 `2401cbfb4080d451446162cd67a0f1deda579da2b5768377d7630b67f7c46ed2`。
   得到上述属性失败，同时发现 JSON 最后一个 HRESULT 字符串漏了结束引号。
   原始输出保存在 `attempt-1-malformed-result.txt`，不是合法 JSON，不能报告为解析验证通过。
2. 修复 JSON；只在 probe 模式下、焦点稳定后，对自有普通测试控件重新调用既有 SetInputScope。
   这是对“初次调用早于 document manager 关联”的一次时序假设验证，没有绕过 scope 读取门禁。
   重试 SetInputScope 全部 S_OK，GetValue 仍全部 E_FAIL，假设未解决阻断；没有第三次运行。
   冻结 binary SHA-256 `1afc772decc7a1cec1042c7611b80f1eb03ad66b5a87b11c1b36ac631b678f0b`。
   `result2.json` 已成功解析；host/guest binary SHA 一致。

执行与证据：

```text
cmake --build build/context-probe-fixture --config Release --target ziliu_alpha_input_scope_host
guest: C:\ZiliuCompat\ContextProbe20260923T130530Z\probe2.exe --context-probe C:\ZiliuCompat\ContextProbe20260923T130530Z\result2.json
host result: build/context-field-probe/20260923T130530Z/result2.json
```

原离线候选实验的 11 项 Python unittest 仍 PASS；没有执行产品全量 CTest或主机部署。
`git diff --check` 通过，CodeGraph 已同步。仅修改测试 fixture，另增加本报告；之前的未提交实验文件保持不变。

## 下一步与清理

- 最小下一步是定位该 Rich Edit fixture 的 `GUID_PROP_INPUTSCOPE` 提供/读取路径为何失败，
  区分测试宿主暴露方式、属性 API 用法与真实宿主能力。不能凭 `SetInputScope=S_OK` 假定读取权限已被证明。
- 不解除 unknown/restricted 的 fail-closed 规则，不通过全局文字抓取替代 TSF，不开始模型训练。
- 该路径可靠后，再做生产 TIP 的显式测试观测方案及 Edge/搜索框验证；本轮没有实现完整上下文系统。
- 两个 guest 探针进程已确认退出；本轮创建的 guest 专用目录和 host evidence 保留用于审计。
- guest 正常关机命令返回 0；随后精确 VM CIM 查询确认 `EnabledState=3`（Off）。

## 后续定位（2026-09-23，用户授权“继续”）

本轮只增加未折叠选区的属性查询 HRESULT，以及选区/光标属性 VARIANT 类型；
没有替换属性接口、跳过 scope 门禁或读取额外文本。目标再次 Release 构建通过，
`ziliu_tsf_input_privacy_tests` CTest 通过（1/1）。

### 已排除与仍未知

- Microsoft `ITfInputScope` 官方示例明确使用 `GetAppProperty(GUID_PROP_INPUTSCOPE)`，
  当前 API 选择与该示例一致，不能把改用可写 `GetProperty` 当作有依据的修复。
- 同一文档指出：TSF-aware 应用应通过 `ITextStoreACP` / `ITfContextOwner` 提供 scope，
  不能仅以 HWND `SetInputScope` 的成功返回证明其 TSF 文本存储公开了这个属性。
- 本轮唯一一次 guest 运行：七步的选区/光标属性查询都返回 `E_FAIL`、`VT_EMPTY`；
  两个具有非空选区的步骤同样失败。因此“仅因 Collapse 产生空 range 而失败”被排除。
- A/B 身份及选区位置仍正确；GetText 仍未执行，不能得出“该宿主不能读取前文”的结论。
- 官方 TOM2 GetProperty/SetProperty 的已公布属性列表和本地 SDK 中，未找到可直接为
  此 Rich Edit 设置 TSF input scope 的已证实机制。这是本次检索的边界，不是不存在其他机制的证明。
- 尚未证明 Msftedit 内部具体哪一层产生 E_FAIL；不把通用错误码解释成精确内部根因。

### 证据

- `build/context-field-probe/20260923T132212Z/result.json`（已成功解析）。
- binary SHA-256：`fd2ad3182f88c5306c09dc0700424bb04b4d4538a9d86e4f1376abc6d6297df7`，host/guest 一致。
- guest 进程退出码 1（未通过是预期报告，不算 PASS）；本轮没有第二次重复运行。
- hostname/whoami 校验命令退出码 0；已检查 guest 桌面，未发送主机键鼠输入。
- 本轮探针进程确认退出，正常关机命令返回 0；未修改产品源代码、注册、网络、CUA 或 VM 配置。

### 继续工作的边界

不再通过反复 SetInputScope、猜 TOM 常量或放开 unknown scope 让 fixture 变绿。
这个 fixture 的结果保留为负向能力证据。下一项有意义的验证应是：在 guest 的真实宿主
（优先 Edge 的两个固定本地测试字段）中，通过显式开启、仅限测试目标的 TIP 诊断观测
实际 scope/context，再决定是否允许读取固定合成文本。这需要单独明确 guest 诊断版的
部署与观测范围；本轮未添加/注册该诊断版，也未创建新的文本存储测试框架。

## Edge 元数据诊断准备（2026-09-23，guest 部署及主机测试获授权）

增加显式 `ZILIU_CONTEXT_METADATA_PROBE` 构建选项，默认 OFF。开启后仅在
`msedge.exe`、固定测试页字段标题和诊断 DLL 同目录的 `context-probe.enabled`
标记同时存在时记录；每进程最多 32 条，身份表最多 16 项。正常构建不包含调用。
仅复用已有 edit cookie，不创建额外 edit session，不记录按键或调用 GetText。
记录包含字段序号、进程/线程号、canonical IUnknown 身份序号及生命周期 epoch、scope HRESULT、
VARIANT 类型和最多 8 个 scope 枚举值。字段标签只用于关联合成实验，不是隐私许可证明。
仅在下一次允许处理的按键经过时观测，不能作为密码框、焦点事件或持续编辑观测覆盖证明。

本地测试页使用 `?scopeProbe=1` 显式启用字段标题。未开启时保持原先测试行为。
诊断状态持有的 COM 身份引用在 TextService Deactivate 的 ResetRuntimeState 中释放。

已执行：

- 诊断 ON：Release ZiliuTIP、ZiliuRegister 和 privacy tests 构建 PASS，`/W4 /WX`。
- privacy CTest 1/1 PASS；新增模拟测试验证属性失败保留原 HRESULT、选区失败停止，
  元数据查询不触发测试替身的 GetText，且 COM 引用平衡。
- 随后将构建目录选项恢复 OFF，正常 ZiliuTIP 再次构建 PASS，privacy CTest 1/1 PASS。
- 原有离线候选实验 Python unittest 11/11 PASS；未运行全产品测试。
- 没有执行 Edge 实测，没有取得实际 Edge scope/context 结果；没有取得前文。

运行阻断：精确 guest `C35593B3-6EFD-4652-8C35-50C1D2DE6355` 从 Off 启动后，
既有 `/status` 返回 ok，但 screenshot 返回
`Windows desktop is locked. Automation input is blocked by OS security.`。
没有尝试锁屏绕过，没有部署 DLL、创建 guest 测试目录或修改 guest 注册。
正常关机命令返回 0，随后精确 CIM 确认 `EnabledState=3`（Off）。

证据：`build/context-field-probe/20260923T133438Z/desktop-gate.json`、
`shutdown-response.txt`。本次没有触碰主机输入法安装/注册、没有主机键鼠自动化。
主机测试授权不被当作绕过仓库“不得自动注册开发 TIP”规则的依据；主机替换注册
需先明确这一操作及恢复边界，不能把当前输入法静默切到诊断版。
局限：标题标签与传入 TSF context 没有独立 HWND 绑定，焦点竞态可能误标样本；
目录中预置的重解析日志路径没有专门拒绝。因此仅适用于自有干净诊断目录和固定
合成测试步骤，不应开启于日常浏览、打包发行或提升为正文读取权限门禁。

本轮结果：**诊断准备 PASS；真实 Edge 元数据验收 NOT RUN / BLOCKED**。

## 不得从本实验推出的结论

- 原生 Rich Edit 的 identity 即使稳定，也不证明 Edge 网页的两个输入框具有不同 TSF context。
- 快照一致不证明所有编辑事件均可被及时观察，或异步模型结果已正确作废。
- 测试程序自行写入文字不等价于 Rime 候选选择、宿主确认和用户词典学习已闭环。
- 某宿主不提供可靠 scope/context 时，应维持原始排序，而不是扩大文本抓取权限。

## API 依据

- [ITfRange::GetText](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfrange-gettext)：需要有效读取 cookie，返回范围内文字；不用 `TF_TF_IGNOREEND`。
- [ITfThreadMgrEventSink::OnSetFocus](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfthreadmgreventsink-onsetfocus)：文档焦点通知；不同于现有 `ITfKeyEventSink::OnSetFocus(BOOL)`。
- [ITfTextEditSink::OnEndEdit](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itftexteditsink-onendedit)：读写 edit session 完成通知；持续编辑同步需要独立验证。
- [SetInputScopes](https://learn.microsoft.com/en-us/windows/win32/api/inputscope/nf-inputscope-setinputscopes)：同线程调用约束，以及未关联 document manager 时的通知限制；本轮时序重试只是据此提出的假设，不是已证实根因。
- [ITfInputScope](https://learn.microsoft.com/en-us/windows/win32/api/inputscope/nn-inputscope-itfinputscope)：TSF-aware owner 的 scope 提供合同，以及 GetAppProperty 读取示例。
- [ITfReadOnlyProperty::GetValue](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfreadonlyproperty-getvalue)：E_FAIL 是未指定失败，不能据此猜内部根因。
- [ITextDocument2::GetProperty](https://learn.microsoft.com/en-us/windows/win32/api/tom/nf-tom-itextdocument2-getproperty) 和 [SetProperty](https://learn.microsoft.com/en-us/windows/win32/api/tom/nf-tom-itextdocument2-setproperty)：已公布的 TOM2 property 列表。

## 多宿主现场探测补充（2026-09-23）

本节记录 `build/context-hosts-20260923/session1/` 中的现场探测结果。三个记录按 A/B/A 顺序对应 host 3、field 0/1/0；三者均为 `context=1`、`document=2`、`identity_epoch=1`。每条记录的 document、selection、collapse、property、value、scope QI 和 scope enumeration HRESULT 均为 0；VARIANT 类型为 `VT_UNKNOWN`（数值 13），scope 数量为 1，`IS_DEFAULT`；`body_read=false`。

这说明在本次观测中，A 与 B 的字段标签没有对应到不同的 context/document identity，因而仅靠 identity 不足以隔离 Code 中的文档。它不证明产品已正确获取或隔离输入上下文，也不构成产品 context 行为通过的证据；本次没有读取正文。

`result.json` 记录了 `changed=true`、`restored=true` 且 `error=null`。`registration-before.json` 与 `registration-after.json` 中的 TIP 注册值相同，均指向 `C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，ThreadingModel 为 `Apartment`；因此原 TIP 恢复结果已由前后注册值核对。

宿主覆盖仍不完整，以下是现场事实与结论边界：

- Notepad 仅完成预检查：已有进程加载正式版 TIP，且含用户其他标签页；没有强制重启该进程，因此不能报告诊断版在 Notepad 中的结果。
- Start menu 中没有找到可定位/自动化的目标窗口。这是测试入口未就绪，不是产品不兼容的证据。
- Chrome Computer Use 在先前回合明确报告 URL 识别受阻；没有发生输入或测试，也没有对应测试产物可报告。
- 四目标验收（Code、Notepad、Start menu、Chrome）尚未完成。上述 host 3 现场观测不等于四目标通过。

本节中的 JSON 字段和注册前后状态是仓库现场 artifact 的直接记录；Notepad、Start menu 和 Chrome 的限制是本轮执行中提供的工具/操作观察，不应误写成这些文件中已有的测试证据。

## VS Code 有界合成前文读取（2026-09-23，session2）

证据目录：`build/context-hosts-20260923/session2/`。仅对专用 profile、禁用扩展的
VS Code 中两个自有合成文件操作；没有对用户实际文档启用前文读取。现场发行说明
显示 1.139.0；不假定与 session1 是同一 VS Code 二进制。

- 精确诊断 DLL SHA-256：`A293F07F66987B32B7F8F1631C305F6E2DD4D1340102327C3FDDC0D07E26DC5F`。
- 观测进程/线程：39460/26592。日志：`context-scope-39460-26592.jsonl`。
- 操作顺序：A 行尾输入 n 后取消 composition；切 B 行尾同样操作；再返回 A 同样操作。
  record 0、2、4 分别对应三次 n 前的读取，record 1、3、5 为取消阶段的观测。
- 三次均为 `read_hr=0`、`count=57`；A 为 `match_a=true, match_b=false`，
  B 为 `match_a=false, match_b=true`，返回 A 后恢复 A 匹配。
- 全部仍为 `identity_epoch=1, context=1, document=2`，scope 为 `IS_DEFAULT`。
  因此可确认这一场景能读取当前合成前文，但不能按 context/document identity 直接续用缓存。
- 最后移动到行首已由 UI 确认，但没有取得移动后的有效按键读取样本。record 6 仍为
  57 单元，不能当作行首验收。光标移动、选区、删除、清空、异步结果作废均未实测通过。

读取保护：默认 OFF 构建开关、双 marker、固定合成目标、当前聚焦 context、同前台进程、
scope 各阶段严格 S_OK/有效数组/已知普通范围，读取前重新确认选区；折叠至选区 START，
最多向前 128 个 UTF-16 单元，不使用 IGNOREEND。仅在内存比较已知合成文本并清零缓冲区，
日志只存 HRESULT/长度/匹配布尔值，不存正文或正文 hash。这是诊断限制，不是生产字段身份方案。

验证与恢复：

- ON 模式目标构建及 privacy CTest 1/1 PASS；一次并发构建曾产生对象文件占用错误，
  未据此修改源码或放宽测试，主进程构建成功，随后独立 CTest PASS。
- 诊断注册于 `14:50:51.3496900Z` 开始，watchdog 于 `14:55:51.8762131Z`
  完成自动恢复；`result.json` 为 `restored=true,error=null`。
- `registration-before.json` 与 `registration-after.json` 的默认 DLL 路径及
  ThreadingModel 一致；现场再次读取默认值确认指向原安装版。
- 两个 enabled marker 均变为 disabled；专用 Code 窗口已关闭并从窗口清单消失。
- 构建开关恢复 OFF，正常 ZiliuTIP 和 privacy tests Release 构建 PASS，CTest 1/1 PASS。
  未进行全产品回归；没有提交或发布。

其他宿主：Chrome 专用测试进程已关闭，保留 profile/证据；一次受支持浏览器入口
返回 `Browser is not available: chrome`，没有重试受阻的原生输入路径。
记事本仍因既有进程持有正式 TIP 且包含用户标签页而未强制重启；开始菜单未取得可定位窗口。
这些是验收入口限制，不是宿主不能读取前文的产品结论。四宿主完整验收仍未通过。

## VS Code 光标、选区及外部替换补测（2026-09-24 JST，session3）

本轮复用 session2 的同一诊断 DLL（SHA-256 不变）和恢复脚本，不增加产品代码、
不改变探针权限。证据：`build/context-hosts-20260923/session3/`；本地日期已跨日，
目录继续沿用已有实验名。实际受测 PID/TID 为 53420/14668，日志为
`context-scope-53420-14668.jsonl`，所有观测仍为 context=1/document=2/epoch=1。

| 实际操作和 UI 确认 | n 前读取对应 record | read_hr | UTF-16 count | 结论边界 |
| --- | --- | --- | --- | --- |
| 在 A 第一行中间点击后 Home，状态栏行 1/列 1，再按 n | 1 | S_OK | 0 | 行首不沿用移动前的 19 单元；record 0 是 Home 前观测 |
| End 后 Shift+Home，反向选中 57 单元，再按 n | 6 | S_OK | 0 | 此合成整行选区没有被计入前文 |
| Home 后 Shift+End，正向选中 57 单元，再按 n | 11 | S_OK | 0 | 此合成整行选区同样被排除 |
| 取消 composition，以文件 patch 将自有 A 夹具清空，确认 Code 自动刷新为空，再按 n | 13 | S_OK | 0 | 外部文件替换后没有读回旧文本；不等同按退格或发送后清空 |
| 恢复 A 夹具原内容，确认刷新，Ctrl+Home、End，再按 n | 19 | S_OK | 57 | match_a=true、match_b=false，恢复后读取与当前 A 一致 |

每次 n 后均 Escape 取消，没有提交候选。读数不是正文记录，整行选区长度、活动端方向、
光标位置和内容刷新来自操作后的 Computer Use 现场观察；不可仅凭 JSON 反推出这些 UI 状态。
21 条记录包含导航键及 Escape 的观测，不是 21 个独立通过单元。本次没有验证局部非空前缀
选区、用户逐字删除、粘贴、发送、异步任务作废或密码框。四宿主验收仍未完成。

本轮第一次以 Hidden 启动的自有 Code PID 47236 有进程、没有可定位窗口；核验精确专用
profile 后只终止该自有进程，改为正常显示的同一专用测试实例，未终止用户应用。
没有延长 5 分钟注册时限，没有操作用户其他记事本标签页，没有 VM 操作。

恢复证据：开始 `2026-09-23T15:00:16.2071119Z`；完成信号后于
`2026-09-23T15:04:49.0297212Z` 恢复，`restored=true,error=null`。
前后 InprocServer32 值/类型及 ThreadingModel 一致，现场注册值再次确认指向原版 DLL；
两个 marker 均 disabled，测试 Code 和恢复进程已退出，专用窗口从清单消失。
A 夹具恢复为原字符串加 LF（58 UTF-16 单元）。构建 cache 一直为诊断 OFF/Rime OFF；
本轮没有重新构建或替换正式 DLL，也没有提交、推送。

## 剩余宿主入口及诊断覆盖审计（2026-09-24 JST）

本次没有重新注册诊断 TIP，没有向任何字段输入测试文字。

- 记事本：当前已加载正式 TIP 的 PID 54672 仍在运行。PID 42784 是同一次
  `notepad.exe <合成 A 路径>` 启动链的父进程，不是第二个可用编辑宿主。
  通过合成 A 标签的 File → New window 创建空窗 HWND 333614 后，进程清单没有新增
  编辑进程，PID 54672 的 MainWindowHandle 变为 333614，仍持有正式版 TIP。
  这排除了“新窗口即可绕开已加载 DLL”的路径。新建空窗已关闭，原 HWND 1316098
  保留；用户其他标签未关闭、未编辑。不能静默卸载 DLL 或强制终止此进程。
- Chrome：当前受支持浏览器清单仍只有 Edge 和 Codex 内置浏览器，没有 Chrome。
  未重复尝试先前被拒绝的原生浏览器输入，没有使用替代键盘注入绕过限制。
- 代码覆盖更正：`MatchContextProbeTarget` 只接受 msedge/chrome/notepad/code，
  没有 SearchHost/StartMenuExperienceHost 分支。开始菜单问题不仅是找不到可定位
  窗口，现有诊断构建也尚未覆盖该宿主；无日志不能当作系统 API 失败证据。
- 代码覆盖更正：Chrome 目前仅有 metadata 入口，`ReadSyntheticContextPrefix`
  和 `prefix_enabled` 都明确只允许 Notepad/Code。即使浏览器控制接通，仍需先做
  实际 metadata 验证，再单独验证固定合成字段读取，不能直接声称前文测试已就绪。

继续实测的最小前提：记事本可安全完整退出并重新载入诊断 DLL；Chrome 有受支持的
控制入口；开始菜单有可定位控制目标并补齐仅限合成实验的诊断范围。
这些前提未满足时，不重复登记诊断版、不复制更多已有通过的 VS Code 样本来替代四宿主验收。

## Edge 用户手动输入：metadata-only（2026-09-24 JST）

用户明确选择手动执行主机测试，并确认 Edge 完全退出。未使用自动化浏览器输入，
未绕过浏览器 URL 核验。复用已验证的诊断 DLL，SHA-256：
`A293F07F66987B32B7F8F1631C305F6E2DD4D1340102327C3FDDC0D07E26DC5F`。
本轮只创建 metadata marker；prefix marker 不存在，未重新构建或修改产品源码。

用户报告完成既定顺序：ordinary → ordinarySecond → ordinary → password →
pinLike → ordinarySecond。普通框逐键 n/Escape；密码类框只输入指定假数据。
UI 操作来自用户报告，不是代理现场观察。

证据：`build/context-hosts-20260923/session4-edge-metadata/`。
`context-scope-12048-57200.jsonl` 共 4 条，pid=12048、tid=57200、host=0（Edge）、
identity_epoch=1；field 顺序 0、1、0、1。全部 context=1、document=2。
四条的 document/selection/collapse/property/value/scope_qi/scope_enum HRESULT
均为 S_OK，VT_UNKNOWN=13，scope_count=1、scope=0（IS_DEFAULT），body_read=false。

结论：本次两个普通 DOM 字段复用了同一 TSF context/document；这两个身份不能单独
作为字段级前文缓存的隔离键。固定页面标题仅用于关联本次合成测试，不是可用于生产的
字段身份或正文读取授权。普通 scope 查询在本次四个快照中可用，但不是持续焦点或
异步生命周期验证。未执行 Edge 前文读取。

没有 password/pinLike 记录；不能据此宣称已直接测得这两个字段的 TSF scope。
当前 Observe 在 ContextBlocksInput 拒绝时不执行，且并非每个字段事件均保证到达
带 cookie 的观测点；无记录不能区分这些原因。此前页面 JSON 的无 composition 结果
也不能证明内部从未读取、缓存或学习密码。

恢复：started=2026-09-23T15:47:30.7578919Z，收到完成信号后
ended=2026-09-23T15:49:49.9341448Z，restored=true、error=null。
注册前后快照字节一致，现场注册指向原 `C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，
其 SHA-256 仍为 `4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
无 enabled marker，Edge 进程数为 0。诊断 DLL 和证据保留；未 commit/push。

## Edge 合成前文快照：用户手动验收（2026-09-24 JST）

范围：仅专用本地 `alpha_input_fields.html?prefixProbe=1`。诊断编译开关、普通
scope/前台进程检查及独立 `context-edge-prefix-probe.enabled` 同时满足才读取；
不记录正文或其 hash，只记录 HRESULT、长度、固定 A/B 匹配布尔值。页面标题仍只是
实验标签，不是可信 origin 或生产级字段身份。Chrome 未开放前文读取。

构建：诊断 ON TIP 构建通过，隐私单测通过；复制诊断产物后恢复 OFF 并重建 TIP，
隐私、提交光标、启动按键队列 CTest 3/3 通过。测试页 JS 语法检查及 diff check 通过。
诊断 DLL SHA-256：`0256764B5CE74E7CD5346E177B831091DAD6AC1C2CD6F26189E7648D945E17E8`。
session5 用户未及时开始，5 分钟到期恢复，不计验收。用户要求重新开启 session6。

证据：`build/context-hosts-20260923/session6-edge-prefix/context-scope-53116-14092.jsonl`，
以及用户导出的 `%USERPROFILE%\Downloads\ziliu-alpha-input-fields (1).json`。
导出记录六个按钮顺序 0–5，时间 16:08:53.395Z–16:09:12.466Z，
目标光标位置 57、57、57、0、0、57。TIP 共 12 条快照，顺序如下：

| 步骤 | TIP records | field | count | exact match |
| --- | --- | --- | --- | --- |
| A 末尾 | 0–1 | 0 | 57 | A |
| B 末尾 | 2–3 | 1 | 57 | B |
| 回到 A 末尾 | 4–5 | 0 | 57 | A |
| A 开头 | 6–7 | 0 | 0 | 无 |
| 清空 A | 8–9 | 0 | 0 | 无 |
| B 末尾不变 | 10–11 | 1 | 57 | B |

全部读取 HRESULT=S_OK，context=1、document=2、identity_epoch=1，scope=IS_DEFAULT。
上述按顺序关联与页面步骤一致，但 TIP 日志没有逐条时间戳或页面 step ID；不得当成
独立事务绑定。每步的两条记录不是两个产品通过项，也不用于断言具体按键身份。
页面最终 A 为空、B 保持固定字符串；events 均为空，本轮不是汉字提交验收。
清空通过页面按钮赋值完成，不是逐字 Backspace/Delete 测试。

结论：本次受控 Edge 测试支持“同一 TSF context/document 下按当前选区重新读取，
可以得到对应输入框/光标位置的最新前文”。它不证明生产缓存隔离、异步结果作废、
焦点竞态、任意网页、密码隐私、粘贴/撤销或模型排序已经通过；不能仅按 context ID 缓存前文。

恢复：started=2026-09-23T16:08:17.7984829Z，完成信号后
ended=2026-09-23T16:09:38.2780413Z，restored=true、error=null。
注册前后快照字节一致，现场注册恢复原安装 DLL，enabled marker 数量为 0。
本轮未 commit/push，也未实施生产前文采集或排序。

## Edge 通知可用性探针：准备记录（现场结果见下一节）

问题：相同内容 A→B→A、光标/选区变化、程序清空/恢复及用户删除/撤销时，
TSF 会发出哪些通知？不能从前文快照正确推出通知完整或时序可靠。

诊断版独立订阅 `ITfThreadMgrEventSink` 和当前 context 的 `ITfTextEditSink`。
仅在 `context-events-probe.enabled` 存在、进程为 Edge、自身前台窗口为固定
`Ziliu CONTEXT EVENTS [0–9]` 测试标签时输出。每进程最多 128 条；日志只含
事件类型、HRESULT、进程/线程、UTC 毫秒与单调时刻、实验步骤、匿名 COM identity
和 identity epoch、文字更新范围是否存在、选区变化标志。绝不调用 GetText。
没有 marker 时不能写事件日志；正式构建不含探针。标签不是生产身份或可信 URL。

第 0 步的 n/Esc 产生一次订阅检查点，区分未挂接和挂接后无通知。epoch=0 的 Start
记录是服务保存的订阅返回状态，不是稍后发生的 TSF 原始通知。检查点本身也不是
焦点/编辑通知，分析时必须分开。真实 step 与日志只按顺序和时间关联，标题更新
并非与 TSF 回调原子发生；不得把步骤标签当成精确字段绑定。

测试页 `alpha_input_fields.html?eventProbe=1` 提供 0–9 步，A/B 初始内容相同。
按钮 mousedown 阻止按钮先抢焦点；点击后显式改变目标字段或选区。步骤 5/6 是
程序赋值，不伪装成用户键盘删除/恢复。步骤 7/8 才由用户按 Backspace/Ctrl+Z。
页面导出的 `ziliu-context-events.json` 仅保存固定步骤、DOM 事件时刻、长度和选区，
不导出正文、输入事件 data 或密码字段。DOM 事件不是 TSF 通知，不混为一种证据。

官方 API 依据：[OnEndEdit](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itftexteditsink-onendedit)
提供只读 cookie；[GetTextAndPropertyUpdates](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfeditrecord-gettextandpropertyupdates)
的 TF_GTP_INCL_TEXT 与零 property 数量可枚举文字变化范围；这里只检查是否有范围，
不读取其内容。[ITfThreadMgrEventSink](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nn-msctf-itfthreadmgreventsink)
并不承诺每个 DOM 字段都有独立 document/context，仍须现场检验。

本轮不把事件接入正式请求 guard、不启动模型、不修改生产候选排序。
主机测试计时待用户准备完成后再启动；未有真实 Edge 日志前，现场结果为 NOT RUN。

准备验证：诊断 ON 的 TIP Release 构建通过，产物单独冻结于
`build/context-hosts-20260923/session7-edge-events/ZiliuTIP.dll`，SHA-256：
`6BA055B9ABE5AB1017E9E2907A44D76217ACF323AC19A9A17C13F7B817903CBA`。
随后恢复诊断 OFF/Rime OFF 并重建普通 TIP；事件探针、请求 guard、core、IPC、
TSF privacy、commit caret、startup key queue 共 7/7 CTest 通过。
事件探针 fake COM 测试包括绑定迁移、相同 context 焦点通知、日志禁用时维持绑定但不检查
edit record、真实范围返回标志、失败 HRESULT、订阅失败重试、取消订阅失败与引用平衡。
失败 Unadvise 时停止输出并保留登记引用，直到成功 Stop 重试或宿主结束，不能强行释放。
HTML 的语法与假 DOM 步骤/导出模拟通过；这不是实际 Edge 浏览器执行证据。
恢复脚本语法检查通过；未启动 session7、未创建 enabled marker、未修改当前注册。

## Edge 通知可用性：session7 用户手动验收（2026-09-24 JST）

范围与上述准备一致。用户确认关闭 Edge 后启用 5 分钟有界诊断，完成后发送
finish.signal 提前结束。没有浏览器自动化、VM 操作或生产排序接入。

原始证据：
- 页面导出 `%USERPROFILE%\Downloads\ziliu-context-events.json`，8109 bytes，SHA-256
  `87EE67A068E855A4376EC0BCC2A4AE45B20D1EF34B6BEB222960CFDABB762B3A`。
- TIP `build/context-hosts-20260923/session7-edge-events/context-events-56432-10000.jsonl`，
  SHA-256 `8A85F409FE41A53D042659724B1CFA92369962123C7FBF1BAA3AF0C06779132A`。
- 共 35 条：Start 1、Checkpoint 6、Focus 8、Attach 8、EndEdit 12。
  全部 body_read=false；Start/Checkpoint/Attach 不计为原始编辑或焦点通知。

页面完整记录步骤 0–9。以下为页面动作与 TIP UTC 毫秒的时间关联，**不是原子事务绑定**。
本次观察到窗口标题标签滞后：例如页面 step 1 在 1790181159293 开始，随后
2–4 ms 的 Focus/Attach 仍标 step 0。因此不能按 TIP 的 step 字段直接分类；
也不能将“step 6 无同号日志”误判为恢复文字没有通知。

| 页面动作 | TIP records | 本次观察 |
| --- | --- | --- |
| 0 A 末尾 n/Esc | 0–4 | Start/Checkpoint S_OK，两个 selection_changed=true 的 EndEdit |
| 1 A→B，同内容同选区 | 5–8 | Focus/Attach：document 14→13→14，context 9→1→9 |
| 2 B→A | 9–12 | 同样的中间焦点/重绑定序列 |
| 3 A 光标到开头 | 13 | EndEdit，selection_changed=true，无文字更新范围 |
| 4 A 选区 0–5 | 14 | EndEdit，selection_changed=true，无文字更新范围 |
| 5 程序清空 A | 15–16 | 文字更新范围存在；另有选区变化通知 |
| 6 程序恢复 A | 17–18 | 文字更新范围存在；另有选区变化通知 |
| 7 用户 Backspace | 19–21 | DOM input 长度 57→56；文字更新与选区变化通知 |
| 8 用户 Ctrl+Z | 22–26 | DOM input 长度 56→57；文字更新与选区变化通知 |
| 9 A→B | 27–30 | 同样的中间焦点/重绑定序列 |

records 31–34 在最后一次字段 blur 及随后失焦期间，不计为第 9 步字段切换证据。
页面不记录实际键码；Backspace/Ctrl+Z 的按键身份来自执行说明及用户完成报告，
机器证据是 input 事件、长度和选区变化，不能仅凭长度证明还原文字逐字一致。
步骤 1–6/9 的关联通知在页面动作起点后 2–5 ms 出现；这不是延迟性能基准，
更不能把步骤 7/8 等待用户按键的时间算作通知延迟。

所有 EndEdit 的 selection_hr/updates_hr=S_OK；有文字更新时 next_hr=S_OK，
无更新范围时 next_hr=S_FALSE。没有记录到 BindFailure。EndEdit 的 context/document
始终是 9/14；焦点往返中间对象 1/13 的实际 UI 含义未核实，不猜测它代表哪个控件。

结论：本次受控 Edge 路径的字段切换、选区变化、程序文字变化、用户删除/撤销
均有可关联的 TSF 通知，通知可用性检查通过。稳定的最终 context/document 仍被
A/B 复用，不能作为字段缓存键；观察到的中间焦点边沿可用于保守作废在途请求，
不是跨焦点恢复字段记忆的稳定身份。尚未证明任意网页、通知与异步结果的竞态顺序、
密码隐私、生产请求 guard 接入或候选排序。下一步应先验证事件驱动的请求作废，
结果应用前仍重新核验当前快照；不得据此直接启用浏览器持久字段缓存或模型。

恢复：started=2026-09-23T16:31:52.3639453Z，
ended=2026-09-23T16:33:45.6018829Z，restored=true、error=null。
注册前后快照字节一致，现场注册恢复原安装 DLL，SHA-256 仍为
`4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
enabled marker=0，Edge process=0。此次收尾仅分析证据并更新本记录，没有修改产品
代码、重新构建、commit 或 push；此前准备阶段的 7/7 单测结果不充作本次现场测试。

## 下一项：Edge 延迟合成回包（session8，现场 NOT RUN）

范围：`alpha_input_fields.html?shadowProbe=1`，Edge 人工操作。仅诊断构建且
`context-events-probe.enabled` 与 `context-shadow-probe.enabled` 同时存在时可执行。
F8 发出合成请求，F9 显式模拟晚到的响应；没有工作线程、定时回包线程、模型、IPC
排序请求或候选写入。F8/F9 不创建写 edit session，以免实验自身产生 EndEdit 作废。
每次命令只读核验当前普通 scope；失败拒绝，绝不调用 GetText。

重要：该实验故意使用不变的**合成数值快照**，不使用页面标题或 COM 身份冒充真实
字段身份。这可隔离检验“回调是否使之前的 ticket 失效”，不能检验宿主正文重读、
生产字段身份与响应应用的原子性。日志明确记录 synthetic_only=true、body_read=false、
production_field_identity_verified=false。即使 accepted=true，也只是丢弃的模拟结果，
不会改变候选、文本或字段缓存。F9 是人工控制的延迟交付，不是实际后台计算完成通知。

| case | F8 后的动作 | 预期有效判定 |
| --- | --- | --- |
| 0 | 不操作，等待至少 2 秒后 F9 | 接受一次，证明不是一律拒绝 |
| 1 | 页面自动 A→B，停留 B | 拒绝旧请求 |
| 2 | 页面自动 A→B→A | 拒绝旧请求，即使回到同样内容/最终对象 |
| 3 | 页面自动光标到开头再回末尾 | 拒绝旧请求 |
| 4 | 页面自动清空再恢复固定文本 | 拒绝旧请求 |
| 5 | 用户 Backspace、Ctrl+Z，再 F9 | 有实际 input/长度变化证据后，拒绝旧请求 |
| 6 | 用户按 F8 两次，无其他编辑，再 F9 | 旧请求拒绝，最新请求接受 |

页面先准备固定 A/B、等待标题稳定提示后再按 F8；自动动作延后 400/800 ms。
每次 F8 后至少等待 2 秒，case6 按第二次 F8 后重新计时。原生请求截止时间 30 秒，
每实例最多 32 次发起尝试、最多保留 2 个模拟响应；超量即作废。过早 F9 只记录
too_early，不消费该 ticket。更换 case 不得沿用旧请求；重复交付 no_pending。

判定必须关联 DOM 的实际 F8/F9、动作/选区/长度时间戳、原生 armed/delivered sequence
及中间 TSF 事件。phase: 0 unused、1 armed、2 delivered、3 denied、4 too_early、
5 no_pending。没有 armed、超过 30 秒才回包、非普通 scope、门禁关闭、日志缺失或
正对照失败，都不能算作“正确捕获字段变化”。标题仍有传播滞后，不能只按标题编号
归因；本次应按时间和 sequence 检查。单个进程最多 128 条事件、64 条回包记录。

导出 `Downloads/ziliu-context-shadow.json` 仅含固定测试元数据，不导出正文或密码内容。
原生记录位于 `build/context-hosts-20260923/session8-edge-shadow/`。
复用已验证的有界注册/恢复流程，新增 shadow marker 随其他 marker 一并禁用；
在用户确认关闭 Edge 前不启动五分钟窗口。未现场执行前不得标 PASS。

准备验证（2026-09-25）：诊断 ON 的 Release TIP 构建通过，单独冻结于
`build/context-hosts-20260923/session8-edge-shadow/ZiliuTIP.dll`，SHA-256：
`1B0B819E8328B3E6CF1B8F759C4CDCF39BF4BB0FB5CB02E42272F5AE5CB0438F`。
随后恢复 `ZILIU_CONTEXT_METADATA_PROBE=OFF` / `ZILIU_ENABLE_RIME=OFF`，普通 TIP
及相关测试目标构建通过；core、IPC、request guard、event/shadow probe、privacy、commit caret、
startup key queue 共 7/7 CTest 通过（每项 timeout 30 秒）。这些不是 Edge 现场结果。
新增合成回包单测覆盖正对照、重复交付、最低等待时间、旧/新请求、焦点/编辑失效、30 秒截止、
双槽溢出、case 不匹配及标题解析边界。双请求的等待时间必须分别从各自 issued_at 计算，不能
以第一个请求已满两秒代替第二个请求的等待。恢复脚本仅语法验证通过，尚未执行注册切换。
测试页的假 DOM 验证覆盖 case 0–6、准备计时、控件冻结、过早 F9、自动焦点/选区/清空恢复、
长度变化元数据、双 F8、导出字段/上限及 pagehide 清理。最后增加仅 F8/F9 的浏览器默认动作
抑制并澄清“页面提示”，再通过语法与 case6 定向假 DOM 检查；Backspace/Ctrl+Z 不被抑制。
这些是假 DOM 测试，不是实际 Edge 键盘路由或 TSF 现场证据。主机原注册路径与安装 DLL hash
复核未变；session8 尚无 ready/result 或 enabled marker。现场仍为 NOT RUN。

## Edge 延迟合成回包：session8 现场结果（2026-09-25 JST）

用户确认关闭 Edge 后，于 `2026-09-25T07:58:12.5602976Z` 启动有界诊断；
用户完成后写入 finish.signal，于 `2026-09-25T08:01:31.5748426Z` 提前恢复。
本节更新上节准备状态：**受控的 F8/F9 合成回包场景 7/7 符合预期**，不是生产模型或
真实后台线程响应验收。未修改产品代码、启动模型、应用候选排序或执行浏览器自动化。

证据：
- 页面 `%USERPROFILE%\Downloads\ziliu-context-shadow.json`：13,635 bytes，68 条 DOM 记录；
  SHA-256 `9CEA4EA545EC7B48CA5684B404EF033A71C954D4251DB4C86D3E76607DAF28F9`。
- `build/context-hosts-20260923/session8-edge-shadow/context-shadow-27144-31392.jsonl`：16 条；
  SHA-256 `AD8A72BAA29C0E708BA5E0B61462A593B466EB1642DC66EEF4FCF846E5E9072B`。
- 同目录 `context-events-27144-31392.jsonl`：42 条；
  SHA-256 `26EE3665E948D2C02DE9662AD3373401DF30832B23DB1717F135A411340C4A6D`。

| case | DOM 动作证据 | 原生 sequence / 交付 age_ms | 结果 | 交付前 TSF 失效事件 record |
| --- | --- | --- | --- | --- |
| 0 | A 保持长度/光标 57，F8→F9 | 1 / 3738 | 接受 | 无 |
| 1 | A→B，两字段长度/光标均 57 | 2 / 2834 | 拒绝旧请求 | Focus 3、5 |
| 2 | A→B→A，最终长度/光标仍 57 | 3 / 2883 | 拒绝旧请求 | Focus 9、11、13、15 |
| 3 | 光标 57→0→57 | 4 / 2642 | 拒绝旧请求 | EndEdit 19、20（选区） |
| 4 | 程序清空/恢复，长度 57→0→57 | 5 / 3332 | 拒绝旧请求 | EndEdit 23–26（文字及选区） |
| 5 | Backspace/Ctrl+Z 键记录及 input 长度 57→56→57 | 6 / 12767 | 拒绝旧请求 | EndEdit 31、32、35、36 |
| 6 | 两次 F8，随后 F9，无中间编辑/焦点事件 | 7、8 / 4950、4133 | 旧拒绝、新接受 | 无 |

每个 case 均有 case-finished；DOM F8/F9 数量与原生 armed/delivered 一致，sequence 匹配。
对应键与原生结果时间戳差在 8 ms 内；这只是同次实验的关联，不是原子字段绑定或性能指标。
所有交付均在 2–30 秒有效区间内；没有 early-f8、premature-f9、denied、too_early、no_pending
或 BindFailure；日志未达到上限。所有原生记录 body_read=false；回包记录 ordinary_scope=true、
synthetic_only=true、production_field_identity_verified=false。
case5 的 Start record 29 是延迟输出的注册状态（identity_epoch=0），不是中途重新启动；
Checkpoint/Attach/Start 不作为编辑证据。拒绝场景均有请求创建后、交付前的焦点或编辑通知；
case0 与 case6 最新请求成功，排除了“一律拒绝”被误算成通过。

结论限定：本次 Edge 路径证明收到相关通知后，实际诊断 sink/core guard 会使旧合成 ticket
失效；回到同样长度、光标或 COM 对象不会复活旧请求。未读取正文，所以不凭长度恢复宣称逐字
相等；没有验证任意网页、漏通知、真实字段身份、生产快照重读、跨线程竞态或实际候选应用。
下一步需要受限地接入真实快照重新校验及请求绑定，仍先用影子结果、不改变排序；不得据此
开启跨焦点字段缓存或把固定合成身份用于生产。

收尾：result.json 为 restored=true、error=null；注册前后快照 SHA 相同，现场注册回到
`C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，原 DLL SHA-256 仍为
`4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
enabled marker=0、Edge process=0、恢复进程（PID 15252）=0。未提交或推送。

## 固定测试页前文重读 + 影子请求准备（session9，2026-09-25；现场结果见下节）

session8 的快照完全合成；本次只增加一个真实 TSF 读取否决条件，不把它升级为真实字段身份。
入口仍为诊断构建及 F8/F9，只允许 `alpha_input_fields.html?freshProbe=1` 的人工测试，
另外需要 `context-fresh-probe.enabled` 与已有 events/shadow marker 同时存在。
新标题为 `Ziliu CONTEXT FRESH [0–7]`；标题只是手动实验范围标签，不是可信 origin 或生产身份。
不读取任意网页、不启动模型、不改变候选顺序、不启用跨焦点缓存。

发起和交付各申请一次 `TF_ES_SYNC | TF_ES_READ`。只允许已确认普通 scope、非 interim 的
空选区；密码、private、未知 scope、非空选区及失败 API 均拒绝。最大临时 buffer 128 UTF-16，
只能接受移动距离、完整读取长度及内容都等于固定测试前文 A 的 57 UTF-16；随后清零 buffer，
不保留正文、hash、任意 codepoints。当前只验证这个固定前文，不是通用内容摘要比较。
读取前后检查前台进程、fixture 标记/标题、当前 focused context 及请求 guard revision；
revision 是请求状态变化序号，不是字段令牌。COM 查询期间的焦点/编辑/Stop 重入使其失效，
即使最后回到原对象亦不能接受。正式永久字段身份仍标 false，内部请求仍明确为 synthetic。
同线程一次性 read session 到期断开调用方引用；不回退异步读取，不缓存 edit cookie。
每进程最多 32 次读取申请；没有标记或超额时不读取。失效读取即使发生在过早 F9 也立即
作废旧 ticket，后续成功重读不能复活它。

| case | 准备/自动动作 | 预期 |
| --- | --- | --- |
| 0 | A 末尾不变 | 两次固定前文重读成功，接受 |
| 1 | F8 后 A→同内容 B | 重读仍匹配，但通知使旧请求失效 |
| 2 | F8 后 A→B→A | 重读仍匹配，旧请求仍失效 |
| 3 | F8 后光标留在开头 | F9 重读不满足固定前文，拒绝 |
| 4 | F8 后清空并保持空白 | F9 重读不满足固定前文，拒绝 |
| 5 | F8 前选择前五字符 | 非空选区，不读取正文，不创建请求；F9 no_pending |
| 6 | 两次 F8，再 F9 | 仅最新请求接受，读取本身不能误触发作废 |
| 7 | 同长度的固定前文 B | 字符实际不匹配，拒绝发起；F9 no_pending |

日志 `context-fresh-<pid>-<tid>.jsonl` 增加 fresh_read_required、fresh_read_ok、
request/session/selection/read HRESULT、prefix_count、body_read；不记录正文。
body_read 只表示本次是否调用 GetText；开头/空白可在 ShiftStart 校验时拒绝，不意味着 GetText
成功读出了空字符串。场景 5/7 的 denied/no_pending 是预期，不可与 0–4/6 混算。
导出为 `Downloads/ziliu-context-fresh.json`，仅固定动作、键、长度与选区元数据。
假 DOM 验证已覆盖新 case 0–7、准备计时/控件冻结、同长度不匹配、导出脱敏、pagehide 清理，
以及旧 shadow case3 光标往返保留；这不是浏览器现场验证。
下一次诊断仍须用户先关闭 Edge，再启动独立五分钟恢复脚本；当前未切换主机注册。

本步准备验证（2026-09-25）：诊断 ON 的 Release TIP 构建通过，冻结到
`build/context-hosts-20260923/session9-edge-fresh/ZiliuTIP.dll`，SHA-256
`D42D3B7BC01F3BD643E96C5DF0F8970E4E38BEEA8D05B540CA55D122A9271A49`。
恢复诊断 OFF / Rime OFF 后普通 TIP 及七个相关目标构建通过，CTest 7/7 通过。
读取单测覆盖所有 active-end 非空选区拒绝、密码/PIN/private/未知 scope、相同长度内容差异、
ShiftStart 长度异常、S_FALSE/不完整 S_OK/E_FAIL、读锁申请失败、读取前后各门禁、异线程/
重复/延迟 session、上下文和 DLL 引用平衡；guard 测试覆盖读取期间 revision 变化和
过早失败重读立即作废。Fake COM/假 DOM 不等于宿主现场验收，现场仍为 NOT RUN。
恢复脚本仅语法检查通过，没有启动；不提交、不推送、不改变已安装产品。

## session9 Edge 现场结果（2026-09-27）

限定结论：固定测试页的真实 TSF 前文重读 + 合成请求否决，8/8 场景符合预期。
本轮不是生产字段身份、任意输入框采集或真实模型异步回包验收；没有改变候选排序。
用户确认 Edge 关闭后启动五分钟恢复脚本，用户完成手动 F8/F9 并导出 JSON。
诊断窗口为 09:08:33.482–09:12:33.107 UTC；原始 deadline 为 09:13:33.611 UTC。

证据：`build/context-hosts-20260923/session9-edge-fresh/` 内 PID 41196 / TID 27280：

- `context-fresh-41196-27280.jsonl`：18 条，SHA-256
  `FDA7E89D006091650AF1930CF5DF78696BFAF9459B12918681234842F12D1FEB`。
- `context-events-41196-27280.jsonl`：32 条，SHA-256
  `8743C23E6F5F82D4C6C79D5C32CD053D9BE638A97A2D768FD3E9B396E9322225`。
- `%USERPROFILE%\Downloads\ziliu-context-fresh.json`：71 条 DOM 记录，8 个 case-finished，SHA-256
  `30D0EFED04D40D3759B00CCF7D77A876FB07F284E544BC5C530C78B5DF4E0866`。

每个 case 一次 F8/F9，唯 case6 两次 F8；逐条原生日志对应的 DOM 按键时间差为 0–6 ms。
DOM 的字段切换、选区、长度记录和原生顺序一致；未用标题单独认定字段身份。

| case | 实测 | 判定 |
| --- | --- | --- |
| 0 | 两次成功读取固定 57 UTF-16，sequence1 延迟 2947 ms 后接受 | PASS |
| 1 | A→B 后重读仍匹配，但 sequence2 被拒绝；中间存在 TSF 通知 | PASS |
| 2 | A→B→A 后重读匹配，sequence3 仍拒绝；往返通知均存在 | PASS |
| 3 | 光标留在 0，F9 fresh_read_ok=false，sequence4 拒绝 | PASS |
| 4 | 长度变 0，F9 fresh_read_ok=false，sequence5 拒绝 | PASS |
| 5 | 选区 0–5，F8 denied，F9 no_pending；两次均未调用 GetText | PASS |
| 6 | sequence7/8 的读取均匹配；F9 拒绝旧 7、接受新 8 | PASS |
| 7 | 实际 GetText 成功读取 57 UTF-16，但内容不匹配；F8 denied、F9 no_pending | PASS |

case3/4 在读取前的范围检查拒绝：session_hr=E_FAIL，read_hr=E_PENDING，
body_read=false；不得将 prefix_count=0 解读为成功读取空字符串。
case7 read_hr=S_OK、prefix_count=57、session_hr=E_ABORT、fresh_read_ok=false，
证明该固定夹具的内容检查不只是长度判断。case0/6 的正向接受排除了本轮“全部拒绝”的假通过。
全部 fresh 记录 synthetic_only=true、production_field_identity_verified=false。
event 日志全部 body_read=false；fresh 日志只记录读取状态/长度/HRESULT，不含正文或内容 hash。
DOM 导出仅 action/case/fieldId/keyCode/length/selectionStart/selectionEnd/utcMs。

收尾：result.json restored=true、error=null。注册前后快照 SHA-256 均为
`595E74E68DE090132FCE235F1CA6E953186C2BE901E841B5951EA007CA17E975`。
当前注册已恢复 `C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，原 DLL SHA-256 仍为
`4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
enabled marker=0、Edge process=0、watchdog PID40428=0。本轮收尾仅补证据文档，未修改产品代码、
未提交/推送；未重跑构建或 CTest，准备阶段的 7/7 不作为本轮新测试。
下一步仍需独立设计和验证不依赖固定文本/测试标题的请求快照来源及安全绑定；
本结果不授权启用生产排序、跨焦点缓存或用户输入记忆。

## session10：真实按键/鼠标的会话边界准备（2026-09-27，现场 NOT RUN）

本轮复查 session9 的原始 native/DOM 日志：case1 的 armed sequence2 到 delivered 之间，
native record3–6 包含 Focus/Attach；case2 对应 record9–16。两个区间没有 EndEdit，
场景标题没有在请求期间改变，交付重读仍匹配而旧请求被拒绝。因此这两个既有实验确有
焦点通知失效证据，不能把它们描述成只靠正文差异或标题变化拒绝。
document/context 14/9→13/1→14/9 是一次切换中的通知序列；不能将中间对象直接命名为
“B 的永久身份”，它也可能是清空焦点时的临时 document。此处不作这种映射。

尚缺普通鼠标、Tab/Shift+Tab 切框以及真实 IME composition 的事件模式。为补此缺口，
仅扩展现有 `tests/alpha_input_fields.html?sessionProbe=1`：

- 全程固定标题 `Ziliu CONTEXT EVENTS [0]`，不用场景标题变化区分输入框。
- 两个 textarea 初始前文均为固定 57 UTF-16；密码控件隐藏，不采集密码。
- 七步分别为 A 输入 n/Esc 预热、Tab 到 B、Shift+Tab 回 A、鼠标 B→A、
  A 输入 nihao/Esc、A Home/End/Backspace/Ctrl+Z、B 输入 nihao/Esc。
- 页面不自动 focus/blur，不模拟键盘。进度按钮鼠标按下 preventDefault，避免额外夺焦点。
- DOM 导出 `ziliu-context-session.json` 仅含事件、限定按键类别、长度、选区、
  与固定前文是否相同、composition 长度、时间戳；不含正文、composition data 或内容 hash。
- DOM 上限256，显式 dropped 计数；native 沿用128条上限。任一上限触及或日志缺失，
  不得声称完整事件覆盖。complete 仅是人工完成标志，不是 PASS。
- 只启用 events marker，不启用 prefix/shadow/fresh；不读取 TSF 正文、不发合成请求、
  不接模型、不改变候选排序。标题仍只是受限人工实验标签，不是安全 origin 或生产身份。

冻结目录：`build/context-hosts-20260923/session10-edge-session/`。
复用 session9 已构建 DLL，不修改/重编产品：
`D42D3B7BC01F3BD643E96C5DF0F8970E4E38BEEA8D05B540CA55D122A9271A49`。
冻结 HTML SHA256：`91B5934E01E55DCB8DB2E4C784E568CB3497BAF65D13E38D4EE16D98F4BEA32C`。
复用 session7 events-only 五分钟恢复脚本，SHA256：
`70B927DFA24100042FDA4089FAEAF945A84FEC5771935CEE520E0D6CCF9A48EF`。

准备检查：JavaScript 语法、假 DOM 七步推进、固定标题、无自动 focus、元数据导出、
256条上限/溢出、混合 query 拒绝、默认页 smoke 均通过；恢复脚本语法检查通过。
这些不是实际浏览器验收；没有新增 C++，未重跑构建或 CTest。
Computer Use 初始化/list_apps 成功，但浏览器输入能力尚未验证。Edge 文件版本154.0.4258.37，
现场检查 Edge 进程0；原安装注册仍为 `C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，
DLL hash仍为 `4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
没有启用 marker，没有运行恢复脚本，没有切换主机注册；等待本次明确关闭确认后才启动。

现场验收必须把 DOM 每次焦点转换与 native 焦点序列对应，同时单独统计同框 composition
引起的 EndEdit，不以“收到过通知”代替完整覆盖；compositionstart 缺失不能算真实 IME 测试。
本步即使通过，也不证明任意网页、contenteditable、异步回包、真实前文绑定或其他宿主。

### session10 权限预检（2026-09-27 10:13:57 UTC）

用户本次确认 Edge 已关闭后，以隐藏 Windows PowerShell 5.1 启动原恢复脚本。
PID22660 在可写 OpenSubKey 时返回 `Requested registry access is not allowed.`，
result.changed=false；尚未写注册、创建 marker 或设置 deadline，脚本已退出。
失败结果另存为 `precheck-permission-failed.json`，不算一次宿主测试或 PASS。
收尾只读检查：原安装注册与 DLL SHA256 保持上述值，enabled marker=0、Edge=0、
PID22660已退出、ready.json不存在。本次阻断是当前进程的 HKLM 写权限，不是 CUA 输入失败。
不自行提权、不修改权限或安全策略；等待用户管理员运行同一个已审核脚本。

### session10 现场结果：PARTIAL / INCONCLUSIVE（2026-09-27）

用户管理员启动成功：10:15:02.458–10:20:02.748 UTC；deadline为10:20:02.559。
Edge控制工具返回 `Browser is not available: edge`，用户完成页面操作并导出。
用户没有 End 键，按聊天中的 Ctrl+方向键替代操作。探针对这些键只记为 other，
但选区记录显示实际移动至0及57；不能从 other 反推某个具体键。

原始证据保留于session10目录：

- `context-events-37088-15204.jsonl`：128条，SHA256
  `D02508A68D3B3B9BCB5FA56255D1A5F43E635A54C42794CCE04FB153B3574238`。
- Downloads的`ziliu-context-session.json`已原样复制为`dom-session.json`：183条，
  SHA256 `2B7E9F75B86E3ED4677080CBF2FCF035C9F757D1B4DF0A1A99ACA95E5593D858`。
  complete=true、dropped=0、constantTitle=true，两个字段最终均等于固定前文，空选区57。

有证据的结论：

- Tab：DOM key/blur=1790504304349，B focus=1790504305572；native record71–78
  记录相应Focus/Attach序列，最后回到document14/context9。
- Shift+Tab：DOM key/blur=1790504325952，A focus=1790504327455；native record114–121
  记录相应Focus/Attach序列，最后也回到document14/context9。
- 两次均是相同固定文字及末尾光标，页面标题不变。由此支持本次普通键盘切框可见
  TSF会话转换，不能把最后同一COM对象误作未切换；不提供永久字段ID或生产身份保证。
- 第0步的多次光标移动有DOM选区变化及native EndEdit对应。

未通过完整验收的原因（测试设计问题，不归责用户）：

- native在record127、10:18:50.287 UTC达到128条上限，已早于第3步鼠标切换。
  其中80条为Checkpoint，24条EndEdit、12条Focus、11条Attach、1条Start。
  重复Checkpoint消耗了预算；鼠标切框、第5步删除/撤销及后续输入的native证据不完整。
  不能把缺记录解释为宿主没有发事件。上限应继续有界，但需要给关键事件保留容量，
  而不是让用户原样重跑。
- DOM没有compositionstart/update/end；第4步只有step-ready/finished。
  进一步源码检查发现 `TextService::ApplyCompositionEdit`（约2017–2019行）明确把
  preedit保留在候选窗，仅提交时改宿主正文，没有为此创建宿主inline composition。
  因此此前“DOM compositionstart缺失即不能证明真实IME测试”的要求不能作为此实现的
  正向成功判据，也不能据此认定用户没有输入。需要TIP自身有界、无正文的已消费按键/
  preedit状态证据；本轮日志不足以证明具体nihao输入序列。

总体PARTIAL/INCONCLUSIVE，不标7/7，不接模型或排序。已完成的Tab/Shift+Tab证据保留，
后续应仅补缺失场景并先修正上述采集问题，不重复所有人工步骤。

收尾：result.restored=true、error=null；原注册恢复安装路径，DLL SHA256仍为
`4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`；
注册前后快照SHA256均为`595E74E68DE090132FCE235F1CA6E953186C2BE901E841B5951EA007CA17E975`。
enabled marker=0、Edge=0、精确session10恢复脚本进程=0。
本次只核验现场结果并补记录，没有修改产品代码、构建、提交或推送。

### session11：只补缺失场景（2026-09-27，现场 NOT RUN）

用户授权修正诊断后，本轮仅修改诊断 trace、诊断编译分支、对应单测及既有 HTML：

- `context_event_trace.h` 不再把成功 Checkpoint 写入日志/占用128条事件预算；失败检查和真实
  Focus/Attach/EndEdit 等仍记录。Checkpoint 的执行、重绑定与请求失效逻辑完全不变。
- 新的独立 `context-key-state-probe.enabled` opt-in，仅在原 Edge/前台固定测试标题门禁下生效，
  与 shadow/fresh 互斥。最多32条 key-state；仅记录字母/取消/退格类别、已消费、编辑成功、
  preedit UTF-16 长度、候选数量、PID/TID和时间；不记录实际字母、拼音、候选正文或地址。
- `ApplyKeyResponse` 只在诊断编译打开、调用前后普通隐私级别/当前 key context/焦点一致、
  Broker consumed 且同步编辑成功后写上述状态。不额外读取宿主正文，不修改产品输入行为。
  普通版本不包含该 hook。记录说明实际响应已处理，不证明截图、特定拼音正文或生产字段身份。
- HTML `?sessionProbe=1&sessionFollowup=1` 只补四步：鼠标 A→B→A、A 输入 nihao/Esc、
  A 光标移动和删除/撤销、鼠标 B 后 nihao/Esc。页面不自动 focus 或输入；标题固定。
  用 Ctrl+A 后松开再按左右方向键代替 Home/End，不再要求反复 Ctrl+方向键。
  记录 pointerdown 和限定操作类别，导出 `ziliu-context-session-followup.json`。
  DOM composition 不再作为必须出现的成功条件。完整性仍需人工对齐 DOM/native 时间线；
  任一 native=128、key-state=32、DOM dropped>0 或证据缺失均不得认证完整通过。

验证：诊断 ON / Rime OFF Release TIP 与8个相关测试目标构建通过，CTest 8/8；
随后恢复诊断 OFF，普通 TIP 再构建通过，同组 CTest 8/8。单测新增1000次成功检查过滤、
失败检查/真实事件保留、键类别白名单及无 opt-in 拒绝；现有 guard/重入/隐私测试保留。
HTML 语法、假DOM四步流程/导出/固定标题/无自动focus/模式互斥检查通过；中文提示更新后重新语法检查。
CodeGraph sync 和 git diff --check 通过。上述不等同于真实 Edge 现场验收。

冻结于 `build/context-hosts-20260923/session11-edge-followup/`：

| 文件 | SHA-256 |
| --- | --- |
| ZiliuTIP.dll | `30B2A0C2BF474A0D2EEB6CBE662C3671892F744F21001904E75E4677B1E7576D` |
| alpha_input_fields.html | `B4390F0DC3BE968EA3ADB822B9282D7D3CEA1A8B77642AF5C0C56CDA53202DB0` |
| switch-and-restore.ps1 | `3F6D9A60AE687BC3F3FC18A83360277BFE0B201B9B68D417336E3E5A2F1DB8FC` |

恢复脚本沿用session10五分钟/finish.signal路径，只增加key-state opt-in及清理、拒绝混合marker。
仅完成语法检查，没有启动；ready/result尚未生成，enabled marker=0。
主机注册仍指向已安装 alpha.1，Edge进程=0。本轮未修改主机注册/安装、未启动GUI/VM、未提交/推送。
下一步须当前明确 Edge-closed 确认，再使用既有管理员启动路径（此前当前进程HKLM写权限被拒绝）。
只补上述缺失场景，保留session10 Tab/Shift+Tab证据；不得把长度/类别日志称为确切nihao字符证据。

### session11 现场结果：四个补测场景证据通过（2026-09-27）

限定结论：固定 Edge 本地页面上的鼠标切框、真实 TIP 输入/取消、光标移动及删除/撤销
均有可对齐的原生事件证据。不是任意输入框身份、生产异步回包、模型排序或跨应用验收。
用户关闭 Edge 后，通过既有管理员脚本启动；注册写权限预检被拒绝的普通进程没有执行写入。
窗口为10:31:09.969—10:33:23.509 UTC；原deadline10:36:10.073。
用户完成并关闭Edge后，写入既有finish.signal提前触发正常恢复，未直接写注册表或终止脚本。

原始数据保存在 `build/context-hosts-20260923/session11-edge-followup/`：

| 文件 | 数量 / SHA-256 |
| --- | --- |
| context-events-42056-31132.jsonl | 49条；`CB154556B89CB9E26350D2C7431FF21D3D975A018708CA2ACD826138AE6925CB` |
| context-key-state-42056-31132.jsonl | 12条；`11010B83F2FFDB8C9532750A431366F290685D09F502374A76FB2D41F0421EEC` |
| dom-session-followup.json | Downloads原件的原样复制，60条；`1C04AD6AFE73B0A131F25794CBCB4A413B9715097C6005D79CFDF8BB7F21E225` |

DOM complete=true、dropped=0、sessionFollowup=true、constantTitle=true；最终两个字段均57 UTF-16，
空选区位于57。Native为Start1、Focus9、Attach9、EndEdit30，无Checkpoint占用，未触及128上限；
key-state未触及32上限。所有本轮原生记录body_read=false。

| 补测 | 实际证据 | 判定 |
| --- | --- | --- |
| 鼠标A→B→A | B DOM focus=1790505103512，对应native7—10（+1至3ms）；A focus=1790505113752，对应13—16（0至2ms） | PASS：切框通知可见 |
| A实际输入/取消 | 阶段1内key-state0—5，五次字母类别consumed/edit_ok=true，preedit长度1/2/4/5/6，候选数7；Escape后长度/候选数0；native19—24为EndEdit | PASS：TIP响应和状态更新可见 |
| A光标/删除/撤销 | 光标57→选区→0→选区→57有native25—28；deleteContentBackward=1790505144996，长度57→56，对应native29/30；historyUndo=1790505146421恢复57且matchesFixed=true，对应31/32 | PASS：编辑与撤销通知可见 |
| B实际输入/取消 | B DOM focus=1790505151949，对应native33—36；阶段3内key-state6—11再次五个字母类别和Escape，长度序列相同；native39—44为EndEdit | PASS：切框后TIP响应可见 |

两个字段都最终使用document14/context9；中间13/1不被命名为永久字段身份。
有焦点转换通知，不等于可以将COM对象直接当跨会话字段ID。
字母类别和长度日志不包含确切字母，不能单凭它们证明字符串必然是nihao；长度6也不反推出
具体分隔符。此处只验收计划输入期间确实发生了五次TIP字母响应及取消。
DOM缺少composition事件与候选窗内preedit实现一致，不再要求宿主inline composition。
上述12次输入/取消均伴随selection_changed的EndEdit，说明“同框打字也会触发失效通知”，
后续请求生命周期应在当前输入处理完成后取得新快照，不能保留旧请求或用这些通知推断必然换框。

收尾：result.restored=true、error=null；注册前后快照SHA256均为
`595E74E68DE090132FCE235F1CA6E953186C2BE901E841B5951EA007CA17E975`。
实际注册恢复`C:\Program Files\Ziliu\0.1.0-alpha.1\ZiliuTIP.dll`，安装DLL SHA256仍为
`4F3B8DEB4DA72C520D737F386528D50A4F6F625E550030A0D3A26F87CFC78757`。
enabled marker=0、Edge进程=0、精确session11恢复脚本进程=0。
本轮仅收取/核验证据、触发既有正常恢复并更新本文；没有产品代码修改、构建、提交或推送。
准备阶段的8/8单测不作为本轮新执行测试。下一步是设计并验证不依赖测试标题/固定文本的
当前会话快照来源与返回前复核；尚未授权在生产接入模型、排序或跨焦点缓存。

### UIA 焦点元数据：现场准备完成，尚未采集（2026-09-28）

下一待验证事实是：Edge复用TSF context时，UIA焦点元素在测试页的A→B→A切换中是否可区分。
这只是可行性观测，不直接产生生产字段身份或上下文读取许可。不重做session11，不替换TIP。

在既有、默认不构建也不打包的 `ziliu_alpha_input_scope_host` 中加入显式模式：

```text
ziliu_alpha_input_scope_host.exe --uia-focus-probe --output <absolute-new-json-path>
```

- 独立MTA入口，不创建RichEdit窗口、不调用输入、focus、Invoke/Value/Text等操作、不注册TIP。
- 最多120次、500ms采样间隔，60秒采样窗口。UIA2连接/事务超时250ms；落后计划超过界限停止。
  现场启动仍须以隐藏的精确子进程加75秒外部等待上限兜底，超时只终止本次子进程；
  不宣称COM初始化/文件刷新完全由内部60秒窗口硬限制。
- 只在前台caption符合已有测试页固定标题及Edge后缀、进程路径为标准安装Edge时查询UIA。
  该标题是人工夹具的采样标签，不是URL证明或产品身份。不得用于普通网页授权。
- 只对与前台Edge PID完全一致、非密码、Edit、可聚焦且有键盘焦点的元素记录最多32项RuntimeId；
  PID不一致直接记录阻断，不推测renderer身份。读取后重新核对焦点元素与前台窗口；外来PID脱敏。
- 输出仅元数据、HRESULT及时间；无Name/Value/Text/正文/正文hash、截图或完整可访问性树。
  `bodyRead=false`、`productionFieldIdentityVerified=false`固定写入结果。
- 文件使用CREATE_NEW，最多256KiB，逐条刷新；相对路径/混合参数拒绝，不覆盖既有文件。
  超时或输出中断必须保留不完整证据，不得当成通过。采集退出0也只代表完成且至少一项可读，
  不是A/B区分或生产字段隔离已通过。

Release构建通过；`--uia-probe-self-test`只检查标题匹配与元数据序列化，不初始化COM或访问窗口。
该自检、相对路径拒绝、已有输出拒绝、混合参数拒绝均通过，返回码分别0/2/2/2；
使用EXE本身作为“已存在输出”负例并比对前后SHA，确认未被覆盖。

当前待测EXE：`build/context-probe-fixture/bin/Release/ziliu_alpha_input_scope_host.exe`；
SHA256 `8ac9e0b901e8515ed73ede8531ab77aba061095e7789ba83dcb0b01faef6abb8`。
现有HTML未修改：`tests/alpha_input_fields.html`，SHA256
`b4390f0dc3be968ea3adb822b9282d7d3cea1a8b77642af5c0c56cda53202db0`。
使用默认页面、无query参数，标题不会按字段变动；不需输入个人文字。

尚未启动采集、浏览器或GUI操作；需用户先在Edge打开该本地页面并准备切换两个ordinary输入框。
之后只启动本次隐藏只读采集器，由用户点击A→B→A、各停留数秒；结果由Codex读取，无须用户搬运。
判定需区分可读失败/PID不符、A与B标识是否不同、回到A是否一致及前台稳定性；
即使通过，也不证明RuntimeId永不复用、不证明UIA与TSF的原子对应、更不启用模型排序。

### UIA 首次现场采集：BLOCKED，尚未读取焦点元素（2026-09-28）

用户确认页面已打开后，以隐藏进程 PID 8896 运行上述固定 EXE；外部等待上限75秒。
进程正常结束，退出码1，无须终止；结果文件为
`build/context-hosts-20260923/uia-focus-20260928-41803f32b79e4aea996a514fa30ffef1.json`，
60077字节，SHA256 `cd428a6cc12b400248e1e05debc93e8053f40928048caa71418d44b55a7b43a1`。

- terminalStatus=sample_limit，sampleCount=120，capturedCount=0；采样起点覆盖0至59516ms。
- 120条全部为foreground_not_fixture，RuntimeId均为空；未进入GetFocusedElement读取。
- bodyRead=false，productionFieldIdentityVerified=false。不能据此判断UIA不支持输入框区分。
- 只读源码核对：HTML默认标题与采集器常量一致；带旧诊断query参数的页面会改变标题。
  采集器不记录实际窗口标题，因此本次证据不能确定是页面模式、Edge标题后缀还是前台窗口不符。
  不得把任何一种解释写成已确认原因，也不应放宽门禁后原样重试。
- 下一步需核对用户当前测试页的地址和标签标题，再决定是否需要修正测试准备或匹配规则。
  本轮未修改产品代码、TIP注册、浏览器设置或候选排序，未部署、构建或提交。

### UIA 标题匹配缺陷确认与修正（2026-09-28）

用户说明首轮尚未来得及点击，因此首轮不算完成A/B/A测试。收到明确“开始”后，
第二轮延迟30秒再采集60秒，仍120条foreground_not_fixture、0条captured，退出1。
文件 `build/context-hosts-20260923/uia-focus-retry-3dc56ad1a6f84b39bc46067e579dc1f0.json`，
60077字节，SHA256 `bbd55491e4e7699819280f00d670b8f826fba94b35fda97477325bce6c447410`。
没有读取UIA焦点元素；没有据此判定输入框区分能力失败。

用户截图显示正确本地HTML、无query、正确页面标题。随后只读进程检查确认Edge PID55304和
诊断shell都位于Session1，Edge主窗口实际标题为
`Ziliu TEST ONLY - local input fields - 個人 - Microsoft\u200B Edge`（此处转义展示）。
字符检查确认U+200B。旧匹配器只接受无零宽字符的Edge后缀，因此该实际标题必然被拒绝。
这证明了标题兼容性缺陷；不反推历史每个采样时刻的前台窗口，也不以Session1证明桌面访问完全正常。

仅修改 `tests/alpha_input_scope_host.cpp`：额外接受这个精确后缀，保留原测试标题、
profile长度/控制字符限制和Edge映像路径验证，不做全局零宽字符删除、不放宽任意页面。
纯自测增加该后缀的有/无profile正例，以及无关标题、正文中零宽字符、U+200C替代、
尾随文本负例。Release手动目标构建通过；自测0、相对路径拒绝2、已有文件拒绝2、
混合参数拒绝2均符合预期，EXE未被负例覆盖。CodeGraph sync完成。
新EXE SHA256 `9b212d655179c1888d830ebd6e11db0020d00fea3c540bfb5af01a5beb7b3ed1`。
尚未使用新EXE再次现场采集；UIA字段区分验收仍PENDING。未修改产品/注册/部署/排序。

### UIA A/B/A现场观察通过，非生产身份验收（2026-09-28）

用户明确“开始”后，使用上述新EXE，延迟30秒准备，再进行60秒采样。
隐藏采集PID47548，正常退出0，无强制终止。产物
`build/context-hosts-20260923/uia-focus-fixed-10e0596c7bf844bdbb729f1f9df28d0c.json`，
61652字节，SHA256 `3be842cb80c7c6576eca60085ad5b8518c26f429e353c04b6f7aa6c08b877c5c`。
terminalStatus=sample_limit，sampleCount=120，capturedCount=119。

| 采样起点相对时间 | 数量 | 状态 / RuntimeId |
| --- | --- | --- |
| 0ms | 1 | not_edit_control，controlType=50033，无RuntimeId |
| 500–16516ms | 33 | captured，`[42,3938346,4,6,1,4]` |
| 17016–27000ms | 21 | captured，`[42,3938346,4,6,1,31]` |
| 27500–59516ms | 65 | captured，`[42,3938346,4,6,1,4]` |

119条captured均foregroundStable=true，foregroundPid=elementPid=56832；
记录的焦点/元数据/RuntimeId HRESULT均S_OK，Edit、非密码、可聚焦且当前拥有焦点。
第一条非Edit被正确排除。两个稳定不同标识出现后返回原标识，与人工协议A→B→A一致。
采集器未读取Name/Value/Text，也没有DOM事件对应记录，因此这里只确认有序元素标识观察，
不把普通字段标签与标识的对应关系声称为独立机器证明。

本轮结论：当前测试页、当前浏览器会话内，UIA可读取并区分两个焦点元素，返回原元素时
标识一致。bodyRead=false、productionFieldIdentityVerified=false继续保持。
没有证明RuntimeId跨刷新/导航/节点销毁/进程重启不复用，没有UIA与TSF原子绑定证明，
也没有生产异步回包与候选应用边界证明；不得据此启用模型、跨焦点缓存或持久化记忆。
现场采集结束，未改TIP注册、浏览器设置或生产代码，未部署、构建、提交或推送。
下一步仅可把这一证据用于设计有生命周期限制、失败即拒绝的身份候选验证，
不能将RuntimeId直接作为永久输入框ID；刷新/重建与TSF关联仍需独立验收。

### UIA 生命周期补测准备：产品接入仍关闭（2026-09-28）

查核官方契约：Microsoft `IUIAutomationElement::GetRuntimeId` 说明标识可能随时间复用，
应作为不透明值仅用于比较，不能解析内部整数或据单次A/B/A推断永久身份。
来源：https://learn.microsoft.com/en-us/windows/win32/api/uiautomationclient/nf-uiautomationclient-iuiautomationelement-getruntimeid
官方线程指南要求相关UIA调用在不拥有窗口的独立MTA线程处理，并处理元素失效；
现有独立采集器可作为诊断，不应把跨进程UIA等待搬入TIP按键/UI线程。
来源：https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-threading

本轮读取并复核现有 `ContextRequestGuard`、`ContextResponseBinding` 和TSF事件探针：

- guard已区分不透明生命周期token、field_epoch、请求generation；Observe/Invalidate使旧ticket失效。
  字段A→B→A即使数值恢复也不恢复旧ticket；这是调用者正确提供证据/通知条件下的纯逻辑保证。
- response binding核对新鲜引擎状态，但明确不提供字段身份，也不锁定IPC返回至候选发布间隙。
- TSF探针在焦点/重绑定/编辑等事件上使请求失效；同一COM context不能升级成网页字段身份。
- 500ms UIA采样可能漏掉更快的切换；时间戳邻近、相同PID、前后两次标识相同都不是原子绑定证明。
  本次不设置production identity_verified，不启用模型或跨焦点记忆；普通输入与学习行为不变。

重新构建现有Release目标并运行：
`ctest --test-dir build/context-probe-fixture -C Release -R "^ziliu_(context_request_guard|context_prefix_binding|tsf_context_event_probe)_tests$" --output-on-failure`
结果3/3 PASS，0.03秒；只证明现有确定性边界，不能替代UIA/TSF现场集成。
下一人工补测仅收集A/B/A、同DOM id节点替换、页面刷新后的事件与RuntimeId；
无论新标识是否不同，都不得推断长期不复用或恢复旧上下文的权限。

生命周期测试页现已准备完成（尚未现场运行）：
`tests/alpha_input_fields.html?uiaLifecycleProbe=1`，必须为本地file页面、单一该query值，
与任何旧probe参数组合或重复参数均拒绝。HTML SHA256
`e1a92d2742112bf3257326d477821544394be16bd48383d25d9a66d8c17c520e`。
原生采集器不变，SHA256仍为
`9b212d655179c1888d830ebd6e11db0020d00fea3c540bfb5af01a5beb7b3ed1`。

- 新模式保持固定标题，仅显示普通A/B字段；显式display:none防止原label样式覆盖hidden。
- 仅用户点击“开始 / 重置”后记录；重建A保持同DOM id/type但新节点空值，不自动focus或输入。
- 专用sessionStorage仅存元数据；run/document token仅为fixture关联标签，不是生产身份或安全能力。
  上限128、dropped显式记录；保存的事件恢复时只保留已验证的元数据字段并规范化时间戳。
- 只接受同标签页真实reload的一次续接；其他访问/第二次刷新需显式reset，不静默混合。
  存储失败标记跨后续成功写入和reload保留，导出manualResult=FAIL；正常也仅not-evaluated，不自动PASS。
- 导出名 `ziliu-uia-lifecycle-metadata.json`，包含DOM事件UTC、字段A/B、节点generation与文档token，
  不含value、正文、按键、内容hash；没有原生RuntimeId，需后续与采样时间段对应。
- 工作代理完成嵌入JS语法和mock-DOM验证：参数隔离、固定标题、无自动focus、重建generation、
  reload保留/reset、数量上限/丢弃、损坏/不可用存储、去除额外存储正文；最终补充8项断言
  覆盖密码/PIN实际样式隐藏及失败→成功保存→reload→导出FAIL。主代理复核关键分支与SHA。
  `git diff --check -- tests/alpha_input_fields.html`通过，CodeGraph sync完成。
  mock不等于真实Edge布局、sessionStorage或UIA验收。

下一人工动作：先在Edge打开专用URL并确认就绪，不提前开始计时。获得明确就绪后，
延迟30秒启动现有60秒隐藏采集；人工点击开始/reset、A→B→A（每处约3秒）、替换A、
新A（约3秒）、浏览器刷新、A（约3秒），最后导出JSON，Codex从Downloads读取。
对照只接受完整未丢失事件、无存储错误、同一run的两个文档token，以及采集窗口内稳定有效样本。
任何缺失保留为INCONCLUSIVE，不放宽门禁、不启用生产身份或模型。
本轮仅修改测试HTML和本文；没有注册、部署、产品源代码修改、提交或推送。

### UIA 生命周期现场结果：观察闭环成立，非生产身份验收（2026-09-28）

用户确认已打开专用页面后，30秒准备、60秒采集。隐藏采集PID54640正常退出0，
terminalStatus=sample_limit；120条采样中68条captured、52条not_edit_control。
后者包含开始/替换/刷新等非编辑焦点，未作为输入框样本接纳。
68条有效样本均同一Edge/element PID53772、foregroundStable=true、非密码Edit、
可聚焦且当前有焦点，所有已记录HRESULT均S_OK；未读取正文或改变主机TIP。

冻结文件（原Downloads文件保留，使用不覆盖复制）：

- 原生：`build/context-hosts-20260923/uia-lifecycle-e1cd01f01f83420ebb8ee93d459e8dea.json`，
  SHA256 `8c2d2a317af9766e671144f44e27f8206173dfc257cc4d92391cb69c95ddcd43`。
- DOM：`build/context-hosts-20260923/uia-lifecycle-e1cd01f01f83420ebb8ee93d459e8dea-dom.json`，
  原文件 `%USERPROFILE%/Downloads/ziliu-uia-lifecycle-metadata.json`，2991字节，
  SHA256 `1c7477c4693b7d7d2677c1b5597e413718943eda4703c15a3af05a94c5349fc6`。

DOM记录14条，dropped=0、hadStorageError=false、storageError=null、refreshCount=1，
replacedA=true；同一runToken下记录旧文档与刷新后的新documentToken。
manualResult=not-evaluated是页面默认值，不是自动PASS。
按DOM focus至blur/pagehide区间剔除两端250ms附近样本后，结果如下。
这250ms只是保守分析边界，不是已测定的跨API时间误差或生产常量。

| DOM阶段 | 对应完整不透明RuntimeId | 区间内保守样本数 |
| --- | --- | --- |
| 原文档A，generation1 | `[42,12720388,4,27,8,15]` | 13 |
| B，generation1 | `[42,12720388,4,27,8,34]` | 10 |
| 返回原A，generation1 | `[42,12720388,4,27,8,15]` | 21 |
| 同DOM id重建A，generation2 | `[42,12720388,4,27,8,132]` | 19 |
| 刷新后新文档A，generation1 | `[42,3741684,4,27,9,166]` | 2 |

DOM替换时间15:55:18.212 UTC、pagehide15:55:38.650、刷新后page-load15:55:38.672；
新文档A focus15:55:42.482，原生样本15:55:42.754和15:55:43.250。
因此刷新后的新标识确有两条一致观察，但仅覆盖约0.5秒，不能报告为数秒/长期稳定性验证。
五个阶段均有时间对应的稳定样本，返回原A保持标识，重建和刷新各出现不同标识。
本次没有观察到RuntimeId复用；不等于证明它永不复用。

本轮只通过本地fixture生命周期现象的观察与时间对应，不是生产同框身份或旧请求取消验收。
DOM标签来自测试页、UIA来自独立采集器，两者仍非原子绑定；没有同时采集TSF生命周期。
productionFieldIdentityVerified=false仍成立，模型/生产排序未启用。
后续需单独验证UIA与TSF的关联及快速切换、晚到结果拒绝；不要求用户重做已覆盖动作。
本轮仅收集/冻结证据并更新本文，未修改产品代码、注册、部署、提交或推送。
