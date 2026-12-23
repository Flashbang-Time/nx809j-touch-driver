# Use a Visual Studio developer PowerShell with the ARM64 SDK libraries.
param([Parameter(Mandatory=$true)][string]$sdk, [string]$link='link.exe')
$ErrorActionPreference='Stop'
& $link /nologo /machine:arm64 /subsystem:windows,10.00 /nodefaultlib /release /dynamicbase /nxcompat /entry:mainCRTStartup /include:_load_config_used /out:TouchCheck.exe TouchCheck.obj "$sdk/kernel32.Lib" "$sdk/User32.Lib" "$sdk/Gdi32.Lib" "$sdk/AdvAPI32.Lib"
if ($LASTEXITCODE) {throw 'app link'}
