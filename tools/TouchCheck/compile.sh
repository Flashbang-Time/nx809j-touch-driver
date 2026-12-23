#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
kit="${NX_WDK_ROOT:-$HOME/.cache/wdk-28000.2526}"
export NX_WDK_ROOT="$kit"
sdk="$kit/sdk-base/c"; wdk="$kit/wdk/c"; ver=10.0.28000.0
python3 - <<'PYHEADERS'
from pathlib import Path
import os
root=Path(os.environ['NX_WDK_ROOT'])
dest=Path('headers'); dest.mkdir(exist_ok=True)
for d in [root/'sdk-base/c/Include/10.0.28000.0/um',root/'sdk-base/c/Include/10.0.28000.0/shared',root/'wdk/c/Include/10.0.28000.0/km/crt',root/'sdk-base/c/Include/10.0.28000.0/ucrt']:
    for f in d.glob('*.h'):
        p=dest/f.name.lower()
        if not p.exists(): p.symlink_to(f)
PYHEADERS

clang-cl-21 --target=aarch64-pc-windows-msvc /nologo /c /Od /GS- /W3 /WX /imsvcheaders /D_ARM64_ /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 "/imsvc$sdk/Include/$ver/um" "/imsvc$sdk/Include/$ver/shared" "/imsvc$wdk/Include/$ver/km/crt" "/imsvc$sdk/Include/$ver/ucrt" /FoTouchCheck.obj TouchCheck.c
