# 贡献与反馈指南

欢迎参与一加平板 2 Pro（`OPD2413`）与 OPPO Pad 4 Pro（`OPD2409`）Windows 11 ARM64 开源项目的维护与改进。

## 提交 Issue

请根据场景选择对应的模板：

- [🐛 Bug 反馈](https://github.com/zlj857857-alt/onepluspad-2pro-woa/issues/new?template=bug_report.yml) — 驱动故障、硬件异常、UEFI 启动问题或源码编译报错
- [✨ 功能建议 / 硬件适配](https://github.com/zlj857857-alt/onepluspad-2pro-woa/issues/new?template=feature_request.yml) — 驱动能力完善、外设适配或工程改进建议
- [安装或启动求助](https://github.com/zlj857857-alt/onepluspad-2pro-woa/issues/new?template=install_help.yml) — 部署、分区或首次引导过程中的问题

提交前请先搜索已有 Issues，并查阅首页的 [硬件支持](https://github.com/zlj857857-alt/onepluspad-2pro-woa#硬件支持) 与 [源码目录](https://github.com/zlj857857-alt/onepluspad-2pro-woa#源码目录)。

## 提交 Pull Request

1. Fork 本仓库并从 `main` 分支切出特性或修复分支。
2. 保持单个 PR 聚焦一件事，避免混入与主题无关的格式化或杂项修改。
3. 涉及较大架构变更、ACPI 定义修改或跨模块调整时，建议先开 Issue 讨论方案再发起 PR。
4. 创建 PR 时请完整填写 PR 模板中的**涉及模块**、**实现细节**与**测试与验证**说明。

### 代码与提交规范

- **保持干净**：请勿将编译中间产物、二进制驱动（`.sys` / `.cat` / `.obj` / `.img`）或签名私钥与个人凭据纳入提交。
- **可移植构建**：修改驱动或固件构建脚本时，请使用环境变量配置工具链与 WDK/SDK 路径，避免硬编码本机绝对路径。
- **跨模块影响**：若修改 `shared_inc/` 公共头文件或 `00_UEFI固件源码/` 中的 ACPI / 硬件资源定义，请在 PR 中说明受影响的驱动模块及兼容性核查结果。

## 测试与真机验证

本项目的硬件驱动与 UEFI 固件高度依赖真机环境（推荐 **Windows 11 26H1 ARM64**）。无论提交 Bug 反馈还是 PR，都请明确注明：

- 设备型号（`OPD2413` / `OPD2409`）
- Windows 版本与驱动/源码版本（Release 标签或 Commit 哈希）
- 复现步骤、实际验证结果，或明确标注「仅完成编译、尚未真机实测」

## 安全问题

若发现涉及安全性的漏洞，请避免在公开 Issue 中披露细节，可通过 GitHub 仓库的私密安全通道联系维护者。
