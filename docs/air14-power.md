# Air14 电池管理和散热试装

适用于当前小新 Air14 IRP8 的 i5-1340P、Lenovo `CB-01` 固件表和 Tahoe 25G332。ACPI 部分用目标机器的 DSDT 散列匹配本次分析的版本。可逐项启用温度插件、固件控制和原生电池数据。

## 电池状态和充电策略

- `SSDT-AIR-BAT` 用固件的 EC 锁读取电池数据，并将联想充放电位映射成 ACPI 状态。它兼容放电电流为有符号值或正幅值的情况，并保留临界低电位。
- 电池表从同一个 EC 字节取得电源、在位和充放电状态。`_BST` 只读电流、电压和剩余容量，`CBSS` 只读温度和电量，完整快照供 `air14-power status` 查询。拔电后若充电位仍未更新，`_BST` 及时报告离电供电，并省略残留的充电电流。
- VirtualSMC 的 `CBIS` 和 `CBSS` 接收有效的电池包温度和电量。原有 `_BIX` 提供设计容量、上次满充容量和循环次数。EC 暂不可读时回退到原有 `_BST`。[VirtualSMC 电池补充数据文档](https://github.com/acidanthera/VirtualSMC/blob/1.3.8/Docs/Battery%20Information%20Supplement.md)
- `air14-power status` 显示充电、离电放电、接电仍放电、接电暂停、满充、离电空闲、状态过渡、无电池和数据不可用。低电量及临界标志独立显示。接电暂停的具体原因由固件决定。
- 0.2.2 支持普通账户查询 `air14-power status`。普通查询两秒内复用 EC 快照，`SampleContinuousNanoseconds` 标记实际采样时间。管理员可查询即时快照，修改充电策略和散热档仍需管理员权限。Air14 从内置 EFI 启动后已验证快照复用、过期刷新及普通账户的同档位写入被内核拒绝。
- `charge-standard`、`charge-conservation`、`charge-rapid` 选择标准、养护和快充。命令核对本次切换对应的固件标志。固件超时会报告原档位待确认，观察到部分切换时会尝试恢复。充电上限、功率及温度保护由 EC 管理。已在本机约 83% EC 电量时验证养护停止充电，确切截止点仍待实测。[Linux IdeaPad 养护接口](https://github.com/torvalds/linux/blob/v6.18/drivers/platform/x86/lenovo/ideapad-laptop.c) · [LenovoLegionLinux 快充接口](https://github.com/johnfanv2/LenovoLegionLinux/blob/main/kernel_module/legion-laptop.c)

## CPU 温度和散热档位

新版 SMCProcessor 在本机单封装 Raptor Lake-P 路径取消每 500 毫秒唤醒 16 个线程。封装温度随读随取，逐核温度在有读取请求时刷新。现有 CpuTopologyRebuild 和 XCPM 电源策略沿用正在工作的配置。

`balanced`、`quiet`、`performance` 调用 Lenovo DYTC 固件档位。切换时核对 DYTC 返回值、实际 EC 档位和 EC 邮箱是否完成处理。若原厂 AML 已更新档位字段但 EC 邮箱仍有待处理命令，报告 `0x200` 加邮箱命令号，例如 `0x260`。均衡档使用固件的标准重置命令，并在检测到其他固件功能启用时保留原状态。状态输出增加 DPTF 配置、CPU 参与设备和能力协商结果。[Linux DYTC 档位实现](https://github.com/torvalds/linux/blob/v6.18/drivers/platform/x86/lenovo/ideapad-laptop.c)

联想 EC 决定风扇转速与热保护。固件表里的 ACPI 风扇设备表示散热级别，当前没有 RPM 读数。

## 制作独立试装 EFI

使用已能启动的 Air14 EFI、匹配的 OpenCore `ocvalidate` 以及目标机的 DSDT 导出。电池功能依赖已启用的 `ECEnabler`、`VirtualSMC` 和 `SMCBatteryManager`。解压候选包后运行以下命令，可按需要选择一个或多个 `--feature`。

```sh
python3 prepare_air14_power.py /path/to/current/EFI /path/to/trial/EFI \
  --payload ./payload --ocvalidate /path/to/ocvalidate \
  --dsdt /path/to/DSDT.aml --feature thermal --feature battery --feature platform
```

已有试装版 EFI 可用 `--feature platform --feature battery` 生成装有新版驱动和电池表的副本。

从独立的试装 EFI 启动后，可用下列命令查询固件、选择档位和采样。

```sh
./air14-power status
sudo ./air14-power charge-conservation
sudo ./air14-power charge-standard
sudo ./air14-power charge-rapid
sudo ./air14-power quiet
sudo ./air14-power balanced
sudo ./air14-power performance
python3 capture_air14_power.py --seconds 120 --interval 2 > power.jsonl
python3 capture_air14_power.py --controller ./air14-power --seconds 120 --interval 3 > power-ec.jsonl
```

首先记录已有充电档和散热档，验证后用相应命令恢复。回到原 EFI 启动即可回退 macOS 驱动和 ACPI 适配。EC 已接受的档位仍以固件回读为准。

## 真机验证

1. 核对 `ioreg -r -n SMCProcessor -l` 的 `ThermalOnDemand` 和 `SensorPollingThreads`，读取封装温度，分别在空闲和短负载下确认变化。
2. 测接电、离电、近满电、养护暂停及睡醒。对照同一时间的 EC 电量、原始容量、macOS 显示电量、充电状态和 XCPM。采样器优先使用 EC 和电池设备判定供电，同时保留 `pmset` 原始结果及来源不一致标记。系统策略以 `pmset -g log` 和 `machdep.xcpm.lpm_enabled` 为准。
3. 用 `status` 对照三个充电档与三个散热档。验证前后保持相同亮度、显示器、刷新率和应用，再测功耗和交互延迟。

测空闲续航时，用 `pmset -g assertions` 检查显示器和整机的空闲睡眠是否被应用保持。双屏测试记录内外屏各自的分辨率和刷新率。

内屏刷新率可单独对照。`air14-panel-refresh` 默认只读，带秒数时临时选择与当前桌面和像素尺寸一致的 60 Hz 模式。CoreGraphics 在测试进程退出后恢复登录会话的显示配置。

```sh
clang -std=c11 -O2 -framework CoreGraphics -framework CoreFoundation tools/air14_panel_refresh.c -o /tmp/air14-panel-refresh
/tmp/air14-panel-refresh
/tmp/air14-panel-refresh 60
```

真机确认内屏可在 2880 × 1800、同一 HiDPI 桌面尺寸下完成 120 → 60 → 120 Hz。离电对照保持内屏亮度、均衡散热档和 3840 × 2160 @ 144 Hz 外屏，每轮完成约 50 万批后台工作。120 Hz 两轮的电池放电功率中位数为 28.54 W 和 25.77 W，60 Hz 为 29.00 W 和 26.30 W。双屏条件下未测出将内屏切到 60 Hz 的省电收益，测试结束后恢复 120 Hz。

前台唤醒测试可在 Intel 机器上使用。第一个参数是后台 QoS CPU 线程数，第二个参数是采样秒数，默认为两秒。第三个参数设定每个后台线程每 20 ms 提交的工作批次数，默认为零，表示持续负载。比较功耗时核对两档实际完成的批次数和前台唤醒延迟，并分别查看 P 核、E 核的运行情况。

```sh
clang -std=c11 -O2 tools/measure_air14_qos.c -o /tmp/measure-air14-qos
/tmp/measure-air14-qos 0
/tmp/measure-air14-qos 8
/tmp/measure-air14-qos 4 26 96
```

首版已从内置 EFI 启动，`ThermalOnDemand` 为真且 `SensorPollingThreads` 为 0。macOS 读到约 31–33°C 的电池包温度，固件回报快充标志和均衡散热档。离电时 XCPM 低电量模式已在原配置下确认生效。

0.2.1 已从内置 EFI 启动。接电时，标准、养护、快充三种策略均通过固件回读，均衡、安静、性能三档也分别读回了 EC 的 1、2、4 档。测试结束后恢复了机器原来的快充和均衡。系统电源日志随后记录到离电运行及重新接电。

在 EC 电量约 63% 时重复对照标准、养护和快充，电池包功率随负载在正负之间波动。同一场测试中，EC 报告满充容量 49.91 Wh、设计容量 65 Wh、循环 333 次，满充容量约为设计值的 76.8%。

0.2.2 在 EC 电量约 83% 时按标准、养护、标准、养护切换。标准档十次读数均显示电池包充电，功率 8.70–13.30 W。养护档十次读数均显示电池包停止充电，接电时仍有 0.30–0.70 W 的放电。两轮均确认同样的切换行为，测试结束后恢复快充档。

接电、同亮度、四个后台线程的测试中，接电低电量模式按关、开、开、关采样，四轮的前台唤醒 p95 为 2.02–2.14 ms。开启后后台完成的工作量下降。应用和 GPU 活跃度仍有波动，封装功耗差异在本次测试中不稳定。用相同探针另测散热档，五秒采样的 CPU 温度中位数为均衡 82–83°C、安静 86°C、性能 80°C。系统未报告风扇转速。测完恢复了原来的接电低电量设定和均衡散热档。

离电后继续用四个后台线程按关、开、开、关对照，读回 XCPM 确认每次切换。四轮的前台唤醒 p95 为 2.02–2.18 ms。开启低电量模式时，封装功耗由约 24.8 W 降至 22.0 W，CPU 温度由约 84°C 降至 77°C，后台完成的工作量约减半。封装和温度数字取每轮中位数的平均。macOS 电池电流在测试中约 30–50 秒才更新一次，部分样本跨越档位切换，整机续航差异待更长时间或直接从 EC 取样验证。测试结束后恢复了原来的离电设定。
