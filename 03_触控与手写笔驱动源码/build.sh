#!/usr/bin/env bash
set -euo pipefail
D=${ERHAI_WOA_ROOT}/drivers/erhai_touch
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -isystem "$INC_WDK/km"
  -isystem "$INC_WDK/km/crt"
  -isystem "$INC_SDK/shared"
  -isystem "$INC_SDK/km"
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -ivfsoverlay ${ERHAI_WOA_ROOT}/wdk/vfs.json
)

clang "${CFLAGS[@]}" -o "$D/erhai_touch.obj" "$D/erhai_touch.c"
clang "${CFLAGS[@]}" -fno-builtin -o "$D/loadcfg.obj" "$D/loadcfg.c"

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$D/erhai_touch.unsigned.sys" \
  "$D/erhai_touch.obj" "$D/loadcfg.obj" \
  "/libpath:$LIB_WDK" ntoskrnl.lib hal.lib vhfkm.lib bufferoverflowfastfailk.lib libcntpr.lib

PFX=${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer
rm -f "$D/erhai_touch.sys" "$D/erhai_touch.cat"
osslsigncode sign -pkcs12 "$PFX" -pass "" \
  -n "OnePlus Pad 2 Pro NT36536 Touch & Active Pen" -h sha256 \
  -in "$D/erhai_touch.unsigned.sys" -out "$D/erhai_touch.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$D/erhai_touch.sys" >/dev/null

python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$D/erhai_touch.inf" \
  --sys "$D/erhai_touch.sys" \
  --hwid "ACPI\\ERHI3653" \
  --out "$D/erhai_touch.cat" \
  --pfx "$PFX" --ca "$CA"

ls -lh "$D/erhai_touch.sys" "$D/erhai_touch.inf" "$D/erhai_touch.cat"
echo "TOUCH_104_PROD_OK"
