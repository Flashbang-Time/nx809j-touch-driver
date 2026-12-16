# SPDX-License-Identifier: GPL-2.0-only
# Run in an MSVC developer shell with the compiled ARM64 objects.
param(
    [Parameter(Mandatory=$true)][string]$WdkLib,
    [string]$Objects = (Join-Path $PSScriptRoot 'build-arm64'),
    [string]$Linker = 'link.exe'
)
$ErrorActionPreference = 'Stop'
$km = Join-Path $WdkLib '10.0.28000.0/km/ARM64'
$wdf = Join-Path $WdkLib 'wdf/kmdf/ARM64/1.31'
$inputs = foreach ($name in 'controller','driver','geni','hid','syna_hid','syna_tcm','transport') {
    (Get-Item -LiteralPath (Join-Path $Objects "$name.obj")).FullName
}
$libs = @("$wdf/wdfdriverentry.lib", "$wdf/wdfldr.lib", "$km/vhfkm.lib",
          "$km/ntoskrnl.lib", "$km/hal.lib", "$km/bufferoverflowfastfailk.lib",
          "$km/libcntpr.lib")
$output = Join-Path $Objects 'NxSynaTouch.sys'
& $Linker /nologo /machine:arm64 /driver /kernel /subsystem:native,10.00 /nodefaultlib /release /dynamicbase /nxcompat /entry:FxDriverEntry "/out:$output" @inputs @libs
if ($LASTEXITCODE -ne 0) { throw "ARM64 link failed ($LASTEXITCODE)" }
