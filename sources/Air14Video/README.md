# Air14 视频加速

`air14-av1` 在 Air14 IRP8 的 Iris Xe `8086:A7A0` 上，通过 VideoToolbox 和 Intel AVP 解码 AV1 MP4/MOV。运行需要 x86_64 macOS Tahoe 26.7.2（25G332）及 [WhateverXe Graphics v0.4.4](https://github.com/b00t0x/WhateverXe-Graphics/releases/tag/v0.4.4)。驱动和 IOAccelerator ABI 都需通过运行时校验。

## 运行发行版

解压 `Air14-IRP8-Tahoe-25G332-AV1.zip`，将 `air14-av1` 与 `Libraries` 保存在同一目录。在解压目录运行以下命令。[GitHub 发布](https://github.com/Wtrwx/Lenovo-Air14-IRP8-Hackintosh/releases/tag/v2026.11.29)

```sh
./air14-av1 sample.mp4
./air14-av1 sample.mp4 frames.yuv
```

`hardware=1` 表示 VideoToolbox 确认启用了硬件解码。第二条命令将 8-bit 帧写为 NV12，将 10-bit 帧写为 P010。实机已验证 8-bit 和 4K 10-bit 样片，8-bit 导出帧与软件参考逐字节一致。解码器注册的作用域为调用进程，已安装的浏览器需单独接入。

## 从源码构建

需要 Xcode Command Line Tools、Python 3.9+、Meson、Ninja，以及 `dav1d-1.5.1.tar.gz`，其 SHA-256 为 `fa635e2bdb25147b1384007c83e15de44c589582bb3b9a53fc1579cb9d74b695`。[dav1d 1.5.1 源码](https://code.videolan.org/videolan/dav1d/-/archive/1.5.1/dav1d-1.5.1.tar.gz)

```sh
python3 build.py --dav1d-archive /path/to/dav1d-1.5.1.tar.gz --output ./build
```

`av1/prepare_dav1d.py` 保留 dav1d 的码流解析，将帧重建交给 Intel AVP。Intel 的 CDF 表包含 MIT 许可及生成器，dav1d 原许可见 [licenses/dav1d.txt](licenses/dav1d.txt)。[Intel media-driver CDF 来源](https://github.com/intel/media-driver/tree/4f4a07a39f1731ec89838c323df2bc3c0a026fab)

## 应用接入进度

- `chromium/air14-av1-chromium-158.patch` 提供 Chromium 158 的进程内接入。应用补丁后，在 GN 中将 `air14_av1_decoder_library` 指向构建出的 `libAir14AV1.dylib`，并构建 x64 非 component 版。单独的 VideoToolbox 会话已实测，完整浏览器与 B 站播放仍待验证。
- `vp9/` 包含 Profile 0/2 的 Gen12 解码与数据转换代码。编译 `vp9_gen12.cpp` 使用 Intel media-driver 的 `mhw_vdbox_hcp_hwcmd_g12_X.h`。独立硬件测试已解码 4K 样片，应用接入与 VP9 编码待完成。
- `h264/` 包含 VDEnc 低延迟命令生成与地址转换的实验代码。低延迟编码仍需跑通 VideoToolbox 输出。标准 H.264 硬件编码使用现有 VA 补丁。[H.264 修正](../../docs/setup.md#h264-硬件编码修补与自检)

## 系统级自动加载（`autoload/`）

为让所有加载 Metal / VideoToolbox 的应用无需手动 `dlopen` 即可启用 AV1（8/10-bit）与 VP8（8-bit）硬解，`autoload/` 提供以下源码与补丁：

- `air14_codec_loader.c`：统一弱加载器 `Air14CodecLdr`（仅链接 `libSystem.B.dylib`），在 `VideoToolbox` 加载后按需 `dlopen` 同级 `Air14AV1.bundle` 与 `XeVPx.bundle`，并支持 `-air14codecoff` / `-air14av1off` / `-xevpxoff` 与 `.disabled` 开关。
- `air14_av1_autoload.c`、`Air14AV1.Info.plist`：将 `libAir14AV1.dylib` 封装为自动注册的 `Air14AV1.bundle`。
- `xevpx-vp8-only-iokit-guard.patch`：基于 `AbyanDimas/XeVPx`（`1d3d830`）的 VP8-only IOKit 补丁，通过 `IOGVAVP9Decode` 判断避免与原生 VP9 冲突及 `dyld` 期间递归锁崩溃。

配合 [`../../tools/patch_tgl_mtldriver_codec_loader.py`](../../tools/patch_tgl_mtldriver_codec_loader.py) 与本地 `AMFIAnchor` 签名的完整步骤见 [构建与配置](../../docs/setup.md#系统级全格式视频硬解自动加载av1--vp8)，实机验收数据见 [2027-01-02 更新](../../docs/status-2027-01-02.md)。
