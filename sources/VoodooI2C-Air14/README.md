# VoodooI2C-Air14（SYNA2BA6 GPIO 中断模式）

本目录记录联想小新 Air14 IRP8（`i5-1340P`、`INTC1055`、`I2C0 8086:51E8`、Synaptics `SYNA2BA6`）在 macOS Tahoe `26.7.2`（`25G332`）下启用触控板 **GPIO 中断模式**所需的上游提交基线与两处最小加固修改。

## 上游提交基线

| 组件 | 仓库 | 固定提交 | 说明 |
| --- | --- | --- | --- |
| `VoodooI2C`（`2.9.2`） | `VoodooI2C/VoodooI2C` | `dc1d2df5c415fad1d9652da1899b2f00aa72c574` | 包含 `#575` D0、`#578` 时钟门控、`#586` ADL/RPL、`#595` GPIO 中断类型及 `#606` 漏唤醒恢复 |
| `VoodooGPIO`（`1.1`） | `VoodooI2C/VoodooGPIO` | `fa247b01d4bd581638b7da556a82d6449052d578` | 提供匹配 `INTC1055` 的 `VoodooGPIOTigerLakeLP` |
| `VoodooI2CHID`（`1.0`） | `VoodooI2C/VoodooI2CHID` | `4b55c7bd08ca9b74e8726989f9add5a6724b3e62` | 包含 `#89/#90` PTP 模式及 `#94` `readI2C` 失败丢弃报告 |
| `VoodooInput`（`1.1.6`） | `acidanthera/VoodooInput` | `d897813718c2ef9ad143b6a86240fe52dcb1693e` | `VoodooI2C` 插件内嵌输入层依赖 |

## 两处 Air14 最小加固修改

1. **清理 BIOS 遗留 GPIO 中断状态**（[patches/voodoogpio-intel-irq-init.patch](patches/voodoogpio-intel-irq-init.patch)）：在 `VoodooGPIOIntel::intel_gpio_irq_init()` 中跳过空的 `community->regs`，并在 `VoodooGPIOIntel::start()` 完成 community/padgroup 初始化后调用 `intel_gpio_irq_init()`，在解除 IO-APIC IRQ 14 屏蔽前先屏蔽并清除 `INTC1055` 上 BIOS 遗留的 `GPI_IE`/`GPI_IS` 位。
2. **收窄 `IOPCIMatch` 仅绑定 `I2C0`**：将 `VoodooI2C.kext/Contents/Info.plist` 中 `IOKitPersonalities → VoodooI2CPCIAlderLakeController → IOPCIMatch` 改为 `0x51e88086`，仅驱动连接触控板的 `I2C0`（`8086:51E8`），将未使用的 `I2C1`（`8086:51E9`）保持未绑定 / D3 状态以利于 S0ix 低功耗。

## 配套 ACPI

使用 [`ACPI/SSDT-AIR-I2C.dsl`](../../ACPI/SSDT-AIR-I2C.dsl) 搭配针对 Air14 DSDT 的 `TPD0 _CRS → XCRS` 单次重命名（详见 [`config/OpenCore-fragment.plist`](../../config/OpenCore-fragment.plist)）：

- 在 Darwin 下调用 `\_SB.SRXO (\TPIT, Zero)` 清除 `PADCFG0[28]`（`RXRAW1`）。原厂 DSDT 的 `TPD0._INI` 在 `OSYS < 0x07DC`（Darwin 下 `OSYS = 0x03E8`）时会将其置 `1`，强制焊盘 RX 为高电平并阻塞 `ActiveLow` GPIO 中断。
- 调用 `\_SB.SHPO (\TPIT, One)` 确保主机持有该 GPIO 引脚所有权。
- 返回 `ConcatenateResTemplate (\_SB.PC00.I2CM (\_SB.PC00.I2C0.I2CX, BADR, SPED), SBFG)`；非 Darwin 系统仍回退调用原厂 `XCRS()`。

## 实机验证结果

在 Air14 IRP8 / Tahoe `26.7.2`（`25G332`）从内置 ESP 重启后确认：

- `GPI0`（`INTC1055`）绑定 `VoodooGPIOTigerLakeLP`，IRQ 14 正常启用。
- `I2C0@15`（`8086:51E8`）绑定 `VoodooI2CPCIController`（`2.9.2`），无 `force-polling` 属性；`I2C1@15,1`（`8086:51E9`）保持未绑定。
- `TPD0`（`SYNA2BA6`，`i2cAddress=44`，`sclHz=400000`）运行在 `Interrupt Mode = "GPIO"`、`gpioPin = 81`、`gpioIRQ = 8`。
- `VoodooI2C`（`2.9.2`）、`VoodooGPIO`（`1.1`）、`VoodooI2CHID`（`1`）、`VoodooI2CServices`（`1`）、`VoodooInput`（`1.1.6`）均正常加载，不再需要 `force-polling` 或 `AIR14-I2C-D0.kext`。

> 原有 [`ACPI/SSDT-AIR-I2CP.dsl`](../../ACPI/SSDT-AIR-I2CP.dsl)、`AIR14-I2C-D0.kext` 与 `force-polling` 保留作为 polling 回退方案。
