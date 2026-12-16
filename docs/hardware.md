# Hardware notes

These are the contracts implemented in the source, not a claim that every register has been validated on the phone.

| Item | Current assumption |
| --- | --- |
| Phone | NX809J, `qwjujube` |
| Touch controller | Synaptics S3910V |
| Serial engine | QUPv3 wrapper 4, SE19; SPI mode 0, CS0, MSB first, 8-bit words |
| SE register range | Base `0x01A80000`, minimum length `0x4000` |
| Wrapper register range | Base `0x01AC0000`, minimum length `0x2000` |
| Reset | GPIO66, polling page `0x0F142000` |
| IRQ | Active-low GPIO158, polling page `0x0F19E000` |
| GPIO SPI | GPIO48 MISO, 49 MOSI, 50 clock, 51 CS0. One assigned range at `0x0F130000` of length `0x4000` |
| Pin page size | `0x1000` |
| Power | Handoff must preserve the 1.8 V L4B and 3.2 V L14B rails |
| HID bounds | X `0..1215`, Y `0..2687`; orientation needs testing |

## Firmware interface

`ACPI\ZTE0001` uses the GPIO provider/reset-connection path. The driver selects the polling timer directly for `ACPI\ZTE0002` or `ACPI\VEN_ZTE&DEV_0002` during device creation. The INF setting is a fallback. The polling path expects the reset and IRQ pages as assigned memory resources, alongside the SPI engine resources. It checks IRQ level using a passive WDF timer without a GPIO controller driver.

The MMIO backend checks for GENI SPI firmware. If the FIFO is disabled it requires the polling hardware ID and an assigned SPI pin range. It refuses to switch an active engine, or pins with unexpected mux settings. No DMA descriptors, GENI firmware loading or PMIC programming are involved. The SPB backend remains unverified.

The stock recovery device tree assigns GPIO48–51 to SE19 with 6 mA drive. The canoe pin controller offsets and bit positions come from the vendor pinctrl modules. The stock alternate-function CS bias is separate from the software SPI idle state. In GPIO mode the driver drives CS high and clock low, leaves MISO as an input and checks control and latch readback. The 1 us half-cycle delay sets an upper bound near 500 kHz. Preemption and MMIO overhead can stretch transfers. The restore path runs on failed setup, failed controller start and D0 exit.

The legacy `ProgramTlmm` option has been retired. The FIFO path relies on UEFI pin setup. `GeniClockSelect` and `GeniClockDivider` apply only to hardware FIFO transfers and default to 0 and 2.

Firmware-side resource declarations and handoff code are outside this standalone repository. TouchComm v1 and the recovered report configuration are implemented here. Optional CRC/vendor extensions and physical contact geometry remain unverified.
