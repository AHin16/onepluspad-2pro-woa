# OnePlus Pad 2 Pro / OPPO Pad 4 Pro · Windows 11 ARM64

[![Release](https://img.shields.io/github/v/release/zlj857857-alt/onepluspad-2pro-woa?style=flat-square&color=2f81f7&label=Latest%20Release)](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)
[![Platform](https://img.shields.io/badge/SoC-Snapdragon%208%20Elite%20(SM8750)-30363d?style=flat-square)](#适用机型)
[![OS](https://img.shields.io/badge/OS-Windows%2011%2026H1%20ARM64-0078d4?style=flat-square)](#适用机型)
[![TestSigning](https://img.shields.io/badge/TestSigning-Off-2ea043?style=flat-square)](#核心特性)

一加平板 2 Pro（`OPD2413`）与 OPPO Pad 4 Pro（`OPD2409`）的 Windows 11 ARM64 硬件支持仓库，提供**双机通用免测试模式 UEFI** 与 **21 合 1 标准驱动包**。

> [最新下载](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest) · [更新记录](CHANGELOG.md) · [问题反馈](../../issues) · [贡献说明](CONTRIBUTING.md)

---

## 适用机型

| 机型 | 型号 / 代号 | 处理器 | 屏幕规格 | 兼容状态 |
| --- | --- | --- | --- | :---: |
| **一加平板 2 Pro** | `OPD2413` / `erhai` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 最高 144 Hz | ✅ |
| **OPPO Pad 4 Pro** | `OPD2409` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 最高 144 Hz | ✅ |

> 两款机型共用同一份双机通用 UEFI 镜像与 21 合 1 标准驱动包。全部驱动均基于 **Windows 11 26H1（ARM64）** 完成适配与实机测试，建议优先使用 **Windows 11 26H1** 系统以获得最佳兼容性与稳定性。

---

## 核心特性

<table>
<tr>
<td width="50%" valign="top">

### 🖥️ 显卡与高刷显示
- **Adreno 830 WDDM 3.1**：原生 D3D11 / D3D12 (SM 6.6)
- **开放图形栈**：Mesa Turnip (Vulkan 1.4) + Zink (OpenGL 4.6)
- **视频硬解**：Iris VPU35，支持 4K / 8K60 AV1 硬件解码
- **多屏与高刷**：内置 60–144 Hz + USB-C DP 1.4 外接投屏

</td>
<td width="50%" valign="top">

### ⚡ 固件与性能调度
- **免测试模式**：双机通用 UEFI，`testsigning=No` 无水印
- **满血平台**：8 核 4.32 GHz + LPDDR5X 4.76 GHz 动态调频
- **省电与温控**：原生 3 档 PEP + PSCI OSI 深睡，6 温区温控
- **完整生态**：内置 Hexagon NPU 与 Android WinUSB 驱动

</td>
</tr>
<tr>
<td width="50%" valign="top">

### ⌨️ 触控与原装外设
- **触控屏**：10 指触控、息屏停扫、合盖防误锁、键盘补弹
- **原装磁吸键盘**：适配 R11.8.1 键盘、精密触控板与蓝牙分离桥接
- **原装手写笔**：16384 级压感/倾角、磁吸笔充、BLE 自动激活

</td>
<td width="50%" valign="top">

### 🔋 连接与快充扩展
- **无线通信**：WCN7861 Wi-Fi 7 + 蓝牙 UART（原机 MAC、固件内置）
- **快充与电量**：ADSP 电量计 + SuperVOOC / PPS 双电荷泵快充
- **USB 扩展**：USB 3.0 扩展坞自愈 + 5 V OTG 供电

</td>
</tr>
</table>

---

## 硬件支持

状态说明：✅ 实机验证可用　　🟡 已适配（待实物反馈 / 部分限制）

### 基础平台与显示

| 状态 | 模块 | 说明 |
| :---: | --- | --- |
| ✅ | **UEFI 引导** | 双机通用免测试模式（`testsigning=No`），开机满频内存并上报完整 ACPI 表 |
| ✅ | **CPU / DDR / 温控** | 8 核全开（最高 4.32 GHz）、DDR 动态调频、6 温区温度读取与过热保护 |
| ✅ | **屏幕与背光** | 3392 × 2400，支持 60 / 90 / 120 / 144 Hz 切换、双背光原生调光与电源键息屏唤醒 |
| ✅ | **显卡与硬解** | D3D11 / D3D12 / Vulkan 1.4 / OpenGL 4.6（含 ARM64EC），支持 H.264 / HEVC / VP9 / AV1 硬解 |
| 🟡 | **外接显示器** | 已集成 USB-C DP 1.4（最高 4K60 / 1440p144，扩展/镜像/仅第二屏），待实物外接屏反馈 |

### 输入、无线与外设

| 状态 | 模块 | 说明 |
| :---: | --- | --- |
| ✅ | **多点触控与按键** | NT36536 十指触控、息屏停扫省电、合盖霍尔防误锁、实体电源/音量键 |
| ✅ | **原装磁吸键盘** | OPD2413 R11.8.1 磁吸键盘、PTP 精密触控板手势/滚轮、合盖联动与蓝牙分离桥接 |
| ✅ | **Wi-Fi 7 与蓝牙** | 高通 WCN7861 Wi-Fi 7 与蓝牙 UART，内置完整固件，保留原机蓝牙 MAC |
| ✅ | **USB-C 与扩展坞** | USB 3.0 外设、多功能扩展坞防断连自愈与 5 V OTG 供电 |
| 🟡 | **原装手写笔** | 已集成 16384 级压感/倾角/防粘笔、CPS8601 笔充与 WinRT BLE 自动激活守护，待实物笔反馈 |

### 电源、影音与算力

| 状态 | 模块 | 说明 |
| :---: | --- | --- |
| ✅ | **电池与快充** | ADSP 电量计，支持 SuperVOOC、PPS 双电荷泵快充与常规 USB PD 充电 |
| ✅ | **音频与手电筒** | AW88261 多扬声器外放、内置麦克风录音、PM8550 闪光灯/手电筒控制 |
| ✅ | **传感器与 NPU** | 9 路传感器与四向自动旋屏、Hexagon NPU MCDM、通用 ARM64 Android WinUSB |
| 🟡 | **前后摄像头** | 前后双摄可正常成像，后置摄像头连续自动对焦待后续完善 |

---

## 发布文件

最新打包产物均托管在 [**Releases 页面**](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)，各版具体变动见 [CHANGELOG.md](CHANGELOG.md)。

| 文件 | 说明 |
| --- | --- |
| `Erhai-WoA-Drivers-Standard-*.zip` | 21 合 1 免测试模式标准驱动包（统一签名驱动 + 内嵌原厂固件 + 守护工具） |
| `erhai-uefi-*-rootdse-universal.zip` | 一加平板 2 Pro / OPPO Pad 4 Pro 双机通用免测试模式 UEFI 镜像 |
| `SHA256SUMS.txt` | 发布压缩包 SHA-256 校验清单 |

---

## 说明与致谢

- **推荐系统版本**：本仓库全部驱动均在 **Windows 11 26H1（ARM64）** 环境下完成适配与实机验证，强烈建议使用 **Windows 11 26H1**，其它版本系统可能因内核或框架接口差异出现兼容问题。
- **外设反馈**：维护者暂缺原装手写笔与 USB-C 外接显示器实物，欢迎持有外设的用户在 [Issues](../../issues) 反馈实测结果。
- **版本配套**：驱动内核、用户态组件与签名目录按版本配套打包，建议整套更新，避免混用跨版本单文件。
- **免责声明**：本仓库仅提供社区维护的引导固件与硬件驱动，不分发任何 Windows 系统镜像；刷写与系统部署请提前备份数据并自行承担风险。
- **致谢**：
  - 特别感谢 [**AnyLaySys**](https://github.com/AnyLaySys) 开源的一加 Ace 5 Pro 项目（[woa_oneplus_ace5_pro](https://github.com/AnyLaySys/woa_oneplus_ace5_pro) 与 [uefi_oneplus_ace5_pro](https://github.com/AnyLaySys/uefi_oneplus_ace5_pro)），本项目在 SM8750 平台驱动框架、多模块实现与 UEFI/ACPI 架构上大量参考并借鉴了其开源成果。
  - 感谢 [**yzddmr6**](https://github.com/yzddmr6) 团队在一加平板 2 Pro（`erhai`）主线 Linux 与硬件研究方面的开源资料。
  - 感谢 **Mesa 3D**（Turnip / Zink）与 **Windows on Arm** 社区开发者；第三方许可与组件声明见 [NOTICE.md](NOTICE.md)。
