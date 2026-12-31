<p align="center">
  <img src="docs/assets/ziliu-logo.svg" alt="字流 logo：一横渐成流水的三道墨线。" width="128" height="128">
</p>

<h1 align="center">字流 / Ziliu</h1>
<p align="center">面向 Windows 的原生中文输入法<br>基于 Rime 与雾凇拼音，候选栏可定制，支持部分搜狗 SSF 皮肤</p>

<p align="center">
  <a href="https://github.com/matsuokajuri/Ziliu-IME/actions/workflows/build.yml"><img src="https://github.com/matsuokajuri/Ziliu-IME/actions/workflows/build.yml/badge.svg?branch=main" alt="main 分支构建状态"></a>
  <a href="https://github.com/matsuokajuri/Ziliu-IME/releases/tag/v0.1.0-alpha.1"><img src="https://img.shields.io/badge/release-0.1.0--alpha.1-287b6c" alt="版本 0.1.0-alpha.1"></a>
  <img src="https://img.shields.io/badge/Windows%2011-x64-287b6c" alt="Windows 11 x64">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--only-287b6c" alt="许可证 GPL-3.0-only"></a>
</p>

<p align="center">
  <strong><a href="https://github.com/matsuokajuri/Ziliu-IME/releases/tag/v0.1.0-alpha.1">下载 Alpha</a></strong> ·
  <a href="docs/getting-started.md">安装指南</a> ·
  <a href="https://ziliu-ime.matsuokajuri.chatgpt.site">官网</a> ·
  <a href="docs/DEVELOPMENT.md">开发文档</a> ·
  <a href="https://github.com/matsuokajuri/Ziliu-IME/issues">问题反馈</a> ·
  <a href="#english">English</a>
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-hero-dark.png">
    <img src="docs/assets/readme-hero-light.png" alt="字流：Windows 原生中文输入法。候选栏里输入 rangwenziliudong，首选是“让文字流动”。" width="100%">
  </picture>
</p>

> [!NOTE]
> 字流处于早期测试，安装包**未签名**。本页图片来自 `main` 源码，比公开的 Alpha 包新；差别见[源码版新增](#源码版新增)。

## 打字的样子

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-features-dark.png">
  <img src="docs/assets/readme-features-light.png" alt="四个候选栏：jiayouzh 出“加油站”，shunbain 出“顺便”，xiaolian 的第五个候选是笑脸表情，zhongwenshurufa 出“中文输入法”。" width="100%">
</picture>

<sub>候选栏由字流的渲染代码直接画出，候选来自白霜拼音方案和空的用户词库，输入为演示用词；背景与说明文字是排版。</sub>

- **引擎在本机。** librime 与雾凇拼音提供拼音、简拼、拼写纠错和可选模糊音，支持简繁、中英文与标点切换。没有云同步、在线候选或遥测。
- **原生接入 Windows。** 通过 Text Services Framework（TSF）进入应用，引擎会话放在独立的 Broker 进程里，候选栏原生绘制。应用兼容性仍在持续验证。
- **候选栏由你定制。** 横排或竖排、候选数量、字体、颜色与缩放都能改，也能导入部分搜狗 `.ssf` 皮肤，不保证与原皮肤逐像素一致。

<p align="center">
  <img src="docs/assets/settings-general.png" alt="字流设置的“常用”页：简繁、标点、中英文默认状态，以及拼音方案、简拼、纠错和模糊音。" width="760"><br>
  <sub>WinUI 3 设置程序</sub>
</p>

## 三步开始试用

1. **下载并校验。** 打开 [Alpha 发布页](https://github.com/matsuokajuri/Ziliu-IME/releases/tag/v0.1.0-alpha.1)，选择图形安装器或 ZIP，按[安装指南](docs/getting-started.md)核对 SHA-256。
2. **按指南安装。** 当前包仅支持 Windows 11 x64；安装器要求使用实际使用输入法的管理员账户。安装与恢复边界见[Alpha 发布记录](docs/ALPHA-RELEASE.md)。
3. **重新进入输入会话。** 注销或重启后，通过 Windows 输入法切换器选择字流，用合成文本试用拼音、候选选择和标点，再按需要调整外观。

这是早期、未签名的测试版，尚未覆盖所有 Windows 配置、应用或安装失败情形。升级、卸载与恢复请先阅读[安装指南](docs/getting-started.md)；卸载保留设置、主题与 Rime 用户数据。

<a id="配置与皮肤"></a>

## 配置与皮肤

从设置程序调整输入与候选栏选项。准备制作或适配自己的主题时，可沿着下面的入口继续：

| 你想调整什么 | 入口 |
| --- | --- |
| 布局、字体、配色与主题资源 | [主题格式](docs/theme-format-v1.md) |
| 搜狗 `.ssf` 的资源与布局映射 | [SSF 兼容说明](docs/sogou-ssf-mapping.md) |
| Rime 方案与第一方数据覆盖 | [字流数据层](data/ziliu/README.md) |

<a id="源码版新增"></a>

## 源码版新增（尚未进入 Alpha 包）

下面这些在 `main` 源码里，公开的 `0.1.0-alpha.1` 安装包还没有：

- **三套拼音方案：** 雾凇拼音、白霜拼音、万象拼音，在设置里切换；白霜带保守的邻键纠错，常用单字的首选不会被偶尔选过的同音字挤掉。后两套的数据需先运行 `scripts/fetch-rime-schemes.ps1`。见[方案说明](docs/RIME-SCHEMES.md)。
- **简拼与打反：** 全拼和首字母可以混打，一个音节内相邻字母打反也能识别。
- **符号和表情：** 打拼音就能输入，固定排在第五个候选及之后；候选栏用专门的字体显示彩色表情和数学符号。
- **中英提示：** 按切换键后，光标下方短暂显示“中”或“英”，底色、边框、文字颜色和字体跟随当前皮肤。
- **更跟手的候选栏：** 宽度变化跟随打字速度；候选字体缺的生僻字优先用黑体补上。
- **新的设置界面：** 重新整理了布局，主题列表直接显示皮肤缩略图。
- **新配色与图标：** 默认候选栏和设置界面改用 logo 的松烟绿，浅色、深色各一套；输入法和设置程序的图标也换成了 logo。
- **繁体输出：** 使用台湾正体字形。
- **选词日志：** 默认开启，只在本机加密保存，保留 6 个月，可在设置里关闭；另有不含句子的月度统计工具，写入本机的 Google Drive 同步文件夹。见[日志说明](docs/USAGE-LOG.md)与[每月更新](docs/MONTHLY-UPDATE.md)。
- **隐私程序：** 可指定一些程序，在其中照常输入但不学习、不记录。
- **言泉引擎：** 实验性后端，默认不构建。见[言泉接入](docs/CASSOTIS.md)。

## 当前阶段

| 状态 | 范围 |
| --- | --- |
| 已有公开测试版 | 拼音输入、候选栏与设置、部分 SSF 支持，以及 ZIP / 图形安装器；已测范围见[发布记录](docs/ALPHA-RELEASE.md) |
| 规划与实验 | 上下文排序、小模型和更深的引擎融合；[研究接口草案](docs/research/offline-ranking-contract.md)只描述设计，生产未启用，未发布模型或可承诺的 AI 收益 |
| 仍需验收 | 更广的宿主兼容性、安装恢复、复杂皮肤表现及完整输入链路的性能基线 |

后续优先完善输入兼容性与安装生命周期，再评估实验方向。[路线图](docs/ROADMAP.md)列出优先级，不承诺日期，也不把目标当成已测结果。

## 面向开发者

从[构建与开发](docs/DEVELOPMENT.md)准备 Visual Studio 2026、Windows SDK、固定依赖与 WinUI 包。源码构建不会自动注册输入法。

现有 [Windows 构建工作流](https://github.com/matsuokajuri/Ziliu-IME/actions/workflows/build.yml)构建 C++ 产品和独立 WinUI 3 工程，并运行 CTest。具体运行结果应以记录为准；基础 CI 不代替真实 Rime、界面、安装或宿主验收。

<details>
<summary>查看架构与源码导航</summary>

![字流架构示意：TSF 与候选栏通过本机命名管道连接 Broker，Broker 使用 librime 与雾凇数据；WinUI 3 管理本地配置。](docs/assets/architecture.svg)

TSF 负责与应用交互，Broker 承载输入会话，候选栏呈现结果，设置程序管理配置和主题。详见[架构说明](docs/ARCHITECTURE.md)，或从 [TSF](src/tsf)、[Broker](src/broker)与[核心逻辑](src/core)阅读源码。图为原创示意，非产品截图。

</details>

## 参与改进

欢迎可复现的兼容性问题、主题适配、文档改进和小范围修复。报告问题时，请给出字流版本、Windows / 应用版本和最小复现步骤，使用合成输入，避免上传私人文档、个人词库或原始诊断日志。

[报告问题](https://github.com/matsuokajuri/Ziliu-IME/issues/new) · [贡献指南](CONTRIBUTING.md) · [安全问题](SECURITY.md)

感谢 [Rime](https://github.com/rime/librime)、[雾凇拼音](https://github.com/iDvel/rime-ice)及相关上游项目。字流沿用现有 [GPL-3.0-only](LICENSE) 声明；依赖保留各自许可，见[第三方声明](THIRD_PARTY_NOTICES.md)。本页原创图片按仓库现有许可证提供。

<a id="english"></a>

## English at a glance

**Ziliu (字流)** is a native Chinese input method for Windows, combining librime and Rime Ice with TSF integration, a customizable candidate window, WinUI 3 settings and partial Sogou SSF skin support. This is the main source repository. Visit the [official website](https://ziliu-ime.matsuokajuri.chatgpt.site) for a product overview.

The [Alpha download](https://github.com/matsuokajuri/Ziliu-IME/releases/tag/v0.1.0-alpha.1) is **unsigned and test-only**, for Windows 11 x64. Start with the [installation guide](docs/getting-started.md) or [development guide](docs/DEVELOPMENT.md). Contextual ranking remains research; no model or demonstrated AI improvement is released. The candidate windows on this page are drawn by the product's own rendering code from `main`, which is newer than the Alpha package. The project retains its existing [GPL v3 license](LICENSE).
