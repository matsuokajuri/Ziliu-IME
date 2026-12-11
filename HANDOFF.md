# 字流开发交接

`D:\Projects\Ziliu-IME` 是 Windows 上唯一的现行项目目录。构建步骤见 [开发指南](docs/DEVELOPMENT.md)，产品结构见 [架构](docs/ARCHITECTURE.md)。

- 源码、可复现测试与开发文档按仓库结构维护；本地依赖缓存放 `.cache/`，新构建输出放 `build/`。
- 历史实验、安装包、验收截图及回滚文件不进 Git。整理前的 `build/` 位于 `.local-recovery/consolidation-20261120/build-history/`；历史发布说明中的构建路径以原记录为准。
- 旧交接全文已存入同一归档的 `handoff-20260923.md`，也可从 Git 历史查阅。历史验收不代表当前工作树通过测试。
- 回滚或复查归档实验时，先检查脚本中写死的旧工作目录；不要直接按历史记录运行安装、注册或发布命令。
