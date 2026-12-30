#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_suite
SRC="$OUT/src_erhai_cpupwr"
PKG="$OUT/pkg_cpupwr_v261218"
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
WDK_ROOT=${ERHAI_WOA_ROOT}/wdk
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
PFX=${ERHAI_WOA_ROOT}/certs/erhai_test.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer
SHIM=${ERHAI_WOA_ROOT}/drivers/erhai_wifi/erhai_shims.c

mkdir -p "$OUT/obj/cpupwr"

COMMON_FLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -D_UNICODE -DUNICODE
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

clang "${COMMON_FLAGS[@]}" -fno-builtin -o "$OUT/obj/loadcfg.obj" "$SHIM"

cat > "$OUT/obj/cpupwr/idle.S" <<'ASM'
    .text
    .globl SmPsci
    .p2align 2
SmPsci:
    mov x2, #0
    mov x3, #0
    smc #0
    mrs x18, tpidr_el1
    and x18, x18, #0xfffffffffffff000
    ret
ASM
clang --target=aarch64-pc-windows-msvc -c -o "$OUT/obj/cpupwr/idle.obj" "$OUT/obj/cpupwr/idle.S"

for f in power.c pep.c scmi.c thermal.c; do
  clang "${COMMON_FLAGS[@]}" -std=c17 -I"$SRC" -I"$OUT/src_erhai_gpu_base/platform" -I"$OUT/shared_inc" \
    -o "$OUT/obj/cpupwr/${f%.c}.obj" "$SRC/$f"
done

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj/cpupwr/qcom_cpupwr.unsigned.sys" \
  "$OUT/obj/cpupwr/power.obj" "$OUT/obj/cpupwr/pep.obj" "$OUT/obj/cpupwr/scmi.obj" \
  "$OUT/obj/cpupwr/thermal.obj" "$OUT/obj/cpupwr/idle.obj" "$OUT/obj/loadcfg.obj" \
  "/libpath:$LIB_WDK" "/libpath:$WDK_ROOT" \
  ntoskrnl.lib hal.lib wdmsec.lib bufferoverflowfastfailk.lib libcntpr.lib

rm -f "$PKG/qcom_cpupwr.sys"
osslsigncode sign -pkcs12 "$PFX" -pass "" -n "OnePlus Pad 2 Pro SM8750 CPU Power (Cc)" -h sha256 \
  -in "$OUT/obj/cpupwr/qcom_cpupwr.unsigned.sys" -out "$PKG/qcom_cpupwr.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$PKG/qcom_cpupwr.sys" >/dev/null

python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$PKG/qcom_cpupwr.inf" --sys "$PKG/qcom_cpupwr.sys" \
  --hwid "ACPI\ERCP8750" --hwid "ROOT\QCOM_CPUPWR" \
  --out "$PKG/qcom_cpupwr.cat" --pfx "$PFX" --ca "$CA"

echo "BUILD CPUPWR OK: $(stat -c%s "$PKG/qcom_cpupwr.sys") bytes"
