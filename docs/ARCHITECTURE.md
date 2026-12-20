# 字流架构

[← 项目首页](../README.md) · [开发指南](DEVELOPMENT.md) · [原生技术栈决策](adr/0001-native-windows-stack.md)

字流把宿主内的输入服务与输入引擎分开：应用进程中的 TIP 处理 TSF 交互，独立 Broker 承载 librime 与用户词库，设置程序在用户打开时运行。

![字流常规输入的数据流与进程边界](assets/architecture.svg)

## 模块入口

| 模块 | 职责 | 源码 |
| --- | --- | --- |
| Core | 组合态、引擎接口、配置、主题与 IPC 编解码 | [`src/core`](../src/core) |
| TSF | COM 生命周期、按键、编辑会话、组合与提交 | [`src/tsf`](../src/tsf) |
| Candidate UI | Win32 窗口、Direct2D / DirectWrite 呈现与定位 | [`src/ui`](../src/ui) |
| IPC | 版本化本机命名管道的客户端与服务端 | [`src/ipc`](../src/ipc) |
| Broker | 会话管理、librime 适配、用户词库及资源请求 | [`src/broker`](../src/broker) |
| Settings | WinUI 3 设置、主题预览与部分 SSF 导入 | [`src/settings`](../src/settings) |
| Data overlay | 固定雾凇版本之上的首方定制 | [`data/ziliu`](../data/ziliu) |

WinUI 3 设置工程为 `ZiliuSettings.vcxproj`，与 CMake 中的基础设置目标分别构建。

## 输入与数据边界

1. TSF 输入服务检查模式与宿主状态，在编辑会话中处理组合和提交。
2. 本机命名管道向 Broker 发送输入操作，返回组合串、候选与设置等状态。
3. Broker 通过首方适配层使用 librime；雾凇系统数据只读，用户学习写入本地用户数据。
4. 原生候选栏呈现结果；设置程序保存本地配置和主题，供输入服务与 Broker 读取。

管道以当前用户 SID 限制访问。TIP 不承载大型模型或用户数据库；数据库写入由 Broker 管理。开发机缺少 Rime 时可以使用 Stub，发行测试包则要求完整且经过校验的真实运行时和数据。

程序与只读词库位于安装目录；用户设置、主题和 Rime 用户数据位于 `%LocalAppData%/Ziliu`。卸载保留这些用户数据。当前发布代码不包含云同步、在线候选或遥测模块；这些边界仍需结合实现与具体宿主验收评估，不能当成对任意应用隐私行为的保证。

## 源码版新增的数据边界

- 字流定制通过 overlay 文件实现，不改写上游词库。用户目录中的 overlay 只在用户没改过时随安装包更新，改过的永不覆盖。
- 选词日志（`usage_log`，默认开）：Broker 只为普通会话记录输入轨迹（逐键、候选、上屏，以及上屏后用退格
  删掉的、由字流打出的字），含前文长度但不含输入框原有文字；
  用 DPAPI 加密后存放在只允许当前用户和 SYSTEM 访问的 `%LocalAppData%\Ziliu\UsageLog`，
  保留 6 个月。`ZiliuUsageStats.exe` 按需生成不含句子的月度统计，写入本机 Google Drive
  同步文件夹；字流程序本身不联网。见 [选词日志、统计与评测](USAGE-LOG.md)。
- 每月更新（`ZiliuUpdate.exe`，计划任务 “Ziliu Monthly Update”）：本机重训言泉短词排序的个人增量、
  拾取 Drive 里的用户词库补丁（纯数据），新旧版本对比验证通过后暂存；Broker 在用户空闲时停宿主换文件，
  保留上一版可回滚。见 [每月自动更新](MONTHLY-UPDATE.md)。
- 隐私分级：密码/PIN 输入范围和 TSF 禁用的上下文完全绕过输入法；声明 `IS_PRIVATE` 的输入框
  以及设置“高级 > 隐私程序”中列出的程序（`private_processes`，按文件名、不区分大小写）属于
  受限：照常输入，但不学习、不读前文；其余输入框（包括没有声明输入范围的）为普通。
- 输入框前文（协议 v13 `kSetLeftContext`）：仅当输入框被判定为普通输入范围、且即将开始新
  组合时，TIP 在本次按键的编辑会话内读取光标前最多 64 个 UTF-16 单位，只经当前用户的
  Broker 管道交给引擎。受限/禁用输入框从不读取；Broker 对受限会话也会丢弃前文；TIP 与
  Broker 都不记录或保存这段文字。Rime 后端忽略前文。
- 上屏后的退格（协议 v14 `kReportEdit`）：只在普通输入框、日志开启时，TIP 旁观但不吞掉退格键，读取光标前
  文字与自己刚上屏的内容在本地比对，只上报字流自己打出的字。见 [选词日志](USAGE-LOG.md)。

## 言泉原生后端（实验）

开启 `ZILIU_ENABLE_CASSOTIS` 时，实验 Broker 通过子进程独占的输入输出管道接入
`ZiliuCassotisHost.exe`，不启动言泉官方托盘或输入法进程。主机进程内的字流 TSF
和候选窗接口不变，完整候选次序由言泉产生，字流不做二次排序。目标后端不需要 WSL；本机 WSL 仅用于
运行未修改的上游参考版。

- 普通输入框与受限输入框各用一个宿主子进程：受限宿主不带用户词库，不学习、不收前文，
  空闲 60 秒后回收；普通宿主使用 `%LocalAppData%\Ziliu\Cassotis\user.db`。
- 宿主异常退出或通信失败时在后台按退避重启；旧会话由 Broker 丢弃，TIP 在新会话就绪前
  缓冲按键（最多 30 秒）。
- 每个宿主维护一个从不复用的词典代次，供 `DictionaryEpoch` 使用。

接入边界与验收范围见 [言泉接入](CASSOTIS.md)。

## 失败与验证

输入服务应在 Broker 或编辑会话不可用时结束当前组合并安全放行。配置和主题解析采用有界数据与明确所有权；引擎、IPC、UI 和安装生命周期的具体失败场景需要各自测试。

内存、空闲 CPU、IPC 与候选刷新延迟属于持续评测目标。当前文档不把预算写成已实现的性能数字。发布记录的限定验收范围见 [ALPHA-RELEASE.md](ALPHA-RELEASE.md)。

上下文排序、小模型接入与更深融合仍处规划 / 实验阶段，不在上图的常规发布路径中，也不代表已发布 AI 能力。
