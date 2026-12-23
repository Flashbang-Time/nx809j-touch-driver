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
| Mapped panel coordinates | X `0..1215`, Y `0..2687`. Mouse mode then maps both axes to `0..32767`. Orientation needs testing. |

## What stock does at startup

The recovery tree links `vdd-supply` to `pmh0101_l4` (1,800,000 uV) and `avdd-supply` to `pmh0101_l14` (3,200,000 uV). The display also references L4 as TVDD. In the stock XBL configuration both resources are on bus 0, SID 1, with zero-based LDO indices 3 and 13. Display output alone tells us little about L14. A preboot status query only describes the instant of the query.

In the stock `zte_tpd.ko`, `syna_dev_connect` powers the controller before reset. `syna_spi_hw_reset` waits 80 ms after releasing reset. The detection path calls `syna_tcm_v1_detect`, which requests 54 bytes in the first SPI read. The software SPI path follows this timing and transfer size in 0.5.1. On a failed burst it waits another 120 ms before issuing IDENTIFY. The driver leaves both regulators under firmware control.

## Results on the NX809J

UEFI 0.5.6 reported both regulators enabled and ready. GPIO48–51 each advertised eGPIO and needed the local path selected. With that routing retained, both UEFI and WinPE read header `A5 10 1C 00`. The ID report showed application mode 1. This was the first setup that delivered finger frames in PE.

The stock `zte_tpd.ko` reads maximum X and Y from offsets 32 and 34 of application info. Its input setup uses those values for the axes. One branch of the touch handler divides positions by ten for boot mode 4. We keep the original coordinates and use the controller's maxima to scale them into the fixed HID descriptor. The exact maxima and orientation still need checking on the phone.

## Firmware interface

`ACPI\ZTE0001` uses the GPIO provider/reset-connection path. The driver selects the polling timer directly for `ACPI\ZTE0002` or `ACPI\VEN_ZTE&DEV_0002` during device creation. The INF setting is a fallback. The polling path expects the reset and IRQ pages as assigned memory resources, alongside the SPI engine resources. It checks IRQ level using a passive WDF timer without a GPIO controller driver.

The MMIO backend checks for GENI SPI firmware. If the FIFO is disabled it requires the polling hardware ID and an assigned SPI pin range. It refuses to switch an active engine, or pins with unexpected mux settings. No DMA descriptors, GENI firmware loading or PMIC programming are involved. The SPB backend remains unverified.

The stock recovery device tree assigns GPIO48–51 to SE19 with 6 mA drive. The canoe pin controller offsets and bit positions come from the vendor pinctrl modules. The stock alternate-function CS bias is separate from the software SPI idle state. In GPIO mode the driver drives CS high and clock low, leaves MISO as an input and checks control and latch readback. The 1 us half-cycle delay sets an upper bound near 500 kHz. Preemption and MMIO overhead can stretch transfers. The restore path runs on failed setup, failed controller start and D0 exit.

The legacy `ProgramTlmm` option has been retired. The FIFO path relies on UEFI pin setup. `GeniClockSelect` and `GeniClockDivider` apply only to hardware FIFO transfers and default to 0 and 2.

Firmware-side resource declarations and handoff code are outside this standalone repository. TouchComm v1 and the recovered report configuration are implemented here. Optional CRC/vendor extensions and physical contact geometry remain unverified.
