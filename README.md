# NX809J touch driver

An experimental Windows ARM64 touchscreen driver for the **RedMagic 11 Pro (NX809J / `qwjujube`)**, targeting the Synaptics S3910V.

Single-finger input worked on the NX809J in Windows PE with UEFI 0.5.6 and the 0.5.7 mouse-mode test package. Native multitouch and input in a full Windows 11 installation remain unverified.

## Native touch 0.5.8

The Windows 11 test build defaults to native touch. It retries failed reports on the polling device and tracks peak contact count. Touch Check shows simultaneous Windows pointers and independent trails. The ten-contact test uses a simulated HID sink. Phone validation is pending.

## Where things stand

With UEFI 0.5.6 and driver 0.5.1 the phone returned a Synaptics ID, reached stage `0x64`, started the HID device and submitted contact reports. The console showed changing counters, but there was no visible response to tapping or dragging.

One raw Y coordinate exceeded the HID range by more than five times. The old code clipped it to the bottom edge. Driver 0.5.7 maps the controller's range to the HID range before reporting contacts and records the last position on both sides. See the [testing notes](docs/testing.md).

The standard INF selects native touch. The 0.5.7 WinPE test INF selects one-finger mouse mode for ZTE0002. In an ARM64 WinPE VM, the native device started and answered the maximum-contact request, but the test window received no touch events during simulated drags and taps. Mouse mode sends absolute positions, a left press and a release through a separate HID descriptor. Only one descriptor is active at a time.

The tested setup needs UEFI to power the controller and select local control on GPIO48â€“51. On this phone SE19 has its FIFO disabled, so the driver uses GPIO SPI through the ZTE0002 resources.

## What is here

- `driver/`: KMDF driver, GENI SPI transport, controller setup, and Windows Virtual HID Framework integration.
- `protocol/`: TouchComm framing, controller information parsing, the recovered report layout, and HID report helpers.
- `tests/`: host-side protocol and report tests. These do not test the phone's hardware.
- [Touch Check](tools/TouchCheck/README.md) shows Windows input, runs a two-target tap test and records the last screen and sensor positions.
- [Hardware notes](docs/hardware.md): board assumptions and ACPI resources.
- [Testing notes](docs/testing.md): signing, deployment, and startup checkpoints.

## Build

The current build uses Linux, Clang/LLD 21, and Microsoft's ARM64 WDK and SDK **10.0.28000.0**. KMDF is targeted at **1.31**.

Extract the matching official packages into this layout:

```text
$NX_WDK_ROOT/
  wdk/c/Include/...
  wdk/c/Lib/...
  sdk-base/c/Include/...
```

Then run:

```sh
export NX_WDK_ROOT=/path/to/extracted-kits
bash build-arm64.sh
```

Output: `build-arm64/NxSynaTouch.sys` and the INF. This step does not generate a catalog or sign the package. See the [testing notes](docs/testing.md) before loading it.

You can override the compiler and linker with `NX_CLANG_CL` and `NX_LLD_LINK`. The script defaults to `~/.cache/wdk-28000.2526` when `NX_WDK_ROOT` is unset.

The PE test package uses the Clang objects with the Microsoft linker. To reproduce that step, copy the seven objects to `build-arm64` on Windows. In a Visual Studio developer PowerShell session, run `./link-arm64.ps1 -WdkLib "C:\path\to\wdk\c\Lib"` with the ARM64 WDK libraries. Generate and sign the catalog after the final link and driver signing.

## Protocol, controller and GPIO tests

These need a C compiler and Make, not the Windows SDK:

```sh
make -C tests test
```

## Help wanted

Useful reports include the firmware revision, Windows build, ACPI device ID, device problem code/status, and the `NX*` startup values. If you change the transport, include a protocol test where practical and say what was actually tested on hardware.

GENI SPI, Synaptics TouchComm, Windows VHF, and board power sequencing are the areas where another pair of eyes would help most.

## References and license

Board research uses [Coding-BR's NX809J kernel tree](https://github.com/Coding-BR/android_kernel_nubia_sm8850_qwjujube), including the vendor touchscreen code and Qualcomm GENI SPI implementation. The original bring-up notes refer to revision `efee6f411184886b0fbdaf63fc9db36b3ed96036`.

Microsoft documents [Virtual HID Framework](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/virtual-hid-framework--vhf-), [KMDF](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/using-the-framework-to-develop-a-driver), and [test-signed driver loading](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option).

The driver and protocol sources retain their **GPL-2.0-only** SPDX notices. See [LICENSE](LICENSE). This is an independent port, with no affiliation to Nubia, Synaptics, Qualcomm, or Microsoft.
