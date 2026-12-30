#!/usr/bin/env bash
set -euo pipefail
D=${ERHAI_WOA_ROOT}/drivers/erhai_npu_mcdm_fix
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
PFX=${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -isystem "$INC_WDK/km" -isystem "$INC_WDK/shared" -isystem "$INC_WDK/km/crt"
  -isystem "$INC_SDK/shared" -isystem "$INC_SDK/km"
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-incompatible-function-pointer-types
  -ivfsoverlay ${ERHAI_WOA_ROOT}/wdk/vfs.json
)

clang "${CFLAGS[@]}" -o "$D/miniport.obj" "$D/miniport.c"
clang -E -x c -DRC_INVOKED -ivfsoverlay ${ERHAI_WOA_ROOT}/wdk/vfs.json -I"$INC_SDK/shared" -I"$INC_SDK/um" -I"$INC_WDK/km" \
  "$D/qcom_npu_mcdm.rc" -o "$D/qcom_npu_mcdm.pp.rc"
llvm-rc /no-preprocess /fo "$D/qcom_npu_mcdm.res" "$D/qcom_npu_mcdm.pp.rc"

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$D/qcom_npu_mcdm.unsigned.sys" \
  "$D/miniport.obj" "$D/qcom_npu_mcdm.res" ${ERHAI_WOA_ROOT}/drivers/erhai_suite/obj/loadcfg.obj \
  "/libpath:$LIB_WDK" "/libpath:${ERHAI_WOA_ROOT}/drivers/erhai_suite/obj/npu" \
  displib.lib qcom_npu.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib

mkdir -p "$D/pkg"
rm -f "$D/pkg/qcom_npu_mcdm.sys"
osslsigncode sign -pkcs12 "$PFX" -pass "" \
  -n "OnePlus Pad 2 Pro Hexagon NPU MCDM" -h sha256 \
  -in "$D/qcom_npu_mcdm.unsigned.sys" -out "$D/pkg/qcom_npu_mcdm.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$D/pkg/qcom_npu_mcdm.sys"

cp ${ERHAI_WOA_ROOT}/release-v2/Erhai-WoA-Drivers-Standard/Drivers/13_qcom_npu_mcdm/qcom_npu_mcdm.inf "$D/pkg/qcom_npu_mcdm.inf"
sed -i 's/26\.11\.30\.102/26.11.30.103/g' "$D/pkg/qcom_npu_mcdm.inf"
python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$D/pkg/qcom_npu_mcdm.inf" --sys "$D/pkg/qcom_npu_mcdm.sys" \
  --hwid "QCOM\NPU8750" --out "$D/pkg/qcom_npu_mcdm.cat" --pfx "$PFX" --ca "$CA"
ls -la "$D/pkg"
echo "NPU_MCDM_BUILD_OK"
