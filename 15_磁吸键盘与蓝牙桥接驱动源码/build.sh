#!/usr/bin/env bash
set -euo pipefail

D=${ERHAI_WOA_ROOT}/drivers/erhai_pogo_kb
ROOT=${ERHAI_WOA_ROOT}
WDK="$ROOT/wdk/wdk/c"
SDK="$ROOT/wdk/sdk/c"
MSVC="$ROOT/msvc"

INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
INC_KMDF="$WDK/Include/wdf/kmdf/1.33"
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
LIB_KMDF="$WDK/Lib/wdf/kmdf/ARM64/1.33"

VC_DIR=$(ls -d "$MSVC"/vc/Contents/VC/Tools/MSVC/* | tail -n 1)
SDK_UM_LIB="$MSVC/sdk_arm64/c/um/arm64"
SDK_UCRT_LIB="$MSVC/sdk_arm64/c/ucrt/arm64"

PFX="$ROOT/certs/leaf_prod/leaf_prod.pfx"
CA="$ROOT/certs/erhai_test.cer"

mkdir -p "$D/out/tests" "$D/pkg"

echo "=== [1/4] 运行 5 组协议/板级/手势/高精度滚轮单元测试 ==="
for t in tests board_test r8test r10test hirestest; do
  clang -std=c11 -O2 -Wall -Wextra -Wno-unused-function -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -o "$D/out/tests/$t" "$D/src/$t.c"
  "$D/out/tests/$t"
done

echo "=== [2/4] 交叉编译 ARM64 KMDF 1.33 驱动 erhai_pogo_kb.sys ==="
KM_CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -std=c11 -O2 -c
  -ffreestanding -fno-builtin -fno-stack-protector -fno-strict-aliasing -mstrict-align
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40
  -nostdinc
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000C
  -DPOOL_NX_OPTIN=1
  -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=33 -DKMDF_MINIMUM_VERSION_REQUIRED=33
  -isystem "$INC_WDK/km"
  -isystem "$INC_WDK/shared"
  -isystem "$INC_SDK/shared"
  -isystem "$INC_KMDF"
  -isystem "$INC_WDK/km/crt"
  -isystem "$(clang -print-resource-dir)/include"
  -Wall -Wextra -Werror
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-sizeof-array-div
  -ivfsoverlay "$ROOT/wdk/vfs.json"
)

clang "${KM_CFLAGS[@]}" -o "$D/out/erhai_pogo_kb.obj" "$D/src/device.c"

lld-link /nologo /driver /kernel /machine:arm64 /subsystem:native,10.00 \
  /entry:FxDriverEntry /nodefaultlib /dynamicbase /nxcompat /integritycheck \
  /opt:ref /opt:icf /release /Brepro /tsaware:no \
  /libpath:"$LIB_KMDF" /libpath:"$LIB_WDK" \
  "$D/out/erhai_pogo_kb.obj" \
  wdfdriverentry.lib wdfldr.lib ntoskrnl.lib hal.lib wmilib.lib \
  bufferoverflowfastfailk.lib vhfkm.lib libcntpr.lib \
  /out:"$D/out/erhai_pogo_kb.unsigned.sys" \
  /map:"$D/out/erhai_pogo_kb.map"

echo "=== [3/4] 统一生产证书签名并生成校验 CAT ==="
rm -f "$D/pkg/erhai_pogo_kb.sys" "$D/pkg/erhai_pogo_kb.cat"
osslsigncode sign -pkcs12 "$PFX" -pass "" \
  -n "OnePlus Pad 2 Pro Pogo Keyboard & Touchpad (OPD2413 R11.8.1)" -h sha256 \
  -in "$D/out/erhai_pogo_kb.unsigned.sys" -out "$D/pkg/erhai_pogo_kb.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$D/pkg/erhai_pogo_kb.sys" >/dev/null

PY="$ROOT/venv/bin/python3"
[ -x "$PY" ] || PY=python3
"$PY" "$ROOT/tools/erhai_catalog.py" "$D/pkg/erhai_pogo_kb.inf"

echo "=== [4/4] 交叉编译并签名四指桌面助手 OPD2413-Desktop.exe (ARM64) ==="
UM_CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -std=c11 -O2 -c
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40
  -nostdinc
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_CRT_SECURE_NO_WARNINGS
  -isystem "$VC_DIR/include"
  -isystem "$INC_SDK/ucrt"
  -isystem "$INC_SDK/um"
  -isystem "$INC_SDK/shared"
  -isystem "$(clang -print-resource-dir)/include"
  -Wall -Wextra -Werror
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -ivfsoverlay "$ROOT/wdk/vfs.json"
)

clang "${UM_CFLAGS[@]}" -o "$D/out/Desktop.obj" "$D/helper/Desktop.c"

lld-link /nologo /machine:arm64 /subsystem:windows,10.00 \
  /dynamicbase /nxcompat /opt:ref /opt:icf /release /Brepro \
  /libpath:"$VC_DIR/lib/arm64" /libpath:"$SDK_UCRT_LIB" /libpath:"$SDK_UM_LIB" \
  "$D/out/Desktop.obj" \
  libcmt.lib libvcruntime.lib libucrt.lib kernel32.lib user32.lib advapi32.lib \
  /out:"$D/out/OPD2413-Desktop.unsigned.exe"

rm -f "$D/out/OPD2413-Desktop.exe"
osslsigncode sign -pkcs12 "$PFX" -pass "" \
  -n "OnePlus Pad 2 Pro Pogo Four-Finger Desktop Helper (R10.2)" -h sha256 \
  -in "$D/out/OPD2413-Desktop.unsigned.exe" -out "$D/out/OPD2413-Desktop.exe" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$D/out/OPD2413-Desktop.exe" >/dev/null

cp -f "$D/out/OPD2413-Desktop.exe" "$ROOT/tools/OPD2413-Desktop.exe"

ls -lh "$D/pkg/erhai_pogo_kb.sys" "$D/pkg/erhai_pogo_kb.inf" "$D/pkg/erhai_pogo_kb.cat" "$D/out/OPD2413-Desktop.exe"
echo "POGO_KB_INTEGRATION_BUILD_OK"
