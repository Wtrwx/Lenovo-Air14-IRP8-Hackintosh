# 构建与配置

匹配 Air14 IRP8、i5-1340P、AX211 与 Tahoe 25G332 的机器可从 GitHub Releases 下载预编译 EFI。[EFI 下载与安装](efi-release.md)

## 显卡源码（Air14 R4、VDEnc 和 A14RQ01）

`sources/WhateverXe` 保留基于 WhateverXe `0.8.3` 的源码、独立 CPU/mock 测试、睡眠唤醒/掉电恢复机制及本机适配修改。源目录中的英日 README 说明通用组件与要求；本仓库首页和已知问题描述 Air14 的实际验证范围。

安装 Xcode Command Line Tools，准备独立的 [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) 与 Lilu 开发资源。构建脚本要求 `Lilu.kext/Contents/Resources/Library/plugin_start.cpp` 存在；普通运行版 kext 未必附带这些资源。

```sh
cd sources/WhateverXe
python3 tools/build.py --release --sdk /path/to/MacKernelSDK --lilu /path/to/Lilu.kext
python3 tools/test.py
```

产物位于该源码目录的 `build/`。构建不会修改正在运行的 EFI，也不会安装 Apple 图形驱动。

复核 A14RQ01 源码时，可从仓库根目录运行以下命令。它会逐个检查清单中的文件，发现缺失或内容不同就退出。

```sh
python3 - <<'PY'
import hashlib, json, pathlib
root = pathlib.Path("sources/WhateverXe")
files = json.loads(pathlib.Path("docs/graphics-source-sha256.json").read_text())
for path, expected in files.items():
    if hashlib.sha256((root / path).read_bytes()).hexdigest() != expected:
        raise SystemExit(f"SHA-256 mismatch for {path}")
print(f"Verified {len(files)} files")
PY
```

工具链会在驱动中嵌入构建日期。使用支持 `SOURCE_DATE_EPOCH` 的 Clang 时，可在构建命令前设置 `SOURCE_DATE_EPOCH=1798372800`，对应本次驱动的构建日 2026-12-27。不同路径或工具链生成的 Mach-O UUID 可能不同。发布附件的校验值仅用于核验原件。

默认测试会跳过缺少外部输入的项目。要在已安装匹配 Graphics 的 Intel Mac 上单独验证渲染恢复，可在 `sources/WhateverXe` 目录运行以下命令。测试只读取本机驱动文件，不需要触发真实 GPU 挂起。

```sh
python3 tools/test.py --jobs 2 \
  --accelerator /Library/Extensions/AppleIntelTGLGraphics.kext/Contents/MacOS/AppleIntelTGLGraphics \
  --only tgl_render_queue_native --require tgl_render_queue_native \
  --only tgl_render_replay_tail_native --require tgl_render_replay_tail_native \
  --only tgl_render_timeout_native --require tgl_render_timeout_native
```

[A14RQ01 预览版](efi-release.md#a14rq01)使用 `A14RQ01.kext`，稳定版使用 `A14VD.kext`。两者均使用 `WhateverXeGraphicsABI = 1`，实测配套为 WhateverXe Graphics v0.4.6（内置 `AppleIntelTGLCompat 0.8.1`）。构建产物为 `WhateverXe.kext`，使用预览版模板时将其目录名改为 `A14RQ01.kext`。在 OpenCore 中保留 Lilu 和 AMFIAnchor 的载入顺序，停用旧 WhateverXe 和 WhateverGreen。系统设置与 SIP 要求见上游安装说明。[Graphics v0.4.6](https://github.com/b00t0x/WhateverXe-Graphics/releases/tag/v0.4.6) · [上游安装说明](../sources/WhateverXe/README.md#installation)

## `XeCompilerAdapter` 计算管线修补（`WhateverXe#406`）

macOS Tahoe `25G332` 搭配 `WhateverXe-Graphics v0.4.6` 时，原版 `XeCompilerAdapter.bundle/Contents/MacOS/adapter.dylib` 会在 `_xe_serialized_state` 拒绝设置 `maxTotalThreadsPerThreadgroup` 的 compute pipeline，造成 `Spotlight` / `mediaanalysisd` 大量 `(Metal) Compiler failed to build request`、`renderbox precondition failure` 及图标白屏卡顿。可使用仓库脚本生成修补后的**未签名**副本：

```sh
python3 tools/patch_xe_compiler_adapter.py \
  --src /path/to/stock-0.4.6/adapter.dylib \
  --dst ./adapter.patched.dylib
```

- **签名要求**：在 macOS Library Validation 下，`MTLCompilerService` 会拒绝 `ad-hoc` 签名（`codesign -s -`）。请使用本地自建并经 `AMFIAnchor` 锚定的证书链对输出文件签名（公开仓库不含任何二进制、证书或私钥）。
- **备份与缓存刷新**：替换 `/Library/GPUBundles/XeCompilerAdapter.bundle/Contents/MacOS/adapter.dylib` 前务必保留原版备份；安装后重启 `MTLCompilerService`、`Spotlight`、`iconservicesagent`、`mediaanalysisd`，必要时清理旧 `com.apple.Spotlight` Metal 缓存及 `/Library/Caches/com.apple.iconservices.store` 中换包前生成的占位缓存。
- **风险提示（`WhateverXe#273`）**：上游曾报告在 Raptor Lake `8086:A7A0` 放行 `mediaanalysisd` compute pipeline 可能触发周期性 `hardwareErrorEvent` GPU 挂起，请持续观察 GPU 日志并随时准备回退原版。

## 系统级全格式视频硬解自动加载（AV1 + VP8）

在原生 H.264 / HEVC 8&10-bit / VP9 P0&P2 硬解的基础上，可使用 [`sources/Air14Video/autoload/`](../sources/Air14Video/autoload) 与 [`tools/patch_tgl_mtldriver_codec_loader.py`](../tools/patch_tgl_mtldriver_codec_loader.py) 为所有加载 Metal / VideoToolbox 的应用自动注册 AV1 Main 8/10-bit 与 VP8 8-bit 硬解：

1. **构建统一弱加载器 `Air14CodecLdr`**（仅链接 `libSystem.B.dylib`，跳过 `WindowServer` / `MTLCompilerService` / `Spotlight` / `mediaanalysisd` 等系统进程）：

   ```sh
   clang -O2 -arch x86_64 -mmacosx-version-min=13.0 -Wall -Wextra -Werror \
     -dynamiclib -install_name @loader_path/Air14CodecLdr -headerpad_max_install_names \
     sources/Air14Video/autoload/air14_codec_loader.c -o ./build/Air14CodecLdr
   ```

2. **组装 `Air14AV1.bundle`**：使用由 `sources/Air14Video/build.py` 构建的 `libAir14AV1.dylib`，搭配 `sources/Air14Video/autoload/Air14AV1.Info.plist` 与以下构造注册入口：

   ```sh
   clang -O2 -arch x86_64 -mmacosx-version-min=13.0 -Wall -Wextra -Werror \
     -bundle ./build/libAir14AV1.dylib \
     sources/Air14Video/autoload/air14_av1_autoload.c \
     -o ./build/Air14AV1.bundle/Contents/MacOS/Air14AV1
   ```

   （将 `libAir14AV1.dylib` 置于 `Contents/MacOS/` 并将 `Air14AV1.Info.plist` 复制为 `Contents/Info.plist`，确保 `@loader_path/libAir14AV1.dylib` 解析正确。）

3. **构建打过 VP8-only IOKit 保护补丁的 `XeVPx.bundle`**：拉取 [AbyanDimas/XeVPx](https://github.com/AbyanDimas/XeVPx) 提交 `1d3d830fc3cf69b74a56d5bcccdfc9885ff63d09`，应用补丁后执行 `make all test`：

   ```sh
   git apply /path/to/repo/sources/Air14Video/autoload/xevpx-vp8-only-iokit-guard.patch
   make all test
   ```

   补丁仅通过 IOKit 读取 `IOAccelerator` 的 `IOGVAVP9Decode` 属性（不调用 `VTIsHardwareDecodeSupported`，避免 `NSBundle` / `pthread_once` 递归锁崩溃），从而在原生已提供 VP9 时仅注册 `vp08`。

4. **修补 `impostor.dylib` 并签名安装**：先用 `ditto --noqtn` 备份原版 `/Library/GPUBundles/AppleIntelTGLGraphicsMTLDriver.bundle`，再执行：

   ```sh
   python3 tools/patch_tgl_mtldriver_codec_loader.py \
     --src /path/to/backup/AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/impostor.dylib \
     --dst ./build/impostor.dylib
   ```

   - **签名要求**：脚本输出**未签名**二进制；在 macOS Library Validation 下，需使用本地自建并经 `AMFIAnchor` 锚定的证书链自底向上签名 `Air14AV1.bundle`、`XeVPx.bundle` 与 `AppleIntelTGLGraphicsMTLDriver.bundle`（含其内部所有 Mach-O，且将 `Air14CodecLdr` 放入 `Contents/MacOS/`），随后原子替换到 `/Library/GPUBundles/` 并用 `codesign --verify --deep --strict` 核验。公开仓库不含任何 Apple 二进制、证书、私钥或本地信任锚 kext。
   - **生效与回退**：安装前已在运行的浏览器或播放器需重启一次。如需临时禁用，可使用 boot-args `-air14codecoff`（总开关）、`-air14av1off`（仅关 AV1）、`-xevpxoff`（仅关 VP8），或创建 `/Library/GPUBundles/{Air14Codec,Air14AV1,XeVPx}.disabled`；如需彻底回退，用备份的原版 `AppleIntelTGLGraphicsMTLDriver.bundle` 覆盖并删除 `Air14AV1.bundle` / `XeVPx.bundle`。

## H.264 硬件编码修补与自检

当前 EFI 搭配官方 Graphics `v0.4.6`，由 Air14 的 WhateverXe 提供原生低延迟 H.264 适配。以下 VADriver 修补命令适用于仍使用 Graphics `v0.4.4` 的旧 EFI。

在 macOS Tahoe `25G332` 下直接安装原版 `WhateverXe-Graphics v0.4.4` 的 `AppleIntelTGLGraphicsVADriver.bundle` 后：
1. 原生低延迟 H.264 编码（`feature=0x400`）会触发 VCS0 队列挂起与 GPU 重置；
2. 标准 H.264 硬件编码（`feature=0x4000`）因 `MEDIA_SURFACE_STATE.DW2`（文件偏移 `0x5f048`）未在 patch-list 路径前清零步幅，出现严重码率膨胀与画面花屏残影。

仓库提供针对 stock `0.4.4` `AppleIntelTGLGraphicsVADriver.bundle` 的可复现修补脚本与验证工具：

```sh
# 1. 在保留 feature=0x400 拦截的前提下修复标准 H.264 硬件编码（默认 hw-encode-fix 模式）
python3 tools/patch_tgl_vadriver_h264.py \
  --src /path/to/stock-0.4.4/AppleIntelTGLGraphicsVADriver.bundle \
  --dst ./AppleIntelTGLGraphicsVADriver.bundle \
  --mode hw-encode-fix

# 如需保守纯软件编码模式，改用 --mode sw-fallback（仅保留 H.264 硬解与 HEVC）
```

> 安装前请先备份 `/Library/GPUBundles/AppleIntelTGLGraphicsVADriver.bundle`，以 `root:wheel` 权限替换后验证 `codesign --verify --deep --strict`，并重启 `VTEncoderXPCService` / `VTDecoderXPCService` 即可生效（无需整机重启）。

使用内置测试套件校验编码输出（自包含 VideoToolbox 编码/软解还原、Y/U/V PSNR 与 Annex-B Slice QP 解析）：

```sh
clang++ -std=c++17 -O2 -Wall -Wextra -fobjc-arc \
  -framework Foundation -framework VideoToolbox -framework CoreVideo \
  -framework CoreMedia -framework CoreGraphics -framework ImageIO \
  tools/verify_vt_h264.mm -o ./build/verify_vt_h264

python3 tools/run_verify_vt_h264.py --tool ./build/verify_vt_h264 --out ./build/vt-report
```

## 隔空投送与蓝牙

仓库当前配置模板使用 Tahoe 版的 `ForbiddenItlwm 0.8.0-alpha.2` 和 `BTLEAdvFixup 0.9.15`（较早期 12 月 5 日发行包与 12 月 10 日预览包分别使用各自随附版本）。按 `Lilu → IntelBluetoothFirmware → BlueToolFixup → BTLEAdvFixup → ForbiddenItlwm` 加载，启动参数含 `-btleadv`。填写本机的 `PlatformInfo → Generic`，并开启 `PlatformInfo → UpdateNVRAM`。合并配置时停用 `AirportItlwm`、`itlwm`、`IntelBTPatcher` 和 `IntelBTUnified`。[ForbiddenItlwm 上游](https://github.com/retropineaple/ForbiddenItlwm) · [2027-01-01 实机记录](status-2027-01-01.md)

### 旧版蓝牙回退（IntelBTUnified）

`IntelBTUnified` 是独立配置。应用旧版蓝牙回退时，应同时恢复配套的 `AirportItlwm` 配置。

在 macOS Tahoe 上，使用 `BlueToolFixup` 对 `/usr/sbin/bluetoothd` 打内存补丁在 APFS 压缩页重读时会导致页签名异常与 `SIGBUS` 反复崩溃。可改用 [IntelBTUnified](https://github.com/laguillo/IntelBTUnified) `v1.0.1`（替代 `IntelBluetoothFirmware` + `IntelBTPatcher` + `BlueToolFixup`）通过 `_vnode_pagein` 规避页签名崩溃。

针对 AX211 (`8087:0033`)，因 `IntelBTUnified 1.0.1` 原包内嵌 `2023-10-17` 固件在 Tahoe `25G332` 缺少 LE 命令掩码会导致 `OI_HCICMD_LE_Read_BufferSize_V2 (status=628)` 报错退出，先从自备的 `IntelBluetoothFirmware 2.5.3` 提取 `2026-01-28` / `2024-01-31` 固件注入到副本后再装入 EFI：

```sh
python3 tools/patch_intelbtunified_ax211_fw.py \
  /path/to/copy/IntelBTUnified.kext/Contents/MacOS/IntelBTUnified \
  /path/to/IntelBluetoothFirmware-2.5.3.kext/Contents/MacOS/IntelBluetoothFirmware
```

## 配置片段

[`config/OpenCore-fragment.plist`](../config/OpenCore-fragment.plist) 不是完整可启动配置，只包含以下本机适配项：

- `SSDT-AIR-PNLF.aml`、`SSDT-AIR-I2C.aml`（GPIO 中断模式）、`SSDT-AIR14-GUAM.aml`（Darwin 唤醒 `RPL1` 恢复）与 `SSDT-AIR14-Q36.aml`（Darwin 跳过 `H_EC._Q36` `SystemCMOS` 读取）四条 ACPI Add 记录。
- 对本机 DSDT 中 `TPD0 _CRS`、`GUAM` 与 `H_EC._Q36` 的精确单次重命名。限定 DSDT 长度、OEM Table ID、方法签名及一次匹配。
- 本机固定 DVMT 设置对应的 framebuffer 属性（已移除旧 `force-polling` 属性）。
- `PlatformInfo → Generic → ProcessorType = 3842` 与 `NVRAM` `4D1FDA02-38C7-4A6A-9CC6-4BCCA8B30102` 下的 `RestrictEvents` CPU 名称配置（`revpatch=cpuname,sbvmm`、`revcpu=1`、`revcpuname=Intel Core i5-1340P`）。
- 本机使用的相关启动参数（默认不含实验性 `-wex-video-progressive-fix`）。
- 当前显示恢复候选使用的 `UEFI → Output → ReconnectGraphicsOnConnect = true`。

需逐项合并到已有 OpenCore 配置，保留其其他必要项。片段中的 `boot-args` 也需要合并，不能直接覆盖已有参数。对不同固件必须重新检查 ACPI 路径和匹配条件，不能把重命名改成全局 `_CRS`、`GUAM` 或 `_Q36` 替换。公共模板 `config/Air14-IRP8-Tahoe-25G332.plist` 默认使用静音快速启动配置（`Timeout = 3`、`Target = 0`、`AppleDebug = False`、`DisplayLevel = 0`、`ApplePanic = True`）。

当前 HDMI 路径使用 `-wex-edp-hdmi-only`，根据连接器和显示器能力协商 HDMI 2.0。使用这条路径时移除 `-wex-edp-panel-only`；后者保留为内屏恢复策略，会优先禁用外屏。`-igfxdvmt` 与片段里的 framebuffer 内存属性针对本机固定预分配情况，不是适用于所有机器的通用内存扩容设置。

> 注：`WhateverXe 0.8.3` 已通过 OpRegion Mailbox 5 原生识别本机内屏 EDID 身份，日常不再需要额外手工注入 `xelp-panel-edid`。仅旧基线或回退排查时参考 [panel identity selection](../sources/WhateverXe/docs/device-selection.md#firmware-selected-internal-panel)。

## 原生热键

使用 VoodooPS2Controller 的键盘插件处理 ACPI 通知，无需 Air14 Hotkeys App。编译并安装自定义 SSDT：

```sh
mkdir -p build/acpi
iasl -p build/acpi/SSDT-BKEY ACPI/SSDT-BKEY.dsl
```

将 AML 放入已有 EFI 的 `OC/ACPI`，逐项合并 [`config/Air14-hotkeys-fragment.plist`](../config/Air14-hotkeys-fragment.plist) 的一条 Add 和两条 Patch。片段限定本机 DSDT 长度、OEM Table ID，并各重命名一次 `_Q8E` / `_Q8F`；其他固件必须先检查路径和唯一匹配，不可移除这些限制后全局替换。

Darwin 下亮度事件通过 PS2K 转发；其他系统调用原 EC 方法。RMCF 同时注入 Insert → Help/Insert、Print Screen → F13，不需要发布或替换第三方驱动二进制。更新 FAT32 格式 ESP 时务必使用 `COPYFILE_DISABLE=1` 避免写入 `._*` AppleDouble 元数据文件破坏 kext 包结构。

## 外屏 HiDPI 与防设置卡死

`tools/make_hidpi_override.py` 根据显示器 vendor/product ID 生成仅含 `scale-resolutions` 的候选文件，不覆盖 EDID 也不修改时序。

```sh
python3 tools/make_hidpi_override.py \
  --vendor 0x1234 --product 0x5678 \
  --logical 1920x1080 \
  --lodpi 1920x1080 \
  --output DisplayProductID-5678
```

实机排查证实两个关键限制（已在最新版 `make_hidpi_override.py` 中强制防护）：
1. **避免模式列表膨胀**：向 `scale-resolutions` 写入过多（例如超过 32~200 项）分辨率会使 `MonitorPanel.framework` 通过 `WindowServer` 同步查询耗时呈 $O(N^2)$ 增长，导致系统设置“显示器”空白卡死 15–40 秒。本机已验证将外屏精简为 15 项（6 项 LoDPI + 9 项 HiDPI）后，`MPDisplayMgr` 初始化耗时降至 `0.545 s`，设置面板秒开。请勿在 BetterDisplay 中开启生成海量阶梯模式的配置。
2. **禁止同背板 LoDPI/HiDPI 碰撞**：不要在 16 字节 `0x200000` HiDPI 条目之前放置相同背板分辨率（如 `3840×2160`）的 8 字节/12 字节 LoDPI 条目，否则 `IOFramebuffer` 会丢失 `0x00200000` 标志并导致系统拒绝切换对应 HiDPI 模式（例如 `1920×1080 HiDPI @ 144Hz`）。

示例 ID 必须替换为自己显示器的实际值，安装位置为 `/Library/Displays/Contents/Resources/Overrides/DisplayVendorID-<十六进制 vendor>/DisplayProductID-<十六进制 product>`；先备份已有文件再重新连接显示器或重启，删除新增文件并重连即可撤销。

## 背光

使用 ACPICA 的 `iasl` 编译自定义 SSDT：

```sh
mkdir -p build/acpi
iasl -p build/acpi/SSDT-AIR-PNLF ACPI/SSDT-AIR-PNLF.dsl
iasl -p build/acpi/SSDT-AIR-I2C ACPI/SSDT-AIR-I2C.dsl
iasl -p build/acpi/SSDT-AIR14-GUAM ACPI/SSDT-AIR14-GUAM.dsl
iasl -p build/acpi/SSDT-AIR14-Q36 ACPI/SSDT-AIR14-Q36.dsl
# 如需 polling 回退：
iasl -p build/acpi/SSDT-AIR-I2CP ACPI/SSDT-AIR-I2CP.dsl
```

PNLF 源码只对 Darwin 暴露设备，不写旧版 PWM MMIO。本机使用 `_UID=19`，并由 WhateverXe 匹配 `F19T1416` 面板背光配置。其他面板需重新验证。

## 触控板与电池

当前主方案启用 `SYNA2BA6` **GPIO 中断模式**：使用上游 `VoodooI2C 2.9.2`、`VoodooGPIO 1.1`（`VoodooGPIOTigerLakeLP`）、`VoodooI2CHID 1.0` 和 [`ACPI/SSDT-AIR-I2C.dsl`](../ACPI/SSDT-AIR-I2C.dsl)，并应用 [`sources/VoodooI2C-Air14`](../sources/VoodooI2C-Air14) 中的两处最小加固（`VoodooGPIOIntel::start()` 清理遗留中断、收窄 `IOPCIMatch` 为 `0x51e88086` 以保持 `I2C1` 未绑定）。此模式下不再需要 `force-polling` 或 `AIR14-I2C-D0.kext`。

**polling 回退方案**：如需回退，可改用 [`ACPI/SSDT-AIR-I2CP.dsl`](../ACPI/SSDT-AIR-I2CP.dsl)、在 `PciRoot(0x0)/Pci(0x15,0x0)` 添加 `force-polling`，并将 [`config/AIR14-I2C-D0.Info.plist`](../config/AIR14-I2C-D0.Info.plist) 放入自行建立的 `AIR14-I2C-D0.kext/Contents/Info.plist`（不含可执行文件的匹配注入器，加载顺序位于 `VoodooI2C` 后、`VoodooI2CHID` 前）。

电池使用 VirtualSMC、ECEnabler 和 SMCBatteryManager；本机验证版本分别为 1.3.9、1.0.6、1.3.8。它们的二进制和许可证从各自上游获取。

### FAT32 ESP 维护要点

在 macOS 下更新 FAT32 EFI 分区时，务必使用 `COPYFILE_DISABLE=1` 复制 kext 并避免产生 `._*` AppleDouble 文件。每次修改后卸载分区并执行 `sudo fsck_msdos -n /dev/rdisk0s1` 校验；macOS `msdosfs` 可能隐藏 FAT32 长文件名（LFN）目录项损坏，而 UEFI `EnhancedFatDxe` 会因此报 `Info.plist is missing for injected kext` 并中断启动。

## 120Hz 与内屏 EDID 校验

本机物理面板支持 2880 × 1800 的 120Hz 时序。原始 EDID 的外层块校验正确，DisplayID 内层校验错误，导致系统跳过扩展中的时序。

```sh
python3 tools/fix_panel_edid.py \
  --edid ./panel-edid.bin \
  --output ./DisplayProductID-1416
```

目标覆盖路径为 `/Library/Displays/Contents/Resources/Overrides/DisplayVendorID-e6f/DisplayProductID-1416`。先备份已有文件，安装后重启再在系统显示设置中选择 120Hz。

## 系统日志写盘降载（`logd` watchdog 防护）

若外接高刷屏幕合并后台高 GPU 合成负载时观察到 `SkyLight` Signpost 高频写盘或 `logd` watchdog 超时，可通过系统官方命令关闭两类高频 `SkyLight` signpost 持久化并重置遗留内核日志过滤：

```sh
sudo log config --process kernel --reset
sudo log config --subsystem com.apple.SkyLight --category tracing.stalls --mode signpost-persisted:off
sudo log config --subsystem com.apple.SkyLight --category performance_instrumentation --mode signpost-persisted:off
```
