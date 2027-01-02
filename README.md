# Lenovo Air14 IRP8 Hackintosh

联想小新 Air14 IRP8 的预编译 EFI、macOS 适配源码与配置工具。显卡基于 Air14 的 WhateverXe R4，保留从 0.8.7 移植的低延迟 H.264 支持，配套使用 Graphics `v0.4.6`。[WhateverXe](https://github.com/b00t0x/WhateverXe) · [WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics)

## EFI 下载

**12 月 28 日 · A14RQ01 显卡预览版**，适用于 i5-1340P、AX211 和 macOS Tahoe 26.7.2（25G332）。针对 GPU 复位后桌面持续卡顿调整渲染队列恢复，处理光标尺寸切换时的显示冲突，保留 HDMI 重连、唤醒及低延迟 H.264 适配。启动菜单等待缩短至 2 秒。实机已用同一驱动启动并短测内屏 120 Hz，双屏热插拔及真实挂起后的恢复仍待验证。

[下载 A14RQ01 EFI ZIP](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.28-gpu-preview.1/Air14-IRP8-Tahoe-25G332-EFI-A14RQ01.zip) · [SHA-256](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.28-gpu-preview.1/SHA256SUMS.txt) · [发布说明](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.28-gpu-preview.1) · [安装与回退](docs/efi-release.md#a14rq01) · [配套配置模板](config/Air14-IRP8-Tahoe-25G332.plist)

### 稳定版

**Air14 IRP8 · i5-1340P / AX211 · macOS Tahoe 26.7.2（25G332）**。发行包包含 OpenCore、内屏修复版 WhateverXe、内置麦克风驱动和 SHA‑256 校验文件。使用前请填写自己的设备标识并安装音频与图形依赖。发布页另附独立 WhateverXe 驱动和 AV1 工具。[下载 EFI ZIP](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.05/Air14-IRP8-Tahoe-25G332-EFI.zip) · [GitHub 发布](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05) · [安装与适用范围](docs/efi-release.md)

### 电源管理与早期预览

Air14Power 0.2.2 仍为独立选装包。实机已验证标准、养护和快充三档，养护在 EC 电量约 83% 时停止充电。均衡、安静和性能三档均已通过固件回读。使用 A14RQ01 时，先补齐 USB 和电池依赖，再按目标机 DSDT 匹配电池和散热适配。[电源管理试装发布](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.13-power-preview.1) · [安装与实测](docs/air14-power.md)

12 月 10 日的合并预览第 2 版加入 HDMI 唤醒修复。Air14 本机用内屏 120 Hz 和 HDMI 外屏 144 Hz 通过两次短时唤醒。预览包包含 Tahoe 版的 `ForbiddenItlwm 0.7.0-beta.3`、`BTLEAdvFixup 0.9.12`、`IntelBluetoothFirmware 2.5.4` 和 Air14 的 `IntelSSTDMIC 1.0.6` 移植。[下载 EFI ZIP](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.10-driver-preview.2/Air14-IRP8-Tahoe-25G332-EFI-HDMI-Wake.zip) · [发布与校验](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2) · [试装步骤](docs/efi-release.md#上游更新试装)

12 月 5 日的 GPU 预览第 4 版试用渲染队列完成指令的缓存刷新调整，包含此前的 HDMI 重连和 AirPods A2DP 修正。[发布记录与校验](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05-gpu-preview.4)

## 硬件与验证范围

| 项目 | 本机配置 |
| --- | --- |
| 机型 | Lenovo 小新 Air14 IRP8 |
| CPU | Intel Core i5-1340P |
| GPU | Intel Iris Xe，PCI ID `8086:A7A0`（rev `0x04`） |
| 内存 | 16 GB |
| 内屏 | 2880 × 1800，面板标识 `E6F:1416` |
| 系统 | macOS Tahoe 26.7.2，Build 25G332 |

验证仅覆盖这台机器和上述系统；同名机型的其他面板、固件及硬件组合需要重新核对。

## 当前状态

| 功能 | 状态 |
| --- | --- |
| 内置盘 OpenCore 启动、默认 macOS | 已验证静音快速启动（`Timeout=3`、`Target=0`、无 `-v`），并记录 ESP FAT32 LFN 修复与 `fsck_msdos -n` 校验要点。[2027-01-01 更新](docs/status-2027-01-01.md) |
| CPU 型号显示 | 已验证：`Intel Core i5-1340P`（`ProcessorType=3842` + `RestrictEvents`） |
| 显卡核心（Air14 R4 + VDEnc + `Graphics v0.4.6`） | 已从内置 EFI 启动并确认内屏恢复 120 Hz。保留 Air14 的 eDP、睡眠恢复和 RCS/CCS 复位适配；已补充 `XeCompilerAdapter` `#406` 计算管线修补脚本（含 `#273` 风险提示）。长周期 GPU 队列挂起仍在追踪 |
| 背光调节 | 已验证，使用 `SSDT-AIR-PNLF` 与匹配的面板配置 |
| 内屏 120Hz & HiDPI | 已验证：`1440 × 900 HiDPI @ 120Hz`（`0.8.3` OpRegion Mailbox 5 原生识别面板 EDID） |
| 机身 HDMI 输出 & HiDPI | 已实测 `3840 × 2160`（UI `1920 × 1080 HiDPI @ 144Hz`）与内屏 `120Hz` 同屏工作；已修复显示模式过多导致的设置卡死与 HiDPI 碰撞 |
| H.264 硬件编码 / 解码 | 原生低延迟硬编已通过 720p 60 帧与 1728×1080 24 帧验证，均输出 P 帧。标准硬编和硬解已有此前实机记录 |
| AV1 / VP9 / VP8 硬件解码 | 已实现系统级 VideoToolbox 全格式硬解（`8086:A7A0` Tahoe `25G332`）：原生保留 H.264、HEVC 8/10-bit 与 VP9 P0/P2，`Air14AV1.bundle`（AV1 8/10-bit `12/12`）与 `XeVPx.bundle`（VP8 `8/8` MFX）通过 `Air14CodecLdr` 自动注册，无需手动 `dlopen`；浏览器长时播放压测与 HEVC/VP9/AV1 硬编仍待补齐。[构建与使用](sources/Air14Video) · [2027-01-02 更新](docs/status-2027-01-02.md) |
| Wi-Fi / 蓝牙 | 当前配置模板使用 `ForbiddenItlwm 0.8.0-alpha.2`、`BTLEAdvFixup 0.9.15`、`IntelBluetoothFirmware 2.5.4` 与 `BlueToolFixup 2.7.3`，已在内置盘重启后确认加载且 `en0` 可用；AirPods 双设备并发与长睡眠回连继续观察 |
| 隔空投送 | 内置 EFI 启动后，macOS 日志记录发送和接收各成功一次 |
| 电池 | 电量与充电器拔插状态切换已验证（`ECEnabler` + `SMCBatteryManager`）。标准、养护、快充已在独立试装版通过固件回读。[电池试装](docs/air14-power.md) |
| 触控板 | 已验证 `SYNA2BA6` GPIO 中断模式（`VoodooGPIOTigerLakeLP`、`gpioPin=81`、`gpioIRQ=8`、`I2C1` 未绑定）；保留 polling SSDT 与注入器作为回退 |
| 开合盖与睡眠唤醒 | 集成 `WhateverXe 0.8.3` 唤醒恢复、`SSDT-AIR14-GUAM`（唤醒 `RPL1` 恢复）与 `SSDT-AIR14-Q36`（消除 `SystemCMOS` `AE_NOT_EXIST`），本机已加载 `S0ixStandby 0.13.1` 与 `DeepIdleInputWake 1.1.1` 并完成 9.87 小时整晚合盖唤醒（`1.185 s`）；S0ix 全场景仍在验证 |
| 摄像头 | 原生 UVC 实际预览、应用访问和 90 秒持续采集已验证；IR 红外与通话长期压测待补 |
| USB-C DP Alt Mode 视频输出 | 未解决；与普通 USB、Thunderbolt 分别验证 |
| 麦克风 | 内置 Intel SST 数字麦克风与 3.5 mm 耳麦均已实测录音。[音频配置](docs/efi-release.md#启用麦克风) · [实机记录](docs/status-2026-11-27.md) |
| 电源键 / Fn | 原生亮度键、Insert/Print Screen 已改用 EFI `SSDT-BKEY`；更多组合键与 `Fn+Q` 待验证 |
| CPU 温度与散热 | Raptor Lake-P DTS 读数与负载变化已验证。独立试装版支持按需读温及均衡、安静、性能档，风扇 RPM 读数待验证。[散热试装](docs/air14-power.md#cpu-温度和散热档位) |
| Thunderbolt | 普通 USB 扩展坞设备可枚举；NHI、热插拔和雷电设备未验证 |
| Apple 账户 | 系统设置登录与 iCloud 账户保存已验证；App Store 下载及 Siri 待验 |

本轮 ACPI `_Q36` 修复、整晚睡眠/S0ix 与 `XeCompilerAdapter` `#406` 修补记录，以及此前触控板 GPIO 中断、无线升级、CPU 名称显示与图形进展。[2027-01-02 更新](docs/status-2027-01-02.md) · [2027-01-01 更新](docs/status-2027-01-01.md) · [2026-11-26 更新](docs/status-2026-11-26.md) · [2026-11-25 更新](docs/status-2026-11-25.md) · [已知问题](docs/known-issues.md)

## 仓库内容

- 提供与本次 EFI 对应的 Air14 R4、VDEnc 移植、`AppleIntelTGLCompat 0.8.1` 源码和回归测试。[WhateverXe 源码](sources/WhateverXe)
- [sources/Air14Video](sources/Air14Video) 提供独立 AV1 硬解工具、系统级自动加载 shim 与 `XeVPx` IOKit VP8-only 补丁（`autoload/`）、Chromium 接入补丁以及 VP9 解码和低延迟 H.264 编码的实验源码。
- [sources/SMCProcessor](sources/SMCProcessor)：保留 VirtualSMC 的 Raptor Lake-P 温度插件源码、构建方式和能力边界。
- [sources/VoodooI2C-Air14](sources/VoodooI2C-Air14)：`SYNA2BA6` GPIO 中断模式所用的上游提交基线、`VoodooGPIOIntel::start()` 遗留中断清理补丁及 `I2C0` 匹配收窄说明。
- [ACPI](ACPI)：背光（`SSDT-AIR-PNLF`）、触控板 GPIO 中断（`SSDT-AIR-I2C`）及 polling 回退（`SSDT-AIR-I2CP`）、唤醒 PL1 修复（`SSDT-AIR14-GUAM`）、`H_EC._Q36` `SystemCMOS` 修复（`SSDT-AIR14-Q36`）及原生亮度键（`SSDT-BKEY`）的自定义 SSDT 源码。
- [config](config)：OpenCore 配置片段与 I2C 匹配注入器的 Info.plist。
- [IntelSSTDMIC 适配](sources/IntelSSTDMIC) 提供内置数字麦克风修复补丁与构建说明。
- [tools/patch_tgl_mtldriver_codec_loader.py](tools/patch_tgl_mtldriver_codec_loader.py)：向原版 `AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/impostor.dylib` 的 Mach-O header 零填充区注入 `LC_LOAD_WEAK_DYLIB @loader_path/Air14CodecLdr` 的可复现修补脚本，配合 `sources/Air14Video/autoload/` 实现系统级 AV1 + VP8 硬解自动注册（需本地 `AMFIAnchor` 信任锚签名）。
- [tools/patch_xe_compiler_adapter.py](tools/patch_xe_compiler_adapter.py)：针对 `WhateverXe-Graphics v0.4.6` 的 `XeCompilerAdapter` `adapter.dylib` 可复现修补脚本（`WhateverXe#406`），放行 `maxTotalThreadsPerThreadgroup <= 1024` 等计算管线状态，修复 `Spotlight` / `mediaanalysisd` 编译失败与图标白屏卡顿（需用户本地 `AMFIAnchor` 信任锚签名）。
- [tools/patch_tgl_vadriver_h264.py](tools/patch_tgl_vadriver_h264.py)：针对 `WhateverXe-Graphics v0.4.4` 的 `AppleIntelTGLGraphicsVADriver.bundle` 修补脚本，支持保留低延迟 `0x400` 拦截的同时修复标准 H.264 硬件编码（`MEDIA_SURFACE_STATE.DW2`），或一键生成纯软件回退包。
- [tools/verify_vt_h264.mm](tools/verify_vt_h264.mm) / [tools/run_verify_vt_h264.py](tools/run_verify_vt_h264.py)：无外部依赖的 VideoToolbox H.264 编码画质（Y/U/V PSNR）、码率、Slice QP 解析与防挂起自检工具。
- [tools/patch_intelbtunified_ax211_fw.py](tools/patch_intelbtunified_ax211_fw.py)：将 `IntelBluetoothFirmware 2.5.3` 内较新的 `2026-01-28` / `2024-01-31` AX211 固件注入 `IntelBTUnified 1.0.1` 的可复现二进制修补脚本。
- [tools/fix_panel_edid.py](tools/fix_panel_edid.py)：为已核对的 `E6F:1416` 面板重算 DisplayID 校验，生成本地显示覆盖候选文件。
- [tools/make_hidpi_override.py](tools/make_hidpi_override.py)：生成零 LoDPI/HiDPI 碰撞的显示器 HiDPI `scale-resolutions` 候选文件，并在条目过多时提示 `MPDisplayMgr` 卡顿风险。
- [构建与配置说明](docs/setup.md)、[来源与修改范围](docs/provenance.md)。

预编译 EFI 通过 GitHub Releases 提供。配置模板须与对应版本的驱动目录一起使用。EFI 附件附有各组件的源码与许可说明。[稳定版模板](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/blob/84d9fd564bba9104ba8e1845628b5c7a4760d3b3/config/Air14-IRP8-Tahoe-25G332.plist) · [A14RQ01 模板](config/Air14-IRP8-Tahoe-25G332.plist) · [来源与修改范围](docs/provenance.md)

## 构建

需要 macOS、Xcode Command Line Tools、Python 3.9+、MacKernelSDK 和带开发资源的 Lilu。先阅读 [构建与配置说明](docs/setup.md)，在 `sources/WhateverXe` 中运行：

```sh
python3 tools/build.py --release --sdk /path/to/MacKernelSDK --lilu /path/to/Lilu.kext
python3 tools/test.py
```

CPU/mock 测试通过表示源码契约检查通过，不能替代完整真机硬件与长周期稳定性验证。

## 许可与致谢

使用 BSD-3-Clause 许可，见 [LICENSE.txt](LICENSE.txt)。WhateverXe 源码保留原项目的许可和版权，见其 [LICENSE.txt](sources/WhateverXe/LICENSE.txt)。第三方依赖各自遵循其原有许可。

感谢 [WhateverXe](https://github.com/b00t0x/WhateverXe)、[WhateverXe Graphics](https://github.com/b00t0x/WhateverXe-Graphics)、[XeVPx](https://github.com/AbyanDimas/XeVPx)、[IntelBTUnified](https://github.com/laguillo/IntelBTUnified)、[WhateverGreen](https://github.com/acidanthera/WhateverGreen)、[Lilu](https://github.com/acidanthera/Lilu)、[OpenCorePkg](https://github.com/acidanthera/OpenCorePkg)、[VirtualSMC](https://github.com/acidanthera/VirtualSMC)、[VoodooI2C](https://github.com/VoodooI2C/VoodooI2C) 及其贡献者。显卡适配的其他参考来源保留在 WhateverXe 的 README 中。
