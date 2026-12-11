# 字流 Ziliu

字流是一款面向 Windows 的自由开源中文输入法。项目坚持五个原则：现代、简洁、高效、
低占用、纯粹。

当前版本身份为 **0.1.0-alpha.1**。TSF、版本化命名管道、Broker、librime、雾凇拼音和
候选窗已经连通；首个 Windows 11 x64 预发布版是**未签名的早期测试包**，不代表稳定版。
已完成限定范围的隔离 VM 功能验收，详见 [Alpha 发布说明](docs/ALPHA-RELEASE.md)；
并未验证所有应用、皮肤或自定义 SSF 的逐像素一致性。

言泉 2.8.0 的原生 Windows 后端正在接入。开发分支的构建开关与运行时验证状态见
[言泉接入](docs/CASSOTIS.md)；默认构建仍使用 Rime。

## 技术栈

- C++23 与 MSVC
- Windows Text Services Framework（TSF）
- Win32、Direct2D、DirectWrite、UI Automation
- CMake、CTest、Visual Studio 2026
- librime 1.17.0 输入引擎与固定版本的雾凇拼音词库
- GPL-3.0-only

项目不使用 Electron、WebView、常驻 .NET、遥测 SDK 或广告组件。

## 仓库结构

```text
src/core       平台无关的组合态、候选和引擎接口
src/tsf        加载进宿主进程的最小 TSF COM DLL
src/ui         Direct2D/DirectWrite 候选窗
src/broker     每用户单实例、零轮询的后台进程
src/settings   仅在打开时运行的原生设置程序
tools/register 开发期 TSF 注册工具
tools/eval     评测集首选命中率工具（开发用）
tools/usage-stats 选词日志的脱敏月度统计
tools/update   每月本机更新：统计、个人排序器、补丁、验证与回滚
data/ziliu     雾凇拼音的最小、可追溯覆盖层
data/eval      固定评测集
tests          无外部测试框架的核心测试
docs           架构决策、开发和路线图
```

## 构建

要求：Windows 10/11、Visual Studio 2026 C++ 工具链、Windows SDK、CMake 3.28 以上。

普通终端可以直接运行统一脚本，它会定位 Visual Studio、加载 MSVC 环境、配置、构建并测试：

```powershell
scripts\fetch-librime-runtime.ps1
scripts\build-local.cmd Debug
scripts\build-local.cmd Release
```

运行时脚本从 librime 官方 Release 下载固定的 MSVC x64 包并校验 SHA-256。若不运行，项目
仍可编译和测试 IPC，Broker 会退回只含少量词的确定性 Stub 引擎。

在 Visual Studio Developer PowerShell 中也可使用 CMake presets：

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64-debug
ctest --preset windows-x64-debug
```

脚本构建产物分别位于 `build/local-x64-Debug/bin` 和
`build/local-x64-Release/bin`；preset 构建产物位于 `build/windows-x64/bin/Debug`
或 `build/windows-x64/bin/Release`。省略脚本参数时默认构建 Debug。

开发期注册工具能够注册和注销 TSF 配置，但不会自动运行，也不要把它加入登录启动项：

```powershell
ZiliuRegister.exe install
ZiliuRegister.exe uninstall
```

## Alpha 预发布版

[GitHub Releases](https://github.com/matsuokajuri/Ziliu-IME/releases) 提供 Windows 11 x64 的
未签名 ZIP 和图形安装器。此版本仅供愿意承担测试风险的用户试用；目前**没有代码签名**，
Windows SmartScreen 可能显示“未知发布者”、警告或拦截安装。请只从本仓库的 Release 页面
下载，并核对同页 SHA-256；校验和只能核对下载完整性，不能证明发布者身份。不要为安装
而全局关闭 SmartScreen。早期测试版暂不签名，正式版发布前再研究和落实签名。

图形安装器需要管理员权限，并应由将使用字流的管理员账户运行；此 alpha 不支持标准用户
通过另一管理员账户的凭据跨账户安装。安装或升级后请注销或重启 Windows，再重新打开
要测试的应用。卸载会保留用户设置、皮肤和 Rime 用户数据。

### 本地打包

Release x64 构建完成后，可从明确文件清单生成未签名、本地测试专用候选包：

```powershell
$env:ZILIU_DEPENDENCY_ROOT = 'D:\path\to\prepared-ziliu-dependencies'
scripts\package-alpha.cmd
```

候选包会严格校验真实 `rime.dll`、Rime 数据、WinUI 3 self-contained 文件、四个产品二进制的
`0.1.0-alpha.1` 版本资源、许可证文件和逐文件 SHA-256。安装/升级/卸载设计、只读
`-VerifyOnly` 用法及实际验收边界见 [Alpha 发布说明](docs/ALPHA-RELEASE.md)。

## 当前边界

- TSF DLL 仅在 Broker 会话可用时处理字母、退格、Esc、空格和数字选词，并通过 edit
  session 管理组合文本；IPC 失败时结束当前组合并恢复放行。
- `ziliu_core` 提供有大小限制的 IPC 编解码、会话隔离和确定性 Stub。
- Broker 使用当前用户 SID ACL 的本机命名管道，独占 librime 和用户词库写入。
- 开发构建在 librime 缺失或不兼容时可安全退回 Stub；Alpha 打包会拒绝缺少已校验真实
  `rime.dll` 或完整 Rime 数据的构建。
- 候选窗已支持定位、分页、选词和上屏；方向键等真实应用兼容性仍待隔离 VM 验证。
- Settings 使用原生 WinUI 3，支持持久化设置以及皮肤导入、选择和删除。
- 不包含联网、同步、遥测和自动更新代码。

详细设计见 [架构文档](docs/ARCHITECTURE.md) 和
[ADR-0001](docs/adr/0001-native-windows-stack.md)。

## 许可证

字流以 GNU GPL v3 发布。第三方组件继续使用各自许可证，详见
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
