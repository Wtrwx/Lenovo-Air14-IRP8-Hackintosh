# 已知问题

## GPU 与视频编解码

- **标准 H.264 硬件编码（已修复）**：经 `tools/patch_tgl_vadriver_h264.py` 清零 `MEDIA_SURFACE_STATE.DW2`（`0x5f048`）后，标准 VideoToolbox H.264 硬编（`feature=0x4000`）已在 `1728×1080` 与 `2880×1800` 下验证画质与率控正常，无花屏或码率失控。
- **原生低延迟 H.264 编码**已在新版 EFI 搭配 Graphics `v0.4.6` 通过短程硬编码测试。长时间 UU 会话和 HEVC 硬编仍待验证。
- **Metal 内存增长（已显著缓解）**：`WhateverXe-Graphics v0.4.4`（`#47` 修复）部署后，常规桌面下 `WindowServer` 内存占用已稳定在 ~`190 MB` 级，但长期高压测与更多应用组合仍需继续观测。
- **渲染队列偶发挂起**。旧版出现过 GPU 复位返回后桌面持续卡顿。[A14RQ01 预览版](efi-release.md#a14rq01) 调整超时恢复、重放位置和引用计数。新版已通过离线回放和内屏启动短测，尚未在真机复现相同挂起并验证恢复。首次挂起的原因仍在排查，双屏热插拔及长时间稳定性待验证。
- **全格式硬解（AV1 与 VP8 已系统级接入）**：截至 `2027-01-02`，本机已通过 `AppleIntelTGLGraphicsMTLDriver`（`impostor.dylib` 弱链接 `Air14CodecLdr`）+ `Air14AV1.bundle` + `XeVPx.bundle`（`xevpx-vp8-only-iokit-guard.patch`）实现系统级 `H.264 / HEVC 8&10-bit / VP9 P0&P2 / AV1 8&10-bit / VP8 8-bit` VideoToolbox 硬解，并保留原生 Apple GVA VP9；`postflight.py` **7/7** 均 `12/12` 逐帧一致，VP8 `640x360` 样片 **`8/8`** MFX 硬解一致，无新增崩溃或 GPU 复位。后续仍需补测浏览器/播放器长时间播放稳定性，以及 HEVC / VP9 / AV1 硬编码。[2027-01-02 更新](status-2027-01-02.md) · [视频源码与使用说明](../sources/Air14Video)
- **`XeCompilerAdapter` 计算管线（`WhateverXe#406`，已提供修补脚本）**：`WhateverXe-Graphics v0.4.6` 原版 `adapter.dylib` 会拒绝带 `maxTotalThreadsPerThreadgroup` 的 compute pipeline，引发 `Spotlight`/`mediaanalysisd` 编译失败、`renderbox precondition failure` 及图标白屏卡顿。经 `tools/patch_xe_compiler_adapter.py` 修补并配合本地 `AMFIAnchor` 签名后，实测 `maxTotal=0/64/1024` 与 64/64 GPU dispatch 正常、换包后上述编译失败降为 `0`。**风险提示（`WhateverXe#273`）**：上游曾报告在 Raptor Lake `8086:A7A0` 放行 `mediaanalysisd` compute pipeline 可能诱发周期性 `hardwareErrorEvent` GPU 挂起，需保留原版备份并持续观测。此外，系统设置中的 3D 头像/拟我表情选择器（`AvatarPickerMemojiPicker`）使用 VFX Render Pipeline，仍会触发 `(Metal) Compiler failed to build request`，与 `#406` 属不同路径。[2027-01-02 更新](status-2027-01-02.md)

## 外接显示与睡眠

- **机身 HDMI 输出与 HiDPI（日常已通，长期场景待续测）**：使用 `-wex-edp-hdmi-only` 结合显示模式精简（零碰撞 15 项 `scale-resolutions`）后，外屏 `3840×2160`（UI `1920×1080 HiDPI @ 144Hz`）与内屏 `2880×1800`（UI `1440×900 HiDPI @ 120Hz`）可同屏稳定使用，且系统设置“显示器”已秒开无卡死。
- **HDMI 短时唤醒**。合并预览第 2 版加入 HDMI 唤醒修复。本机修复版使用 144 Hz HDMI 外屏和 120 Hz 内屏完成两次短时唤醒，双屏均恢复显示，桌面可操作。[合并预览第 2 版](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.12.10-driver-preview.2)
- **长睡眠与 S0ix（仍待分段验收）**：`WhateverXe 0.8.3-air14` 已集成 `restoreAfterPowerLoss`、`deferRearm`、`finishDisplay13SystemWake`、`restoreGGTT` 及本机退场/热插拔保护；`2027-01-01` 已补充 Darwin 专用 `SSDT-AIR14-GUAM`，`2027-01-02` 已补充 `SSDT-AIR14-Q36`（消除 `H_EC._Q36` `SystemCMOS` `AE_NOT_EXIST`）。实机已完成 9.87 小时整晚合盖睡眠（`1.185 s` 唤醒、0 次 `Sleep Wake Failure`），前 3 次睡眠达 `PC10=99%` / `SLP_S0=99%`，第 4 次因 `ISH`/`CNVI` 未断电为 `PC10=0%`；现已在本机为 `S0ixStandby 0.13.1` 追加 `-s0ixishpm s0ixishdelay=240 -s0ixpmtdump`（`ISH 00:12.0` ready、`PMT 3 regions`），整晚 S0ix 占比与全场景矩阵继续验收。[2027-01-02 更新](status-2027-01-02.md) · [2027-01-01 更新](status-2027-01-01.md)
- **USB-C DP Alt Mode / 雷电**：普通 USB 扩展坞设备可枚举，USB-C 视频输出与 Thunderbolt NHI 热插拔尚未解决。

## 外设与系统稳定性

- **隔空投送与蓝牙**。AX211 空投已在 25G332 完成一次发送和一次接收。`2027-01-01` 已升级至 `ForbiddenItlwm 0.8.0-alpha.2` 与 `BTLEAdvFixup 0.9.15`；AirPods Pro 双设备同时连接时偶发断续/无声，属于多点切换与射频共存问题。长时间运行、较大文件、多轮长睡眠后的回连和 A2DP/HFP 音频并发仍待验证。旧版 `IntelBTUnified` 可作为独立蓝牙回退配置。[2027-01-01 更新](status-2027-01-01.md) · [实机记录](status-2026-11-26.md)
- **触控板 GPIO 中断模式**。已由 polling 切换至 GPIO 中断模式（`VoodooGPIOTigerLakeLP`、`gpioPin=81`、`gpioIRQ=8`），重启后实测正常；经过多次长睡眠唤醒后的持久稳定性仍待继续观察。[来源与补丁](../sources/VoodooI2C-Air14)
- **音频**。内置数字麦克风和 3.5 mm 耳麦已实测可录音。内置扬声器、长睡眠后的录音和不同采样率仍待验证。[音频记录](status-2026-11-27.md)
- **原生长时间日志写盘压力**：若系统存在遗留诊断过滤或高频 `SkyLight` Signpost 持久化，叠加双屏高刷可能引发 `logd` watchdog 超时；见 [构建与配置](setup.md#系统日志写盘降载logd-watchdog-防护) 关闭持久化并清理旧测试守护进程。
- **原生 UVC 摄像头**：常规预览、应用访问和 90 秒持续原始帧采集已验证；IR 红外摄像头与长时间通话未验证。
- **CPU 温度、散热与热键**。封装温度读数已验证，独立试装版已验证联想 EC/DYTC 的均衡、安静、性能三档。独立风扇 RPM 以及 `Fn+Q`、`Fn+R`、`Fn+Space`、FnLock 等物理热键待验证。[电池和散热试装](air14-power.md)
- **Apple 账户与 App Store**。系统设置登录与 iCloud 账户保存已验证。App Store 下载与 Siri 待验。
