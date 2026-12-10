# Air14 内置数字麦克风驱动

此目录的试装补丁以 IntelSSTDMIC `1.0.6`（`cc2ee18ca027b6574d5ad3b17331cf7d215eb09b`）为基线，包含异常重启后的 DSP 清理和睡眠后的 DSP 恢复。Air14 控制器 `8086:51CA` 使用布局 `4`，通过 AppleHDA 的 `num-internal-mics` 区分内置麦克风和 3.5 mm 耳麦。补丁沿用 `1.0.3-air14-imic` 实测的 Lilu 符号解析路径，只在 AppleHDA 的加载回调中安装音频挂钩。[IntelSSTDMIC 1.0.6](https://github.com/qqaoshi888/IntelSSTDMIC/tree/1.0.6) · [1.0.3 实机记录](../../docs/status-2026-11-27.md)

在装有 Xcode Command Line Tools 的 macOS 上准备 MacKernelSDK 与 Lilu 1.7.2 DEBUG 的开发资源。将以下路径换成各自的本地路径。[MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) · [Lilu 1.7.2](https://github.com/acidanthera/Lilu/releases/tag/1.7.2)

```sh
git clone --branch 1.0.6 --single-branch https://github.com/qqaoshi888/IntelSSTDMIC.git
cd IntelSSTDMIC
git apply /path/to/air14-imic.patch
make -C kext SDK=/path/to/MacKernelSDK LILU=/path/to/Lilu.kext/Contents/Resources
codesign --verify --strict kext/build/IntelSSTDMIC.kext
```

产物位于 `kext/build/IntelSSTDMIC.kext`，在 IORegistry 中报告 `1.0.6-air14-imic`。使用试装版前，按 EFI 的音频准备步骤启用 SimpleHDA `1.0.0`。新版驱动已完成构建和离线校验，冷启动、异常重启和长睡眠后的录音待实机验收。[音频试装](../../docs/efi-release.md#上游更新试装)

上游源码中的 TGL、ADL 和 CML 固件字节分别对应 SOF 2.2 的 `intel-signed/sof-tgl.ri`、`intel-signed/sof-adl.ri` 与 `intel-signed/sof-cnl.ri`。驱动和固件许可见随包文件。[驱动许可](LICENSE.txt) · [固件许可](SOF-LICENCE.Intel) · [SOF 2.2 固件来源](https://github.com/thesofproject/sof-bin/tree/fcd5ae85ead7ecd67ff199335b61fac825843ca0/v2.2.x/sof-v2.2/intel-signed)
