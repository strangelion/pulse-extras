# Pulse Extras

[English](README.md) | **简体中文**

面向 [Pulse 文件管理器](https://github.com/jimmgreen/pulse) 的独立模块化原生扩展集合。

本项目以 Zig 为主要语言，优先考虑轻量构建、C ABI 兼容、回归测试与宿主安全。

## 项目状态

[Companion 1.0.0](https://github.com/strangelion/pulse-extras/releases/tag/companion/v1.0.0)
和 [VCS 1.0.0](https://github.com/strangelion/pulse-extras/releases/tag/vcs/v1.0.0)
的未签名预览版已发布。当前 main 分支包含尚未纳入这些已发布安装包的 VCS、Companion 和 Share 更新候选版本。
构建 SDK 固定为 Pulse v1.0.62；候选版本的回归测试和打包已通过，但安装到真实宿主后的验收仍需单独进行。
这不代表正式版签名或官方扩展仓库审核已经完成。
ABI Probe 和 Hello Panel 已分别记录实机验证证据，详见[宿主兼容性](docs/host-compatibility.md)。
当前阶段顺序、实际阻塞项及完成条件见[路线图](docs/roadmap.md)；
VCS 的安装验收见[VCS 实机验收指南](docs/vcs-acceptance-runbook.md)。

| 扩展 | 功能范围 | 当前状态 |
| --- | --- | --- |
| Hello Panel | 命令及 `pulse.context` 面板、工作区与侧边栏挂载 | 已在 Pulse 1.0.61 验证（2026-11-24） |
| VCS | Git / Jujutsu / Subversion / Mercurial 三标签只读工作台，以及 Windows 下经审核的 Git 单文件/批量暂存、本地提交/修订、分支、Stash、单文件丢弃与可选非交互 HTTPS 同步 | 已签名的 1.0.0-dev 预览版早于工作台改版、宿主线程栈修复与 Git 写入功能；更新安装包与实机验收尚待完成（[架构](docs/vcs-architecture.md)、[路线图](docs/roadmap.md)） |
| Convert | 文件转换 | 计划中 |
| Inspect | 二进制文件与软件包检查 | 计划中 |
| Data | 数据库及科学数据预览 | 计划中 |
| DevKit | 项目及工具链管理 | 计划中 |
| Compare | 递归目录比较 | 计划中 |
| Companion | 轻量原生桌宠；支持 OpenPets Classic V1/V2、Shimeji 图像集、GIF 和 PNG 导入 | 1.0.0 未签名预览版；本地安装包的基本导入及下载已获正向实机反馈；新增格式转换及生命周期修复仍属源码候选，完整宿主生命周期、压力与资源验收尚待完成（[管理器](docs/companion-manager.md)、[性能测量](docs/performance.md)） |
| Share | 独立原生 Windows 文件共享程序及 Pulse 适配器；支持配对后的 TCP/QUIC、批量传输与可选内容服务 | 源码候选阶段；详见[功能范围与验收](docs/share/README.md) |
| Smart Shelf | 暂存区上下文操作、可选紧凑浮窗与鼠标轮盘 | 基础源码已搭建（`shared/shelf/*` 核心模块与可选 `smart-shelf-dev` DLL、`zig build test-shelf`）；Win32 轮盘/浮窗渲染与实机验收待完成（[方案](docs/smart-shelf.md)） |
| Forge | 可复用创作组件、受限执行配方及维护工具 | 仅设计阶段；优先支持外部 Agent，独立产品视条件推进（[设计](docs/forge-architecture.md)） |

## 构建与测试

安装 [Zig 0.17.1](https://ziglang.org/download/)。初始探针不依赖外部 Zig 软件包。

```powershell
zig version
zig fmt --check build.zig shared extensions
zig build test --summary all
zig build -Dtarget=x86_64-windows-msvc -Doptimize=ReleaseSafe --summary all
```

DLL 构建产物安装在 `zig-out/` 目录下。完整 CI 还会检查固定版本的上游头文件，
使用 `zig translate-c` 重新生成绑定并校验（`python scripts/generate_bindings.py --check`），
以及使用 C 加载器测试 Windows DLL。

仅修改文档时执行轻量范围检查；仅修改 VCS 代码时执行双平台回归测试和 DLL 构建。
仅修改 Companion 时执行桌宠测试及原生 Windows 测试任务；
符合允许列表的 Companion 宿主相关变更还会保留生产 DLL 构建和 Windows Companion C ABI 测试，
无需安装 JJ 或准备 SVN 测试样本。手动回归及混合或共享模块变更执行完整 CI。
独立压力测试工作流仅用于手动运行独立隐藏模式测试；可见桌宠、真实 Pulse 管理模式测试及发布门槛
见 [Companion D 阶段](docs/companion-manager.md#d2-real-host-functional-acceptance-matrix)。
详见[测试说明](docs/testing.md)。

Python 3 仅用于 CI 和 SDK 验证工具。

## 文档与资源

- [总体架构](docs/architecture.md)
- [产品范围、复用与依赖策略](docs/product-scope.md)
- [共享运行时：内存、生命周期与资源安全](docs/shared-runtime.md)
- [测试与 CI 覆盖](docs/testing.md)
- [扩展功能与实测性能](docs/performance.md)
- [VCS 架构与能力矩阵](docs/vcs-architecture.md)
- [路线图](docs/roadmap.md)
- [Forge 创作架构](docs/forge-architecture.md)
- [统一扩展发布设计](docs/release.md)
- [SDK 固定版本](sdk/upstream.toml)
- [本地 SDK 参考目录结构](docs/local-reference.md)
- [CI 工作流](https://github.com/strangelion/pulse-extras/actions)
- [官方扩展仓库](https://github.com/jimmgreen/pulse-extensions)

本项目为独立社区项目，与 Pulse 官方项目无隶属关系。

项目许可证：[AGPL-3.0-only](LICENSE)。保留现有上游及第三方声明和此前的 Apache-2.0 授权；
详见[许可证及依赖策略](docs/product-scope.md#4-license-and-distribution-policy)。
