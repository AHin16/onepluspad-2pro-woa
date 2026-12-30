#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_suite
SRC="$OUT/src_erhai_bt"
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
WDK_ROOT=${ERHAI_WOA_ROOT}/wdk
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
INC_KMDF="$WDK/Include/wdf/kmdf/1.33"
LIB_KMDF="$WDK/Lib/wdf/kmdf/ARM64/1.33"
PFX=${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer

mkdir -p "$OUT/obj/bt" "$OUT/pkg_bt"

KMDF_FLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align -std=c17
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -D_UNICODE -DUNICODE
  -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=33
  -I"$SRC"
  -isystem ${ERHAI_WOA_ROOT}/drivers/erhai_wifi/inc_fix
  -isystem "$INC_KMDF"
  -isystem "$INC_WDK/km"
  -isystem "$INC_WDK/km/crt"
  -isystem "$INC_WDK/shared"
  -isystem "$INC_SDK/shared"
  -isystem "$INC_SDK/km"
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -Wno-pragma-pack -Wno-ignored-pragma-intrinsic
  -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers
  -Wno-duplicate-decl-specifier -Wno-dangling-else -Wno-sizeof-array-div -Wno-incompatible-function-pointer-types
  -ivfsoverlay "$WDK_ROOT/vfs.json"
)

for f in driver.c uart.c firmware.c; do
  clang "${KMDF_FLAGS[@]}" -o "$OUT/obj/bt/${f%.c}.obj" "$SRC/$f"
done

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:FxDriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj/bt/qcom_bt.unsigned.sys" \
  "$OUT/obj/bt/driver.obj" "$OUT/obj/bt/uart.obj" "$OUT/obj/bt/firmware.obj" "$OUT/obj/loadcfg.obj" \
  "/libpath:$LIB_WDK" "/libpath:$LIB_KMDF" "/libpath:$WDK_ROOT" \
  wdfdriverentry.lib wdfldr.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib

rm -f "$OUT/pkg_bt/qcom_bt.sys"
osslsigncode sign -pkcs12 "$PFX" -pass "" -n "OnePlus Pad 2 Pro WCN7861 Bluetooth" -h sha256 \
  -in "$OUT/obj/bt/qcom_bt.unsigned.sys" -out "$OUT/pkg_bt/qcom_bt.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$OUT/pkg_bt/qcom_bt.sys" >/dev/null

python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$OUT/pkg_bt/qcom_bt.inf" --sys "$OUT/pkg_bt/qcom_bt.sys" \
  --hwid "ACPI\HMRB7861" --out "$OUT/pkg_bt/qcom_bt.cat" --pfx "$PFX" --ca "$CA" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$OUT/pkg_bt/qcom_bt.cat" >/dev/null

ls -lh "$OUT/pkg_bt/qcom_bt.sys" "$OUT/pkg_bt/qcom_bt.cat"
sha256sum "$OUT/pkg_bt/qcom_bt.sys" "$OUT/pkg_bt/qcom_bt.cat"
echo "BT KM BUILD SUCCEEDED"
