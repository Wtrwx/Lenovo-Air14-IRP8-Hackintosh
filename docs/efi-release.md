# EFI 下载与安装

| 适用项 | 本次基线 |
| --- | --- |
| 机型 | Lenovo 小新 Air14 IRP8 |
| 处理器与核显 | Core i5-1340P / Iris Xe `8086:A7A0` |
| 屏幕 | `E6F:1416`，2880 × 1800 |
| Wi-Fi / 蓝牙 | Intel AX211，`8086:51F1` / `8087:0033` |
| macOS | Tahoe 26.7.2（25G332） |
| OpenCore | 1.0.8 |

## A14RQ01

[下载 EFI ZIP](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.28-gpu-preview.1/Air14-IRP8-Tahoe-25G332-EFI-A14RQ01.zip) · [下载 SHA256SUMS.txt](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.28-gpu-preview.1/SHA256SUMS.txt) · [发行说明](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.28-gpu-preview.1) · [对应配置](../config/Air14-IRP8-Tahoe-25G332.plist)

这是针对 Tahoe 25G332、物理核显 `8086:A7A0` rev `04` 和匹配图形驱动的预览版。它在 12 月 10 日的 HDMI 预览包基础上更新 WhateverXe 和启动配置，保留无线、触控板、音频、HDMI 唤醒及低延迟 H.264 支持。启动菜单保留 2 秒，默认关闭 `-v` 和 `-wex-display13-trace`。公开配置沿用 `SetApfsTrimTimeout = -1`，未套用单台机器的 SSD 设置。

1. 将本版 ZIP 和校验文件放在同一目录，运行 `shasum -a 256 -c SHA256SUMS.txt`。解压后在含有 `EFI` 的目录运行 `shasum -a 256 -c EFI-SHA256SUMS.txt`，再继续修改文件。
2. 按[通用安装步骤](#通用安装步骤)补齐机器标识、USB 和电池依赖、可选音频和 Graphics `v0.4.6`。需要 Air14Power 0.2.2 时，在准备好的 EFI 副本上按[电源管理说明](air14-power.md)选装。电池与平台 ACPI 适配需要目标机 DSDT 匹配。用 `ocvalidate` 复核最终配置。
3. 保留一份能启动的 EFI，在独立介质上试装。检查 `Kernel → Add` 只启用一份 WhateverXe，路径为 `A14RQ01.kext`。旧版的 `A14VD.kext` 不能与之同时启用。

### 核验与回退

驱动版本仍显示为 `0.8.3`。本版可执行文件的 UUID 为 `891DA9DF-9D32-3251-9062-77E0E6C2E7CB`，SHA-256 为 `3f49038d6fb060eaac0ea374fe1cd4e9b6bad50faaea7082272e9a6ac31063f0`。

```sh
shasum -a 256 EFI/OC/Kexts/A14RQ01.kext/Contents/MacOS/WhateverXe
ioreg -l -d 1 -w 0 | grep -E '"TGLRender(QueueReplay|TimeoutRecovery|ReplayTail|DomainReset)Ready"'
```

第二条命令在试装启动后运行。匹配本版的配置预期返回四项 `Yes`，表示相关驱动路径已就绪。若缺项，请核对实际启动的 EFI、系统版本、Graphics 和启动参数。

- 本版保留 `-wex-air14-rcs-stamp`，并启用 `-wex-air14-rcs-recovery`、`-wex-air14-replay-tail` 和 `-wex-air14-rcs-queue`。队列重放需要前面的功能和驱动检查都通过。
- 只停用单队列重放时，从 `boot-args` 移除 `-wex-air14-rcs-queue`，重新校验配置后重启。要恢复全部旧行为，使用已备份的整套 EFI，或按原流程准备[前一版 HDMI 预览](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2)。
- 同一显卡驱动已在内屏 120 Hz 上完成启动、光标、轻点和窗口动画短测。预览 ZIP 经过离线配置和依赖检查。此前的双屏唤醒记录属于旧版，A14RQ01 仍需验证 HDMI 热插拔、长睡眠及真实 GPU 挂起后的恢复。[已知问题](known-issues.md) · [修改来源](provenance.md#a14rq01)

## 稳定版

下载预编译 ZIP 和发布页上的 `SHA256SUMS.txt`。ZIP 内含 `EFI/BOOT`、`EFI/OC`、组件来源及许可证。`A14VD.kext` 是本机从内置 EFI 启动并验证的驱动，保留 Air14 R4 的内屏路径并移植 WhateverXe 0.8.7 的 H.264 VDEnc 修正。[下载 EFI ZIP](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/download/v2026.12.05/Air14-IRP8-Tahoe-25G332-EFI.zip) · [发布与校验](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05)

## 通用安装步骤

1. 在下载目录运行 `shasum -a 256 --ignore-missing -c SHA256SUMS.txt`，再解压 EFI ZIP。
2. 在 `EFI/OC/config.plist → PlatformInfo → Generic` 填入自己原有的 `SystemSerialNumber`、`MLB`、`SystemUUID` 和 `ROM`。公开版将这些值留给使用者填写，机型为 `MacBookPro16,2`。使用 OpenCore 1.0.8 的 `ocvalidate` 校验编辑后的配置。[OpenCore iServices 指南](https://dortania.github.io/OpenCore-Post-Install/universal/iservices.html)
3. 要使用这台机器实测的 USB 端口映射、电池及内置蓝牙 USB 端口配置，在解压目录运行 `python3 prepare_efi_extras.py EFI`。脚本从上游下载并校验 `USBToolBox 1.2.0` 与 `ECEnabler 1.0.6`，启用它们和包内的 Air14 端口映射，并保留修改前的配置。[USBToolBox](https://github.com/USBToolBox/kext/releases/tag/1.2.0) · [ECEnabler](https://github.com/averycblack/ECEnabler/releases/tag/1.0.6)
4. 需要麦克风时，在解压目录完成下方的[音频准备](#启用麦克风)，然后用 OpenCore 1.0.8 的 `ocvalidate` 校验最终配置。
5. 备份现有 EFI，把准备好的 `EFI` 目录复制到 FAT32 EFI 分区。先由固件启动菜单选定引导设备，再测试 macOS 启动。发布配置的 `LauncherOption` 为 `Disabled`，适用于从单独的试装引导入口启动。
6. 使用本版 EFI 启动前，按上游说明安装配套的 `WhateverXe Graphics v0.4.6`。A14RQ01 使用 `A14RQ01.kext`，稳定版使用 `A14VD.kext`。两版均保留 H.264 低延迟硬编适配。[Graphics v0.4.6](https://github.com/b00t0x/WhateverXe-Graphics/releases/tag/v0.4.6) · [图形配置](setup.md)

独立 `air14-av1` 工具用于在本地 AV1 MP4/MOV 文件上执行硬件解码。已有样片验证和依赖说明见工具文档。[AV1 使用说明](../sources/Air14Video)

公开包中的 HFS 驱动为 `OpenHfsPlus`，图形签名配套为 `AMFIAnchor 0.1.2` 和上游的 `AMFIAnchorInjector`。[AMFIAnchor](https://github.com/b00t0x/AMFIAnchor/tree/0.1.2)

测试隔空投送时将 Mac 连到 Wi-Fi，打开两端的 Wi-Fi、蓝牙和接收权限。先用小文件各发一次。状态记录中的双向成功来自上述机型的实机。公开 ZIP 通过 `ocvalidate` 和文件校验，需要按实际机器完成启动及外设验收。[实机记录](status-2026-11-26.md) · [Apple 隔空投送说明](https://support.apple.com/zh-cn/guide/mac-help/mh35868/mac)

## 启用麦克风

在 ZIP 解压目录运行以下命令。

```sh
python3 prepare_efi_extras.py EFI --audio
```

脚本从上游下载并校验实测版本 `SimpleHDA 1.0.0`，启用它与包内的 `IntelSSTDMIC`。加载顺序为 `Lilu → AppleALC → IntelSSTDMIC → SimpleHDA`。AppleALC 继续使用本机布局 `101`，Intel SST 使用 ADL SOF 固件和布局 `4`。SimpleHDA 的 AppleHDA 载荷由上游提供。[SimpleHDA 1.0.0](https://github.com/laobamac/SimpleHDA/releases/tag/v1.0.0) · [IntelSSTDMIC 构建说明](../sources/IntelSSTDMIC)

重启后先拔掉耳麦，在「系统设置 → 声音 → 输入」选择内置麦克风并录一段，随后插入 3.5 mm 耳麦测试外接输入。要回到音频准备前的配置，可将 `EFI/OC/config.before-audio.plist` 恢复为 `config.plist`。若只需停用数字麦克风，可在 `Kernel → Add` 禁用 `IntelSSTDMIC.kext`，保留 `SimpleHDA` 和 `AppleALC` 供 3.5 mm 耳麦使用。[实机记录](status-2026-11-27.md)

## 上游更新试装

合并预览第 2 版重新构建了 `A14VD.kext`，加入 HDMI 唤醒修复。包内包含 Tahoe 版的 `ForbiddenItlwm 0.7.0-beta.3`、`BTLEAdvFixup 0.9.12`、`IntelBluetoothFirmware 2.5.4` 和 `IntelSSTDMIC 1.0.6-air14-imic`，图形配套使用 `WhateverXe Graphics v0.4.6`。[合并预览下载与校验](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2) · [上次合并预览](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.1)

填写本机标识后，执行 `python3 prepare_efi_extras.py EFI` 启用 Air14 的 USB 端口映射。需要内置麦克风时，再执行 `python3 prepare_efi_extras.py EFI --audio` 安装 SimpleHDA `1.0.0` 并启用新版麦克风驱动。用 OpenCore 1.0.8 的 `ocvalidate` 校验最终配置后，从固件启动菜单选择试装入口。

本机修复版在 HDMI 外屏 144 Hz、内屏 120 Hz 下通过两次短时唤醒。发布包从公开源码构建，经过回归测试和 OpenCore 配置校验。长睡眠和 DarkWake 仍待实机验证。[已知问题](known-issues.md#外接显示与睡眠)

## 早期 GPU 预览

GPU 预览第 4 版默认启用 `-wex-air14-rcs-stamp`，试用 Intel `8086:A7A0` rev `0x04` 的渲染队列完成指令调整。该版包含机身 HDMI 重连以及启用 `-btlfxa2dpcheck` 的 BlueToolFixup 2.7.3。请从该版发布页下载对应 ZIP 和校验文件。可从 `boot-args` 移除 `-wex-air14-rcs-stamp` 来停用本次试验。[GPU 预览第 4 版](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05-gpu-preview.4) · [上一版 EFI](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.05-gpu-preview.3)
