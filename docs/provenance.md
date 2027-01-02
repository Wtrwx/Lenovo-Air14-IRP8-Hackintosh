# 来源与修改范围

从 `v2026.11.26` 起，预编译 EFI 作为 GitHub Release 附件提供。附件中的 `THIRD-PARTY.md` 列出各组件的版本与对应源码，`licenses/` 收录上游许可和声明。公共配置使用空白设备标识，显卡运行时和内置音频所需的 Apple 载荷由各自上游按需安装。内置数字麦克风采用 IntelSSTDMIC 1.0.3 与 Air14 补丁，EFI 同时附带 IntelSSTDMIC 与随驱动嵌入的 Intel SOF 固件许可。[EFI 发布说明](efi-release.md) · [IntelSSTDMIC 来源与构建](../sources/IntelSSTDMIC)

显卡代码基于 WhateverXe `0.8.3`（`f26a36880c49ea1063393d943527808c0f38feca`）和 Air14 R4，移植上游 `0.8.7` 的 H.264 VDEnc 转换与精确驱动校验。实机使用官方 WhateverXe Graphics `v0.4.6`（含 `AppleIntelTGLCompat 0.8.1`）。原始许可与版权保留于 `sources/WhateverXe/LICENSE.txt`。[WhateverXe 0.8.3](https://github.com/b00t0x/WhateverXe/tree/0.8.3) · [WhateverXe 0.8.7](https://github.com/b00t0x/WhateverXe/tree/0.8.7) · [Graphics v0.4.6](https://github.com/b00t0x/WhateverXe-Graphics/releases/tag/v0.4.6)

在 WhateverXe `0.8.3` 基础上，本机选择性保留与集成的修改主要包括：

- 显式 `-wex-edp-hdmi-only` 策略保留通过固件准入的内屏和固定 HDMI；原 `-wex-edp-panel-only` 保留为恢复策略（内部面板 EDID 识别则由 `0.8.3` 原生 OpRegion Mailbox 5 承接）。
- HDMI 根据 EDID 能力调整源端时钟上限，通过 SCDC 协商 HDMI 2.0；为标准 SCDC 请求补充有界的真实 GMBUS 就绪轮询，修正 SDR 深度和颜色数据包配置。寄存器定义参考 Linux i915。
- 保留符合条件的 eDP 固件 `CTL2 bit3` handoff 状态，区分内屏与外部接口的控制字段。
- 接受 framebuffer 映射最后不足一整页且满足 64 B 对齐的合法范围，并保留完整映射范围检查。
- 结合上游 `0.8.3` 的掉电/唤醒恢复（`restoreAfterPowerLoss`、`deferRearm`、`finishDisplay13SystemWake`、`restoreGGTT`、`SystemSleepEvents`、`TGLRecovery`）补充停用游标、退场路径、`VBL path->fb` 校验与多输出电源释放保护。
- R4 累积包含精确匹配的 Tahoe 驱动上的 RCS/CCS 共享渲染域复位、完整复位掩码、有界等待、以及无 ring 挂起报告时的 GT 唤醒计数处理。
- VDEnc 转换只作用于已通过原生绑定的媒体命令段，保留原资源地址和原生提交逻辑。源码保留上游的命令包、提交适配和原始驱动字节校验测试。
- 源码还移植了 WhateverXe 0.8.7 的 GPU 队列等待、Metal 纹理复制和堆纹理深度读回修正，保留三项修正各自的原始驱动校验与启动条件。[队列等待](https://github.com/b00t0x/WhateverXe/commit/3dff3cdcbba3ae649742554fffc61516bd7bde86) · [内核导入](https://github.com/b00t0x/WhateverXe/commit/15488e28739090c58ef395be5e55bb9c384f4ce5) · [纹理复制](https://github.com/b00t0x/WhateverXe/commit/c3efafc4f306341f81bfe5ae4a3f2079ed5c6a3d) · [深度读回](https://github.com/b00t0x/WhateverXe/commit/ac070caa9f9828c2b717ce3b41169e5157032937)
- GPU 预览第 2 版修复 Air14 机身 HDMI 重连时的旧路径与游标清理，并允许重试尚未完成的释放。精确匹配的原生空 DDI 电源释放会在无所有权和无计数时直接返回。源代码回归涵盖同一显卡上的其他显示管线。[实机验证](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05-gpu-preview.2)
- GPU 预览第 4 版在 Air14 物理 `8086:A7A0` rev `0x04`、Tahoe 和匹配的显卡驱动上，试用 RCS 完成标记写回的缓存刷新替代路径。原生地址、标记和独立通知保留，回归测试使用接收方本地的原生驱动。[发行说明](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05-gpu-preview.4)
- 参照 Linux i915 的双像素时钟要求，修正 Display 13 watermark 的时钟单位换算，保留带宽、时序与实际读回保护，以适配内屏 120Hz 与外屏 144Hz。
- `-wex-video-progressive-fix` 路径继续作为实验选项。R2 通过 228 项 CPU/mock 回归测试，R3 通过 229 项。

## A14RQ01

本版从 [12 月 10 日的 HDMI 预览包](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2) 更新显卡驱动和启动配置，沿用其无线、音频、触控板组件与许可证。电源管理组件通过[独立工具](air14-power.md)按固件匹配。

- 参考 [WhateverXe #172 的分析](https://github.com/b00t0x/WhateverXe/issues/172#issuecomment-8019083786) 和 [91270 的队列恢复实现](https://github.com/91270/WhateverXe/commit/3622118b314b60e86cadb08072491c46fc1ed6cf)，适配单活动列表的渲染队列重放和引用计数检查。保留本分支的共享渲染域复位与完成标记处理。多列表、跨引擎和归属不明的任务仍交给原驱动。
- 首次检测提交队列时，若至少有两个空位，保留归属和游标检查，省去完成标记和依赖读取。只剩一个空位、队列已满或等待后重试时，执行完整检查。
- 光标尺寸切换和 HDMI 资源释放增加回归测试。光标测试参考上游的[管线检查](https://github.com/b00t0x/WhateverXe/commit/3788780ba83aaf04ee3080063963905e796fb6a1)、[并发回放](https://github.com/b00t0x/WhateverXe/commit/b8f2b490e36da2f6cf6a28d2988f8b9d32f9982a)和[像素时钟检查](https://github.com/b00t0x/WhateverXe/commit/ecf48b2736a225211e77eac5907598c07ae4c8e8)。本版保留 Air14 的显示路径归属检查。

[显卡源码校验清单](graphics-source-sha256.json)中的相对路径以 `sources/WhateverXe/` 为根目录。预览版的安装和回退步骤见 [A14RQ01](efi-release.md#a14rq01)。

## 无线、音频和早期预览

GPU 预览第 3 版使用 BlueToolFixup 2.7.3 的 A2DP 分支和 `-btlfxa2dpcheck`，处理部分 Intel 控制器在 AirPods 快速重连时的时钟检查失败。BrcmPatchRAM 的合并提交和该分支中的 `BlueToolFixup.cpp` 字节一致。[预览二进制来源](https://github.com/hexxyan/BlueToolFixup-FixA2DP/tree/d8bd62a781d04f5593d03258f4092ec9403e7805) · [官方合并提交](https://github.com/acidanthera/BrcmPatchRAM/commit/9fa6e54d8528b141354735f7ca2381c3e0aa2a9c)

合并预览使用同一发行版的 Tahoe `ForbiddenItlwm 0.7.0-beta.3` 和 `BTLEAdvFixup 0.9.12`，并包含蓝牙固件空闲挂起和麦克风恢复更新。[无线版本](https://github.com/retropineaple/ForbiddenItlwm/releases/tag/v0.7.0-beta.3) · [蓝牙版本](https://github.com/lshbluesky/IntelBluetoothFirmware/releases/tag/v2.5.4) · [Air14 音频补丁](../sources/IntelSSTDMIC)

合并预览第 2 版的 `A14VD.kext` 从该标签的 WhateverXe 源码构建。驱动在 HDMI 模式设置前补读缺失的 EDID 扩展块，并在从 Sleep 转为 Doze 前检查共享显示电源恢复。[发布记录](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2) · [驱动源码](../sources/WhateverXe)

## 视频与工具

`sources/Air14Video` 提供 AV1 硬件解码工具及应用接入源码。其构建使用 dav1d `1.5.1` 的码流解析与 Intel media-driver 的 AVP CDF 表，遵循各自的上游许可。发布附件提供独立运行所需的二进制与许可。[来源、构建与验证](../sources/Air14Video)

`tools/` 中新增的可复现用户态工具按仓库 BSD-3-Clause 许可提供：

- `patch_tgl_vadriver_h264.py`：仅通过偏移验证和二进制补丁脚本输出针对 stock `WhateverXe-Graphics v0.4.4` 的 H.264 修复或软件回退包，仓库内不包含任何 Apple 二进制载荷。
- `verify_vt_h264.mm` 与 `run_verify_vt_h264.py`：基于 macOS 公开 `VideoToolbox` / `CoreVideo` / `ImageIO` 框架的独立画质、码率与 H.264 Annex-B Slice QP 校验工具。
- `patch_intelbtunified_ax211_fw.py`：依据 [laguillo/IntelBTUnified](https://github.com/laguillo/IntelBTUnified) (`v1.0.1`, GPL-3.0-only) 的 `_fwList` 结构，由用户本地的 `IntelBluetoothFirmware 2.5.3` 提取 AX211 较新固件，替换对应槽位。当前 EFI 使用上游 `IntelBluetoothFirmware 2.5.3`，修补后的 `IntelBTUnified` 由使用者本地生成。
- `prepare_efi_extras.py`：由用户下载并校验 `USBToolBox` 和 `ECEnabler`，启用 USB 端口映射与电池支持所需的配置。
- `make_hidpi_override.py` 与 `fix_panel_edid.py`：本地生成显示覆盖与校验修正 plist 的辅助脚本，包含 HiDPI/LoDPI 碰撞拒绝与数量预警。

## 2027-01-01 更新（触控板 GPIO、无线与唤醒）

- **触控板 GPIO 中断**：基于上游 [VoodooI2C](https://github.com/VoodooI2C/VoodooI2C)（`dc1d2df5c415fad1d9652da1899b2f00aa72c574`）、[VoodooGPIO](https://github.com/VoodooI2C/VoodooGPIO)（`fa247b01d4bd581638b7da556a82d6449052d578`）、[VoodooI2CHID](https://github.com/VoodooI2C/VoodooI2CHID)（`4b55c7bd08ca9b74e8726989f9add5a6724b3e62`）与 [VoodooInput](https://github.com/acidanthera/VoodooInput)（`d897813718c2ef9ad143b6a86240fe52dcb1693e`），仅附带 `sources/VoodooI2C-Air14/patches/voodoogpio-intel-irq-init.patch` 与 `IOPCIMatch = 0x51e88086` 两处最小加固。[构建与验证](../sources/VoodooI2C-Air14)
- **无线与蓝牙**：当前模板采用 Tahoe 版 `ForbiddenItlwm 0.8.0-alpha.2` 与 `BTLEAdvFixup 0.9.15`（沿用 `IntelBluetoothFirmware 2.5.4` 与 `BlueToolFixup 2.7.3`）。[ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)
- **唤醒与 S0ix**：实机配合上游 `S0ixStandby 0.13.1` 与 `DeepIdleInputWake 1.1.1`（公开仓库不提交其二进制），并新增针对 Air14 DSDT 的 Darwin 专用 `SSDT-AIR14-GUAM.dsl` 与 `SSDT-AIR-I2C.dsl`。[实机记录](status-2027-01-01.md)

ACPI 中的 PNLF、GPIO/polling 触控板、GUAM 唤醒、`_Q36` `SystemCMOS` 修复和亮度热键 SSDT、I2C 匹配注入器及文档同样按仓库 BSD-3-Clause 许可提供，不包含整机固件表、SMBIOS 身份或面板原始转储。

## 2027-01-02 更新（ACPI `_Q36`、S0ix 与 `XeCompilerAdapter` `#406`）

- **`ACPI/SSDT-AIR14-Q36.dsl`**：针对 Lenovo Air14 IRP8 DSDT 的 Darwin 专用方法覆盖，与严格限定的单次 `_Q36 → XQ36` 重命名配合消除 `SystemCMOS` `AE_NOT_EXIST`。[实机记录](status-2027-01-02.md)
- **`tools/patch_xe_compiler_adapter.py`**：参考上游 `WhateverXe#406` 与 `AbyanDimas/HPCamFix` 的 68 字节 `_xe_serialized_state` 校验补丁思路，按本仓库 BSD-3-Clause 许可仅以 Python 脚本形式提供。公开仓库不包含 `WhateverXe-Graphics` / Apple 二进制载荷、本地 `AMFIAnchor` 信任锚 kext、签名证书或任何私钥。
- **S0ix 遥测参数**：本机在上游 `S0ixStandby 0.13.1` 下实测附加 `-s0ixishpm s0ixishdelay=240 -s0ixpmtdump`，公开配置模板不默认附加实验性 `-s0ix*` 启动参数。
- **`sources/Air14Video/autoload/` 与 `tools/patch_tgl_mtldriver_codec_loader.py`**：按本仓库 BSD-3-Clause 许可提供 `air14_codec_loader.c`、`air14_av1_autoload.c`、`Air14AV1.Info.plist` 及 `impostor.dylib` `LC_LOAD_WEAK_DYLIB` 修补脚本。其中 `xevpx-vp8-only-iokit-guard.patch` 针对上游 [AbyanDimas/XeVPx](https://github.com/AbyanDimas/XeVPx)（提交 `1d3d830fc3cf69b74a56d5bcccdfc9885ff63d09`，MIT License）；另曾评估 [AbyanDimas/XeAV1](https://github.com/AbyanDimas/XeAV1)（提交 `2df1cc8aac4d659af03c23b410b4b843a4c54918`），因实机逐帧比对存在偏差未采用，改由本仓库 `dav1d 1.5.1 + Intel AVP` 方案提供 AV1 硬解。公开仓库不包含任何 Apple 二进制载荷、第三方编译产物、签名证书、私钥或本地 `AMFIAnchor` 信任锚 kext。

`sources/SMCProcessor` 基于 Acidanthera VirtualSMC 1.3.8 的 SMCProcessor 和公开 SDK，保留原许可、版权及上游文件校验值，仅启用 Intel family 6 model BA 的 DTS 温度路径。
