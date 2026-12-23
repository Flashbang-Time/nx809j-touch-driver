# Touch Check 0.5.7

This ARM64 WinPE app counts Windows messages. It tracks native touch separately from left-button presses, drags and releases. Only window input can draw the line or trigger a target. Registry snapshots supply the lower diagnostic rows. Use the NX809J lab image, which supplies the driver and creates X:\TouchLogs first.

Run `bash compile.sh` in this directory with the extracted kits from the driver build. Copy `TouchCheck.obj` to this directory on Windows, then use a Visual Studio developer PowerShell here.

```powershell
./link.ps1 -sdk 'C:\Program Files (x86)\Windows Kits\10\Lib\10.0.22621.0\um\arm64'
```

Keep the load configuration directory in the linked executable. The ARM64 build 28000 test VM returned 0xC000007B for builds without one.

Tap Console to close the test window. This leaves driver input and the PE command script running. The app writes `events.txt` on the RAM drive each second. In mouse mode the native Touch row can stay zero.
