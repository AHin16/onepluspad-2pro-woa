<div align="center">

# 一加平板 2 Pro / OPPO Pad 4 Pro 运行原生 Windows 11 ARM64

**骁龙 8 至尊版（SM8750）· 原生 Windows 11 ARM64 · 3392 × 2400 144 Hz**

一加平板 2 Pro（`OPD2413`）与 OPPO Pad 4 Pro（`OPD2409`）直接运行原生 Windows 11 ARM64，支持触控、原装磁吸键盘、压感手写笔与 USB-C 外接显示器。

不是虚拟机、远程桌面或模拟器：Windows 11 ARM64 内核直接运行在平板硬件上，且全程免测试模式、无桌面水印。

[![release](https://img.shields.io/github/v/release/zlj857857-alt/onepluspad-2pro-woa?label=release&color=blue)](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest) ![Windows 11 ARM64](https://img.shields.io/badge/Windows%2011-ARM64-0078D4) ![No TestSigning](https://img.shields.io/badge/TestSigning-Off-brightgreen)

[亮点](#亮点) · [支持状态](#支持状态) · [发布文件](#发布文件) · [工作原理](#工作原理) · [已知问题](#已知问题) · [致谢](#致谢) · [更新记录](CHANGELOG.md)

</div>

> **说明**：本项目持续迭代维护中，部分外设功能依赖社区实测反馈。详细版本演进与各版变动请查看 [更新记录](CHANGELOG.md) 与 [Releases](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases)。

目前支持 **一加平板 2 Pro（`erhai` / `OPD2413`）** 与 **OPPO Pad 4 Pro（`OPD2409`）**，两款机型共用同一份双机通用免测试模式 UEFI 镜像与全套 21 合 1 Windows 11 ARM64 硬件驱动包。

## 亮点

- **原生运行，免测试模式**：Windows 11 ARM64 直接驱动骁龙 8 至尊版硬件，不经过虚拟化层；双机通用 UEFI 保持 `testsigning=No`，桌面无“测试模式”水印，八核 CPU（最高 4.32 GHz）与 LPDDR5X（4.76 GHz）完整释放。
- **3.4K 144 Hz 触控屏与全栈图形加速**：13.2 英寸 3392 × 2400 面板支持 60 / 90 / 120 / 144 Hz 多档切换、硬件光标与零拷贝缩放；自研 Adreno 830 WDDM 3.1 显卡驱动提供原生 D3D11、D3D12（SM 6.6）、Vulkan 1.4（Turnip）与 OpenGL 4.6（Zink）硬件加速，并支持面向 x64 应用的 ARM64EC 图形加速路径。
- **4K / 8K 硬件视频解码**：内置 Iris VPU35 视频硬解驱动，支持 H.264、HEVC、VP9 与 AV1 硬件解码，支持本地 4K 与网页端 8K60 AV1 流畅播放。
- **完整的移动生产力生态**：支持 10 指多点触控与触摸键盘补弹；适配原装磁吸键盘与精密触控板（含蓝牙分离模式鼠标桥接）、16384 级压感/倾角原装手写笔（含 BLE 自动激活与磁吸无线充电），以及 USB-C DisplayPort 1.4 外接显示器投屏。
- **精细功耗、快充与温控**：原生 3 档 CPU 电源调度（PEP + PSCI OSI 集群深睡）、DDR 动态调频、6 大温区原生温控保护、息屏降轨省电，以及 SuperVOOC / PPS 双电荷泵快充与 USB 3.0 扩展坞防断连自愈。
- **全自包含 21 合 1 标准驱动包**：涵盖核心总线、显卡、显示背光、触控/手写笔、磁吸键盘、Wi-Fi 7、蓝牙、音频、快充、相机、传感器、NPU、电源温控与 WinUSB，全部统一单证书链与 V2 CAT 数字签名并内置所需原厂固件。

当前各项功能的详细支持程度见[支持状态](#支持状态)。

## 支持状态

✅ 支持　🟡 已适配 / 部分支持　❌ 暂不支持

### 系统与性能

| 状&#8288;态 | &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;功&#8288;能&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :---: | --- | --- |
| ✅ | 系统与引导 | 原生 Windows 11 ARM64；一加平板 2 Pro / OPPO Pad 4 Pro 双机通用免测试模式 UEFI（`testsigning=No`，无桌面测试水印） |
| ✅ | CPU 与内存 | 骁龙 8 至尊版 8 核（2 性能核 + 6 能效核）全开，最高 4.32 GHz；开机满频 LPDDR5X 4.76 GHz，支持 DDR 动态调频 |
| ✅ | 应用兼容 | 原生运行 Windows ARM64 应用，并通过系统 Prism 模拟运行 x86 / x64 应用（支持 ARM64EC 显卡硬件加速路径） |
| ✅ | Hexagon NPU | 高通 Hexagon NPU MCDM 驱动就绪，可被系统识别并供推理框架调用 |
| ✅ | Android 调试 | 内置通用 ARM64 Android ADB / Fastboot WinUSB 驱动，插线即可识别调试设备 |

### 显示与输入

| 状&#8288;态 | &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;功&#8288;能&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :---: | --- | --- |
| ✅ | 屏幕与图形 | 3392 × 2400，支持 60 / 90 / 120 / 144 Hz 刷新率切换、DPU 硬件光标与 QSEED4 零拷贝缩放；Adreno 830 WDDM 3.1 原生支持 D3D11、D3D12（SM 6.6）、Vulkan 1.4 与 OpenGL 4.6 |
| ✅ | 亮度与旋屏 | 双 KTZ8868 背光原生接入系统亮度滑块；9 路传感器支持四方向自动旋屏，触控坐标随之联动 |
| ✅ | 触控与按键 | NT36536 十指多点触控、息屏联动停扫省电、合盖霍尔智能防误锁、实体电源键息屏/亮屏与音量键控制，配套触摸键盘补弹工具 |
| ✅ | 原装磁吸键盘 | 适配 OPD2413 R11.8.1 原装磁吸键盘与 PTP 精密触控板（多指手势与高精度滚轮）、合盖联动及蓝牙分离模式鼠标桥接 |
| 🟡 | 原装手写笔 | 已适配 16384 级压感、倾角、防误触、防粘笔、CPS8601 磁吸无线充电与轻量无窗口 WinRT BLE 自动激活守护；维护者暂缺实物笔，欢迎实测反馈 |
| 🟡 | 外接显示器 | 已集成 USB-C DisplayPort 1.4 Alt Mode（WCD9395 AUX + QMP PHY + DPU 双屏管线 + 原始 EDID 透传），支持扩展 / 镜像 / 仅第二屏（最高 4K60 / 1440p144）；维护者暂缺实物外接屏，欢迎实测反馈 |

### 网络与外设

| 状&#8288;态 | &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;功&#8288;能&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :---: | --- | --- |
| ✅ | Wi‑Fi 7 | 高通 WCN7861 Wi‑Fi 7（内置完整固件），支持 2.4 / 5 / 6 GHz 与 WPA2 / WPA3 网络 |
| ✅ | 蓝牙 | 高通蓝牙 UART（内置完整固件），支持经典蓝牙与低功耗蓝牙，保留原机蓝牙 MAC 地址，配对信息重启后保留 |
| ✅ | USB-C 外设 | 支持 USB 3.0 外设与多功能扩展坞（键鼠、U 盘、外置网卡/声卡等），支持 5 V OTG 供电与热插拔/竞态自愈 |

### 电源与温控

| 状&#8288;态 | &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;功&#8288;能&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :---: | --- | --- |
| ✅ | 电池与快充 | ADSP 电量计准确上报电量与功耗；支持 SuperVOOC 与 PPS 双电荷泵快充及常规 USB PD 充电 |
| ✅ | 调度与省电 | 原生 3 档 CPU PEP + PSCI OSI 集群深睡调度，息屏自动降频降轨压与触控停扫以延长待机续航 |
| ✅ | 温度保护 | 6 大温区（CPU / GPU / 电池 / 充电等）原生温控驱动，支持友好名称温度读取与过热降频保护 |

### 影音与传感

| 状&#8288;态 | &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;功&#8288;能&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp; | 说明 |
| :---: | --- | --- |
| ✅ | 扬声器与麦 | 内置多扬声器（AW88261）音频输出与内置麦克风录音 |
| ✅ | 视频硬解 | Iris VPU35 支持 H.264、HEVC、VP9、AV1 硬件解码，支持 4K 与网页端 8K60 AV1 流畅播放 |
| ✅ | 传感器与手电筒 | 加速度计、陀螺仪、光感等 9 路传感器可用；支持 PM8550 闪光灯/手电筒控制 |
| 🟡 | 摄像头 | SmartSens SC1300CS 后摄与 SC820CS 前摄可正常成像，后置摄像头连续自动对焦（CDAF/PDAF）待后续完善 |

## 发布文件

最新发布的 UEFI 镜像、21 合 1 驱动包与校验清单均托管在 [**Releases 页面**](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)：

| 文件 | 说明 |
| --- | --- |
| `Erhai-WoA-Drivers-Standard-*.zip` | 21 合 1 免测试模式标准驱动包（全套已签名驱动、内嵌固件与配套守护工具） |
| `erhai-uefi-*-rootdse-universal.zip` | 一加平板 2 Pro / OPPO Pad 4 Pro 双机通用免测试模式 UEFI 镜像 |
| `SHA256SUMS.txt` | 发布包 SHA-256 完整性校验清单 |

各版本新增功能、优化与修复明细请见 [更新记录（CHANGELOG.md）](CHANGELOG.md)。

## 工作原理

```text
一加平板 2 Pro (OPD2413) / OPPO Pad 4 Pro (OPD2409)
│  原厂引导链 XBL → ABL（保持原厂分区结构不变）
│
└─▶ 双机通用免测试模式 UEFI（RootDSE Universal）
     │  初始化 LPDDR5X 4.76 GHz、显示帧缓冲与完整 ACPI / SMMU 硬件表
     └─▶ Windows Boot Manager（保持 testsigning=No）
          └─▶ Windows 11 ARM64 内核（EL1）
               ├─▶ 核心基础：SMMU、I2C / SPI / SPMI / QUP / GLINK / ADSP
               ├─▶ 图形影音：Adreno 830 WDDM 3.1（D3D11/12 + Turnip + Zink）+ Iris VPU35 + AW88261 + 双摄
               ├─▶ 输入外设：NT36536 触控/手写笔、OPD2413 磁吸键盘、DP 1.4 外接投屏、WCN7861 Wi‑Fi 7 / BT
               └─▶ 电源算力：CPU PEP / PSCI OSI、DDR 调频、6 温区温控、SuperVOOC/PPS 快充、Hexagon NPU
```

## 已知问题

- **待实物验证项**：USB-C DisplayPort 1.4 外接显示器投屏与原装手写笔 BLE 自动激活/书写链路已完成驱动实现与软件自测，因维护者暂缺对应实物外设，欢迎持对应外设的用户通过 [Issue](../../issues) 反馈实测结果。
- **后摄对焦**：后置摄像头目前为固定对焦，连续自动对焦尚待完善。
- **版本配套**：显卡内核驱动、用户态组件与签名目录按版本配套发布，建议整套覆盖更新，避免混用跨版本单文件。

## 致谢

- 感谢 [**yzddmr6**](https://github.com/yzddmr6) 团队在一加平板 2 Pro（`erhai`）主线 Linux 与原生 macOS 移植项目中开源的硬件研究与参考资料。
- 感谢 **Mesa 3D**（Turnip / Zink）与 **Windows on Arm** 社区开发者。
- 遇到问题或提供实测反馈请提交 [Issue](../../issues)；参与贡献见 [CONTRIBUTING.md](CONTRIBUTING.md)；第三方许可与来源说明见 [NOTICE.md](NOTICE.md)。

## 免责声明

<details>
<summary>下载或使用本项目发布的文件，即表示你已阅读并同意以下条款（点击展开）</summary>

- 本项目为社区维护的实验性硬件移植项目，按“现状”提供，不附带任何明示或默示担保。
- 解锁 Bootloader、刷写固件或部署第三方操作系统存在数据丢失与设备损坏风险，请自行评估并提前做好完整备份。
- 本项目与 Microsoft、Qualcomm、OnePlus、OPPO 无任何隶属或官方合作关系，仓库不分发任何 Windows 系统镜像文件。

</details>
