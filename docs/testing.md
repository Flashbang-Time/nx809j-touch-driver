# Testing on the phone

## Signing comes first

The build script outputs an unsigned driver. Generate a catalog with the Windows WDK's Inf2Cat, then test-sign the driver and catalog with your own code-signing certificate. Do not publish the private key.

The active Windows loader entry must have `TESTSIGNING` enabled before boot. Trust the matching public certificate in the test environment's Local Machine Root and Trusted Publishers stores. Adding a certificate alone does not enable test mode. Secure Boot policy can prevent enabling test mode.

Keep changes on the phone's PE media or development installation; do not accidentally edit your PC's default BCD. Keep a known-working PE image and boot configuration. RAM-booted PE settings do not necessarily persist across reboots.

The existing NX809J deployment setup imports its package certificate at startup. That helper and its certificate are not shipped here: a fresh build needs its own matching signing/deployment setup.

## Native ten-contact test in Windows 11

Use the 0.5.8 native package with MouseMode 0. Keep the 0.5.7 mouse PE for recovery. In Touch Check, hold two, five and ten contacts. Lift alternating fingers and replace them before releasing all. Live should return to zero. Peak counts simultaneous Windows touch pointers. Driver shows the maximum active tips submitted successfully to VHF, excluding lift records. Mouse input is counted separately.

NXPanelContacts records the panel limit. NXPeakTips and NXTouchSubmits track successful submissions. NXTouchFailures and NXTouchRetries track rejected submissions and polling retries. A successful submission alone cannot confirm Windows received a touch event.

## WinPE input mode

The source INF sets the driver parameter `MouseMode` to 0 for native touch. For the 0.5.7 PE package change the final DWORD on that line to 1 **before** creating and signing the catalog. This affects the ZTE0002 polling device only. A missing setting selects native touch. Mode 1 publishes one absolute mouse, PID 8092. It follows the original contact ID until lift, releases there and waits for all other fingers to lift before a new drag. Native touch uses PID 8091. A boot uses only one of these devices.

The WinPE test window counts messages delivered to the window. In mouse mode check the Mouse row and both tap targets. Zero native touch events are expected in that mode. With an actual finger, confirm that the line follows the finger and that lifting stops drawing.

## Read the actual failure

- Code 52 (`CM_PROB_UNSIGNED_DRIVER`): check the signature, certificate and boot policy first.
- Code 10 (`CM_PROB_FAILED_START`): one component in the device stack failed startup. Read the underlying problem status and checkpoints.
- A successful `drvload` result means the package was accepted. It does not prove working input.

## Startup values

The diagnostic build writes best-effort DWORDs below:

```text
HKLM\SYSTEM\CurrentControlSet\Services\NxSynaTouch\Parameters
```

In 0.5.8 the package and entry markers are both 8. `NXAdd` records entry into device creation. Look at PnP status first if these are missing. `NXStage` and `NXStatus` track startup and NTSTATUS. Registry output displays DWORDs in hexadecimal.

| NXStage (hex) | Meaning |
| --- | --- |
| `1` | Device added and settings read |
| `2` | WDF object creation returned |
| `3` | Resource validation |
| `4` | Resources mapped |
| `5` | VHF creation returned |
| `A` | Entering GENI initialization |
| `B` | Bus selection and setup returned |
| `C` | Checking reset and IRQ pin controls |
| `14` | Reset sequence |
| `1E` | Identification |
| `1F` | Identification parsed |
| `20` | Application information |
| `28` | Report configuration |
| `32` | Enabling reports |
| `64` | Controller start completed |

Other values include `NXPollingMode`, `NXSeLength`, `NXWrapperLength`, `NXGeniProtocol`, `NXGeniIfDisable`, FIFO depths/width, `NXStartupReadStatus`, `NXStartupMessage`, `NXControllerMode`, `NXLastCommand`, and `NXLastWriteStatus`.

`NXFirstTouchBytes` records the first touch report received by the ready controller path. `NXFirstHidStatus` records the first parsed frame's VHF submission result. Neither proves correct on-screen input. Missing checkpoints can mean that code was not reached or that the best-effort registry write failed.

The polling path also publishes a snapshot about every two seconds. Counters accumulate over the device context lifetime. Earlier errors or first-report values can survive another D0 entry.

| Values | What to check |
| --- | --- |
| `NXHardwareIdStatus`, `NXPollingMode` | On ZTE0002 expect a successful ID query (0) and polling mode 1. |
| `NXPins`, `NXSeLength` | Expect 3 (both reset and IRQ resources) and 0x4000 on ZTE0002. |
| `NXGeniProtocol`, `NXGeniIfDisable` | SPI protocol 1 with bit zero set selects GPIO SPI on ZTE0002. |
| `NXSoftMap` | 0 missing resource, 1 found, 2 mapped. |
| `NXSoftStage`, `NXSoftStatus` | 1 resource check, 2 engine idle check, 3 original pin state, 4 configuration readback, 5 ready. |
| `NXOldMux`, `NXPinReadback` | Original mux nibbles (GPIO48 lowest). Output latch mask should be A, with MOSI and CS high. This cannot verify voltage at the panel. |
| `NXBadPin`, `NXPinControl`, `NXGeniState` | Pin index in hex, control value if rejected and GENI status before switching. |
| `NXIrqAfterReset`, `NXFirstHeader` | 1 for IRQ asserted after reset. Check the first header against the latest. An A5 marker alone does not establish a valid ID. |
| `NXRstLow`, `NXRstHigh` | GPIO66 IO bits after reset assertion and release. Bit 1 is the output latch and bit 0 is the input sample. Expect 0 and 3 if it mirrors. FFFFFFFF means unsampled. |
| `NXIrqSeen`, `NXIdleMiso` | Levels sampled during the 80 ms wait after reset. 1 low only, 2 high only, 3 both, 0 no samples. IRQ is active low. Brief pulses can be missed. |
| `NXRxLevels`, `NXRxBytes` | Same level codes for MISO bits clocked in during startup, plus the number of whole bytes sampled. |
| `NXPadLow`, `NXPadHigh` | Output pad input samples during startup. MOSI 2, clock 4, CS 8. E/E means both states were observed on all three. Some pads may not mirror outputs. |
| `NXMarkerOffset` | Offset of the first A5 in the 54-byte burst. Zero is expected, 0x36 means absent. Only complete frames starting at byte zero with valid padding are decoded. |
| `NXHeader` | Most recent four received header bytes in wire order. A TouchComm marker is A5. Zero before any successful bus read is inconclusive. |
| `NXPolls`, `NXIrqReads` | Timer ticks and reads attempted while the IRQ pin was low. An unchanged IRQ counter while dragging warrants checking GPIO158 and controller power. |
| `NXBusErrors`, `NXBusError` | Read failures and most recent failing NTSTATUS in polling. |
| `NXFrames`, `NXParseErrors`, `NXParseError` | Touch reports, failed parses and last parser error magnitude. |
| `NXContacts`, `NXLastXY` | Frames with a finger or glove and the last such frame's first position. X occupies the upper 16 bits and Y the lower 16. |
| `NXHid` | Latest submission status, including empty frames. Zero alone cannot prove that the shell responded. |
| `NXRawMax`, `NXHidXY` | Controller maxima and last successfully submitted first position. X is in the upper 16 bits. Compare against `NXLastXY` during a single-finger drag. A zero maximum leaves that axis in the old pixel range. |
| `NXActive`, `NXReleases` | Current tip count in the last successful submission and cumulative lifted contacts. A quick tap can fall between snapshots. |
| `NXFeatures` | Successful replies to maximum contact count requests. Only used for native touch. |
| `NXMouseMode` | 1 for the one-finger mouse. NXHidXY shows the mapped panel point before conversion to the absolute mouse range 0..32767. NXActive is then 0 or 1. |

For a report, include the Windows build, firmware version, ACPI ID, device problem code/status, and available `NX*` values. Say whether the panel was touched, whether a HID touchscreen appeared, and whether any contact response occurred.
