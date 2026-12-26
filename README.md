# OnePlus Pad 2 Pro / OPPO Pad 4 Pro — Windows 11 ARM64

[![Latest Release](https://img.shields.io/github/v/release/zlj857857-alt/onepluspad-2pro-woa?style=flat-square&label=Release)](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)
[![Platform](https://img.shields.io/badge/Platform-SM8750%20%7C%20ARM64-informational?style=flat-square)](#适用设备)
[![Changelog](https://img.shields.io/badge/Docs-Changelog-blue?style=flat-square)](CHANGELOG.md)

本项目提供面向 **一加平板 2 Pro（OPD2413）** 与 **OPPO Pad 4 Pro（OPD2409）** 的 Windows 11 ARM64 硬件支持包，包含双机通用免测试模式 UEFI 引导固件以及全套 21 合 1 Windows 内核/用户态硬件驱动。

> 版本变更记录请查看 [CHANGELOG.md](CHANGELOG.md) 或前往 [Releases](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases) 页面获取最新打包文件。

## 适用设备

| 机型 | 型号 / 代号 | 芯片平台 | 屏幕规格 | 固件与驱动兼容 |
| --- | --- | --- | --- | --- |
| 一加平板 2 Pro | `OPD2413` / `erhai` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 (最高 144 Hz) | 完整支持 |
| OPPO Pad 4 Pro | `OPD2409` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 (最高 144 Hz) | 共用同一套 UEFI 与驱动 |

## 功能概览

### 1. 固件与底层平台
- **双机通用免测试模式 UEFI**：同一份固件兼容上述两款机型，保持系统 `testsigning=No`（无桌面测试水印），开机初始化满频 LPDDR5X（4.76 GHz）及完整 ACPI / SMMU 硬件描述。
- **电源、调频与温控**：提供原生 3 档 CPU 电源调度（PEP + PSCI OSI 集群深睡）、DDR 动态调频与 6 温区原生温控保护；支持息屏低功耗降轨与实体电源键息屏唤醒。
- **算力与调试**：集成 Hexagon NPU MCDM 驱动及通用 ARM64 Android ADB / Fastboot WinUSB 驱动。

### 2. 图形渲染与视频硬解
- **Adreno 830 WDDM 3.1**：自研内核驱动与用户态图形栈，原生提供 Direct3D 11、Direct3D 12（Shader Model 6.6）、Vulkan 1.4（Mesa Turnip）与 OpenGL 4.6（Mesa Zink），同时支持 x64 应用经 ARM64EC 走硬件渲染路径。
- **高刷与多屏显示**：内置双 DSI 屏幕支持 60 / 90 / 120 / 144 Hz 刷新率切换、硬件光标与无黑边缩放；集成 USB-C DisplayPort 1.4 Alt Mode 外接显示器管线（支持扩展、镜像与仅第二屏，最高 4K60 / 1440p144）。
- **Iris VPU35 硬解**：支持 H.264、HEVC、VP9 与 AV1 硬件视频解码，满足本地 4K 与网页端 8K60 AV1 流畅播放。

### 3. 输入与外设生态
- **触控与手写笔**：NT36536 十指触控、息屏停扫、合盖防误锁及触摸键盘补弹工具；适配原装手写笔 16384 级压感、倾角、防误触/防粘笔、磁吸无线充电与后台 BLE 自动激活守护。
- **原装磁吸键盘**：适配 OPD2413 R11.8.1 原装磁吸键盘、PTP 精密触控板（多指手势与高精度滚轮）及蓝牙分离模式鼠标桥接。
- **连接与供电**：内置完整固件的 WCN7861 Wi-Fi 7 与蓝牙 UART（保留原机蓝牙 MAC）、SuperVOOC / PPS 双电荷泵快充、ADSP 电量计以及 USB 3.0 扩展坞自愈支持。

### 4. 影音与传感
- **音频与闪光灯**：内置多扬声器（AW88261）输出、双麦克风录音与 PM8550 手电筒控制。
- **相机与传感器**：前后双摄可调用成像；加速度计、陀螺仪、光感等 9 路传感器与系统自动旋屏联动。

## 硬件状态一览

| 硬件模块 | 当前状态 | 备注 |
| --- | --- | --- |
| UEFI 引导与免测试模式 | 可用 | 双机通用，`testsigning=No` 无水印 |
| CPU / DDR / 6 温区温控 | 可用 | 最高 4.32 GHz / 4.76 GHz，支持深睡与过热保护 |
| 内置屏幕与亮度调节 | 可用 | 3392 × 2400，60 / 90 / 120 / 144 Hz，双背光原生调光 |
| GPU 渲染与视频硬解 | 可用 | D3D11 / D3D12 / Vulkan 1.4 / OpenGL 4.6 + AV1 8K60 硬解 |
| 多点触控与实体按键 | 可用 | 息屏停扫、合盖防误锁、电源键息屏/亮屏 |
| 原装磁吸键盘与触控板 | 可用 | 含蓝牙分离模式鼠标桥接与合盖联动 |
| Wi-Fi 7 / 蓝牙 / USB 3.0 | 可用 | 固件内置，支持扩展坞与 OTG 供电 |
| 电池电量与快充 | 可用 | 支持 SuperVOOC / PPS / USB PD |
| 扬声器 / 麦克风 / 传感器 / 手电筒 | 可用 | 支持 9 路传感器与四向自动旋屏 |
| Hexagon NPU / Android WinUSB | 可用 | MCDM 与 ADB / Fastboot 驱动就绪 |
| 原装手写笔与磁吸笔充 | 待实物验证 | 驱动、压感/倾角/防粘笔及 WinRT BLE 守护已集成 |
| USB-C 外接显示器（DP 1.4） | 待实物验证 | AUX / PHY / DPU 双屏管线与 EDID 透传已集成 |
| 前后摄像头 | 部分限制 | 可正常成像，后摄连续自动对焦待后续补充 |

## 发布内容

所有编译打包产物发布于 [**Releases**](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)，每次发布包含以下三个文件：

- **21 合 1 标准驱动包**（`Erhai-WoA-Drivers-Standard-*.zip`）：全套统一签名的驱动、所需原厂固件及配套后台工具。
- **双机通用 UEFI 镜像**（`erhai-uefi-*-rootdse-universal.zip`）：适用于一加平板 2 Pro 与 OPPO Pad 4 Pro 的免测试模式 UEFI。
- **校验清单**（`SHA256SUMS.txt`）：发布压缩包的 SHA-256 校验值。

## 注意事项与反馈

- **外设实测反馈**：由于维护者暂缺原装手写笔与 USB-C 外接显示器实物，相关链路已完成代码实现与离线验证，欢迎持对应外设的用户通过 [Issues](../../issues) 反馈实机表现。
- **整包配套**：显卡内核驱动、用户态运行库与签名目录存在版本依赖，更新时建议保持整包同步，避免跨版本混用单文件。
- **项目声明**：本项目为社区维护的硬件移植与驱动工程，与 Microsoft、Qualcomm、OnePlus、OPPO 无官方关联，仓库仅提供驱动与引导固件，不分发任何 Windows 系统镜像。使用前请自行做好设备数据备份并自行承担刷机风险。

## 致谢与参考

- 硬件参考受益于社区在 SM8750 / `erhai` 平台上的开源研究（包括 `yzddmr6` 的主线 Linux 相关资料）、Mesa 3D（Turnip / Zink）以及 Windows on Arm 社区项目。
- 参与协作与反馈规范见 [CONTRIBUTING.md](CONTRIBUTING.md)，第三方许可声明见 [NOTICE.md](NOTICE.md)。
