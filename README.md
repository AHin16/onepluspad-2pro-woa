# OnePlus Pad 2 Pro / OPPO Pad 4 Pro · Windows 11 ARM64

[![Release](https://img.shields.io/github/v/release/zlj857857-alt/onepluspad-2pro-woa?style=flat-square&color=2f81f7&label=Latest%20Release)](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)
[![Platform](https://img.shields.io/badge/SoC-Snapdragon%208%20Elite%20(SM8750)-30363d?style=flat-square)](#适用机型)
[![OS](https://img.shields.io/badge/OS-Windows%2011%2026H1%20ARM64-0078d4?style=flat-square)](#适用机型)
[![TestSigning](https://img.shields.io/badge/TestSigning-Off-2ea043?style=flat-square)](#核心特性)

一加平板 2 Pro（`OPD2413`）与 OPPO Pad 4 Pro（`OPD2409`）的 Windows 11 ARM64 硬件支持仓库，提供**双机通用免测试模式 UEFI** 与 **21 合 1 自包含标准驱动包**。

> [最新下载](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest) · [更新记录](CHANGELOG.md) · [问题反馈](../../issues) · [贡献说明](CONTRIBUTING.md)

---

## 适用机型

| 机型 | 型号 / 代号 | 处理器 | 屏幕规格 | 兼容状态 |
| --- | --- | --- | --- | :---: |
| **一加平板 2 Pro** | `OPD2413` / `erhai` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 60–144 Hz | ✅ |
| **OPPO Pad 4 Pro** | `OPD2409` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 60–144 Hz | ✅ |

> 两款机型共用同一份双机通用 UEFI 镜像与 21 合 1 标准驱动包。全部驱动均基于 **Windows 11 26H1（ARM64）** 完成适配与实机测试，强烈建议使用 **Windows 11 26H1** 系统以获得最佳兼容性与稳定性。

---

## 核心特性

<table>
<tr>
<td width="50%" valign="top">

### 🖥️ 显卡、高刷与多档分辨率
- **刷新率多档调节**：`60 / 90 / 120 / 144 Hz` 动态无缝切换
- **分辨率多档调节**：原生 `3392 × 2400` + 15 档扩展分辨率与硬件缩放
- **全栈 3D 加速**：WDDM 3.1 原生 D3D11 / D3D12 (SM 6.6) / Vulkan 1.4 / OpenGL 4.6
- **硬解与投屏**：Iris VPU35（最高 8K60 AV1）+ USB-C DP 1.4 双屏投屏

</td>
<td width="50%" valign="top">

### ⚡ 固件、调度与温控保护
- **双机通用免测试 UEFI**：`testsigning=No` 无测试水印，开机满频内存
- **CPU / DDR 动态调频**：8 核 4.32 GHz + PEP 3 档调频/深睡 + LPDDR5X 4.76 GHz
- **6 大独立温区温控**：CPU / GPU / NPU / DDR / 机身 / USB 温度上报与保护
- **底层安全与调试**：GPT 分区防误写保护、Hexagon NPU 与 Android WinUSB

</td>
</tr>
<tr>
<td width="50%" valign="top">

### ⌨️ 触控、手写笔与磁吸键盘
- **高敏触控**：NT36536 十指触控、息屏停扫、合盖防误锁与触摸键盘补弹
- **原装磁吸键盘**：适配 R11.8.1 键盘、PTP 精密触控板与蓝牙分离鼠标桥接
- **原装手写笔**：16384 级压感/倾角/防粘笔、CPS8601 磁吸充电与 BLE 自动激活

</td>
<td width="50%" valign="top">

### 🔋 无线、快充与扩展生态
- **Wi-Fi 7 与蓝牙**：WCN7861 完整固件内置、保留原机蓝牙 MAC、休眠自愈
- **双电荷泵快充**：ADSP 精准电量计 + SuperVOOC / PPS / USB PD 快充
- **USB 3.0 扩展**：扩展坞防断连自愈 + 5 V OTG 供电 + 4 扬声器与双摄

</td>
</tr>
</table>

---

## 驱动与硬件支持明细

状态图例：✅ 实机验证可用　　🟡 已完成驱动集成（待实物反馈 / 部分限制）

### 1. 显示、显卡与视频硬解

| 状态 | 驱动 / 模块 | 详细规格与支持能力 |
| :---: | --- | --- |
| ✅ | **屏幕刷新率调节**<br>`qcom_gpu` (DPU 12.0) | 支持 **`60 Hz` / `90 Hz` / `120 Hz` / `144 Hz`** 四档系统原生刷新率热切换（硬件 DFPS 切频，无需重启），支持 MPO3 / DirectFlip 与 DPU 硬件光标 |
| ✅ | **屏幕分辨率调节**<br>`qcom_gpu` (QSEED4) | 除原生 **`3392 × 2400`** 外，内置 **15 档常用分辨率** 及零拷贝硬件无黑边缩放：<br>• **7:5 原生等比（6 档）**：`2968×2100`、`2544×1800`、`2120×1500`、`1696×1200`（2× 整数点对点）、`1272×900`、`848×600`（4× 点对点）<br>• **16:10 / 16:9 / 4:3（9 档）**：`2560×1600`、`2560×1440`、`1920×1440`、`1920×1200`、`1920×1080`、`1440×900`、`1366×768`、`1280×800`、`1280×720` |
| ✅ | **3D 图形硬件加速**<br>`qcom_gpu` (WDDM 3.1) | Adreno 830 自研内核与用户态图形栈，支持 **Direct3D 11**、**Direct3D 12 (SM 6.6)**、**Vulkan 1.4 (Mesa Turnip)**、**OpenGL 4.6 (Mesa Zink)**，支持 x64 应用走 **ARM64EC** 硬件加速路径 |
| ✅ | **视频硬件解码**<br>Iris VPU35 | 支持 **H.264 / HEVC (H.265) / VP9 / AV1** 硬件解码，支持本地 4K 与网页端 **8K 60fps AV1** 流畅播放 |
| ✅ | **屏幕背光与息屏**<br>`erhai_bl` | 双 **KTZ8868** I2C 背光控制器，原生系统亮度滑块、平滑调光曲线、掉电自动恢复；支持实体电源键息屏/亮屏与息屏低功耗降轨 |
| 🟡 | **USB-C 外接显示器**<br>`qcom_gpu` + `sia9177` | DisplayPort 1.4 Alt Mode（WCD9395 AUX + QMP PHY + 独立 DPU 双屏管线 + 原始 512B EDID 透传），支持扩展 / 镜像 / 仅第二屏，最高 **4K 60 Hz / 1440p 144 Hz** 多档调节（待实物外接屏反馈） |

### 2. 触控、按键、手写笔与磁吸键盘

| 状态 | 驱动 / 模块 | 详细规格与支持能力 |
| :---: | --- | --- |
| ✅ | **多点触控与键盘补弹**<br>`erhai_touch` + `erhai_tk_bridge` | **Novatek NT36536** 十指电容触控，支持四向旋屏坐标同步、息屏联动停扫降功耗、合盖霍尔智能防误锁，配套触摸键盘自动补弹桥接工具 |
| ✅ | **实体按键**<br>`erhai_btn` / `qcom_keys` | 完整支持实体电源键息屏/唤醒及音量加/减键 |
| ✅ | **原装磁吸键盘与触控板**<br>`erhai_pogo_kb` | 适配 **OPD2413 R11.8.1** 原装磁吸键盘、**PTP 精密触控板**（多指手势与高精度滚轮）、霍尔合盖状态联动，以及键盘分离后的**蓝牙模式鼠标桥接** |
| 🟡 | **原装手写笔与磁吸笔充**<br>`erhai_touch` + `sia9177` + `ErhaiPenBridge` | 支持 **16384 级压感**、倾角识别、掌压防误触、100ms 防粘笔、**CPS8601** 磁吸无线充电，配套无窗口原生 WinRT BLE 自动激活守护（支持 6 种笔型识别与新笔自动发现，待实物笔反馈） |

### 3. 无线网络、USB 扩展、电源与温控

| 状态 | 驱动 / 模块 | 详细规格与支持能力 |
| :---: | --- | --- |
| ✅ | **Wi-Fi 7 无线网卡**<br>`qcom_wlan` | 高通 **WCN7861** Wi-Fi 7（2.4 / 5 / 6 GHz，WPA2 / WPA3），完整固件自包含，无需手动提取 |
| ✅ | **蓝牙控制器**<br>`qcom_bt` | 高通 **WCN7861** 蓝牙 UART，支持经典蓝牙与 BLE，保留原机蓝牙 MAC 地址、配对持久化及待机唤醒自愈 |
| ✅ | **USB-C 扩展与调试**<br>`sia9177` + `android_winusb` | USB 3.0 外设与多功能扩展坞热插拔/开关竞态自愈、5 V OTG 供电；内置通用 ARM64 **Android ADB / Fastboot WinUSB** 驱动 |
| ✅ | **电池电量与快充**<br>`erhai_batt` + `sia9177` | ADSP PMIC GLINK 实时电量与功耗上报；双 **SC8547A** 电荷泵支持 **SuperVOOC / PPS** 快充及常规 USB PD 充电 |
| ✅ | **CPU / DDR 动态调频**<br>`qcom_cpupwr` + `qcom_ddrpwr` | 8 核全开（最高 **4.32 GHz**），原生 3 档 PEP 调频与 PSCI OSI 集群深睡；开机满频 **LPDDR5X 4.76 GHz** 并支持按负载动态调频 |
| ✅ | **6 大温区原生温控**<br>`qcom_thermal` | 完整上报 6 个独立 ACPI 温区（**SM8750 CPU**、**Adreno 830 GPU**、**Hexagon V79 NPU**、**SM8750 DDR**、**PM8550 Skin**、**PMIH010X USB**），支持实时温度读取与过热降频保护 |

### 4. 影音、传感器、算力与系统基础

| 状态 | 驱动 / 模块 | 详细规格与支持能力 |
| :---: | --- | --- |
| ✅ | **音频与手电筒**<br>`sia9177` | **AW88261** 四扬声器外放、内置麦克风录音、**PM8550** 闪光灯/手电筒控制 |
| ✅ | **传感器与自动旋屏**<br>`qcom_sensors` + `ErhaiAutoRotate` | 支持加速度计、陀螺仪、环境光感等 **9 路传感器**，联动系统四方向自动旋屏 |
| ✅ | **Hexagon NPU 算力**<br>`qcom_npu_mcdm` | 高通 **Hexagon V79 NPU** MCDM 驱动就绪，供系统与推理框架直接调用 |
| ✅ | **UEFI 与底层防护**<br>`qcom_smmu` + `erhai_gpt_guard` | 双机通用免测试模式 UEFI（`testsigning=No` 无水印）、SM8750 SMMU 总线映射与 **GPT 分区表防误写保护**驱动 |
| 🟡 | **前后摄像头**<br>`qcom_cam` | **SC1300CS** 后摄与 **SC820CS** 前摄可正常成像，后置摄像头连续自动对焦（CDAF/PDAF）待后续完善 |

---

## 源码目录

仓库已开源 UEFI 固件源码与核心驱动源码（不含 `17` Android ADB/Fastboot INF、`18` GPT 分区保护、`20` 配套桌面工具、安卓容器及各类一键安装/打包脚本）：

| 目录 | 说明 |
| --- | --- |
| `00_UEFI固件源码/` | SM8750 / Erhai UEFI 固件源码与 EDK2 `Mu_Basecore` |
| `01_SMMU总线驱动源码/` | `qcom_smmu` SMMU 总线映射驱动源码 |
| `02_屏幕背光驱动源码/` | `erhai_bl` 双 KTZ8868 背光驱动源码 |
| `03_触控与手写笔驱动源码/` | `erhai_touch` 触控/手写笔驱动与 `ErhaiPenBridge.cs` 源码 |
| `04_实体按键驱动源码/` | `erhai_btn` / `qcom_keys` 实体按键驱动源码 |
| `05_电池电量计驱动源码/` | `erhai_batt` 电池电量计驱动源码 |
| `06_音频功放快充与笔充驱动源码/` | `sia9177` 音频、快充、笔充与手电筒整合驱动源码 |
| `07_传感器驱动源码/` | `qcom_sensors` 传感器驱动源码 |
| `08_WiFi无线网卡驱动源码/` | `qcom_wlan` WCN7861 Wi-Fi 驱动源码 |
| `09_蓝牙驱动源码/` | `qcom_bt` WCN7861 蓝牙驱动源码 |
| `10_显卡与外接DP投屏驱动源码/` | `qcom_gpu` Adreno 830 KMD/UMD 与 DP 投屏源码 |
| `11_NPU神经网络驱动源码/` | `qcom_npu` / `qcom_npu_mcdm` NPU 驱动源码 |
| `12_CPU调频与低功耗驱动源码/` | `qcom_cpupwr` CPU 调频与低功耗驱动源码 |
| `13_DDR内存调频驱动源码/` | `qcom_ddrpwr` DDR 动态调频驱动源码 |
| `14_温控与热区驱动源码/` | `qcom_thermal` 温控与热区驱动源码 |
| `15_磁吸键盘与蓝牙桥接驱动源码/` | `erhai_pogo_kb` 磁吸键盘/触控板与蓝牙桥接源码 |
| `16_前后摄像头驱动源码/` | `qcom_cam` 前后摄像头驱动源码 |
| `shared_inc/` | 跨驱动公共头文件 |

---

## 发布文件

最新打包产物均托管在 [**Releases 页面**](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)，各版本详细改动请查阅 [CHANGELOG.md](CHANGELOG.md)。

| 文件 | 说明 |
| --- | --- |
| `Erhai-WoA-Drivers-Standard-*.zip` | 21 合 1 免测试模式标准驱动包（统一签名驱动 + 内嵌原厂固件 + 配套守护工具） |
| `erhai-uefi-*-rootdse-universal.zip` | 一加平板 2 Pro / OPPO Pad 4 Pro 双机通用免测试模式 UEFI 镜像 |
| `SHA256SUMS.txt` | 发布压缩包 SHA-256 完整性校验清单 |

---

## 说明与致谢

- **推荐系统版本**：本仓库全部驱动均在 **Windows 11 26H1（ARM64）** 环境下完成适配与实机验证，强烈建议使用 **Windows 11 26H1**，其它版本系统可能因内核或框架接口差异出现兼容问题。
- **外设反馈**：维护者暂缺原装手写笔与 USB-C 外接显示器实物，欢迎持有对应外设的用户在 [Issues](../../issues) 反馈实测结果。
- **版本配套**：驱动内核、用户态组件与签名目录按版本配套打包，建议整套更新，避免混用跨版本单文件。
- **免责声明**：本仓库仅提供社区维护的引导固件与硬件驱动，不分发任何 Windows 系统镜像；刷写与系统部署请提前备份数据并自行承担风险。
- **致谢**：
  - 特别感谢 [**AnyLaySys**](https://github.com/AnyLaySys) 开源的一加 Ace 5 Pro 项目（[woa_oneplus_ace5_pro](https://github.com/AnyLaySys/woa_oneplus_ace5_pro) 与 [uefi_oneplus_ace5_pro](https://github.com/AnyLaySys/uefi_oneplus_ace5_pro)），本项目在 SM8750 平台驱动框架、多模块实现与 UEFI/ACPI 架构上大量参考并借鉴了其开源成果。
  - 感谢 [**yzddmr6**](https://github.com/yzddmr6) 团队在一加平板 2 Pro（`erhai`）主线 Linux 与硬件研究方面的开源资料。
  - 感谢 **Mesa 3D**（Turnip / Zink）与 **Windows on Arm** 社区开发者；第三方许可与组件声明见 [NOTICE.md](NOTICE.md)。
