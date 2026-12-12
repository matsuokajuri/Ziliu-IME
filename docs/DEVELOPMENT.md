# 开发指南

## 环境

- Windows 10 22H2 或 Windows 11
- Visual Studio 2026，安装“使用 C++ 的桌面开发”
- Windows 10/11 SDK
- CMake 3.28+
- Git
- CodeGraph CLI

如果 Visual Studio 已存在但脚本提示标准库缺失，请以管理员身份打开 Visual Studio
Installer，给现有实例添加组件 `Microsoft.VisualStudio.Component.VC.Tools.x86.x64`。

## 常用命令

```powershell
scripts\fetch-librime-runtime.ps1
scripts\build-local.cmd Debug
scripts\build-local.cmd Release
codegraph sync .
```

运行时脚本只从 rime/librime 官方 `1.17.0` Release 下载 MSVC x64 包，校验固定
SHA-256 后解压到被 Git 忽略的 `.cache`。未运行脚本时项目仍可构建，Broker 会使用确定性
Stub 引擎；运行后重新配置即可把 `rime.dll` 放入构建产物。

如果本机只有 MSVC 编译器和头文件、尚未安装链接库，可先执行严格的逐文件编译检查：

```powershell
scripts\compile-check.cmd
```

省略脚本参数时默认构建 Debug。在 Visual Studio Developer PowerShell 中也可使用
`CMakePresets.json` 的 Debug/Release presets。

## 选词日志与评测

```powershell
pwsh -NoProfile -File scripts\run-eval.ps1
build\windows-x64\bin\Release\ZiliuUsageStats.exe --print-drive
```

改动引擎覆盖层后，另用 `-Cases data\eval\ziliu-habits-v1.tsv` 检查输入习惯用例（简拼、声母、打反）。

评测只读第一页候选、从不上屏，状态放在一次性目录；统计工具只写脱敏结果。
详见 [选词日志、统计与评测](USAGE-LOG.md)。

## 装到本机日常使用

```powershell
pwsh -NoProfile -File scripts\install-local.ps1 -Stage            # 默认 Rime；-Engine cassotis 为言泉
# 以下一行需要管理员权限；目录名每次换新，旧版本目录保留
pwsh -NoProfile -File scripts\install-local.ps1 -Install -Name rime-YYYYMMDD
pwsh -NoProfile -File scripts\install-local.ps1 -Autostart
```

之后停掉旧 Broker、启动新目录里的 `ZiliuBroker.exe`，并用新目录里的 `ZiliuUpdate.exe` 重新运行
`scripts\register-monthly-update.ps1`。已打开的软件要重启才会加载新的 TIP。

改动 `data/ziliu/rime_ice.custom.yaml` 的拼写规则后，除 `ziliu-eval-v1` 外还要跑
`-Cases data\eval\ziliu-mixed-v1.tsv`（混输与打反）。

## 代码规则

- 所有源文件使用 UTF-8。
- C++ 警告按错误处理。
- TIP 回调中禁止网络、等待子进程、读取大型文件或写数据库。
- Windows 句柄和 COM 引用必须具备明确所有权。
- 新增模块必须说明线程模型、失败策略和性能预算。
- 核心算法尽量放入 `ziliu_core`，以便脱离 TSF 做确定性测试。

## 言泉实验构建

默认构建仍可验证 Rime，不需要下载言泉。原生 Windows 实验构建应使用独立的构建
目录，且必须先准备完整、经校验的运行时，不从系统输入法安装目录借用文件：

```powershell
$nativeOut = Join-Path $PWD '.cache/cassotis/windows-host-local'
pwsh -NoProfile -File scripts/build-cassotis-windows.ps1 -OutputDirectory $nativeOut
cmake -S . -B build/windows-cassotis -G "Visual Studio 18 2026" -A x64 `
  -DZILIU_ENABLE_CASSOTIS=ON "-DZILIU_CASSOTIS_RUNTIME_DIR=$nativeOut/stage"
cmake --build build/windows-cassotis --config Release --parallel 2
```

默认读取 `.cache/cassotis/windows-runtime/`，可用 `ZILIU_CASSOTIS_RUNTIME_DIR`
指定另一处已验证的项目本地运行时。运行时构建输出目录必须是新的，重试时换一个名字。
构建不会安装或注册输入法；旧版 Alpha 打包
流程只针对 Rime，不能用来发布言泉测试构建。见 [言泉接入](CASSOTIS.md)。

## TSF 注册

`ZiliuRegister` 只用于开发。它按当前用户注册 COM DLL 与 TSF profile，不会把字流设置成
默认输入法。注册属于系统状态变更，自动测试不得执行。

正式发行将由 MSI 调用同样的注册逻辑，并完整支持回滚与卸载。
