#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_wifi
SRC_SMMU="$OUT/qcom-smmu"
SRC_WLAN=${ERHAI_WOA_ROOT}/drivers/erhai_wifi/src_erhai_wlan
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
INC_KMDF="$WDK/Include/wdf/kmdf/1.33"
LIB_KMDF="$WDK/Lib/wdf/kmdf/ARM64/1.33"
INC_NETCX="$INC_WDK/km/netcx/kmdf/adapter/2.5"
INC_NETCX_SHARED="$INC_SDK/shared/netcx/shared/1.0"
LIB_NETCX="$LIB_WDK/netcx/kmdf/adapter/2.5"
INC_WIFICX="$INC_WDK/km/wificx/1.2"
LIB_WIFICX="$LIB_WDK/wificx/1.2"
INC_WLAN="$INC_WDK/km/wlan/2.0"
LIB_WLAN="$LIB_WDK/wlan/2.0"

mkdir -p "$OUT/obj_smmu" "$OUT/obj_wlan" "$OUT/pkg_smmu" "$OUT/pkg_wlan"

COMMON_FLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -DNDIS_WDM=1 -DNDIS680=1
  -isystem "$INC_WDK/km"
  -isystem "$INC_WDK/km/crt"
  -isystem "$INC_WDK/shared"
  -isystem "$INC_SDK/shared"
  -isystem "$INC_SDK/km"
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft
  -Wno-pragma-pack -Wno-ignored-pragma-intrinsic
  -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers -Wno-duplicate-decl-specifier -Wno-dangling-else
  -ivfsoverlay ${ERHAI_WOA_ROOT}/wdk/vfs.json
)

if [[ ${WLAN_ONLY:-0} != 1 ]]; then
echo "=== [1/2] 编译并签名 qcom_smmu.sys ==="
clang "${COMMON_FLAGS[@]}" -std=c17 -I"$SRC_SMMU" -o "$OUT/obj_smmu/driver.obj" "$SRC_SMMU/driver.c"
clang "${COMMON_FLAGS[@]}" -std=c17 -I"$SRC_SMMU" -o "$OUT/obj_smmu/core.obj" "$SRC_SMMU/core.c"
clang "${COMMON_FLAGS[@]}" -fno-builtin -o "$OUT/obj_smmu/loadcfg.obj" ${ERHAI_WOA_ROOT}/drivers/erhai_wifi/erhai_shims.c

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj_smmu/qcom_smmu.unsigned.sys" \
  "$OUT/obj_smmu/driver.obj" "$OUT/obj_smmu/core.obj" "$OUT/obj_smmu/loadcfg.obj" \
  "/libpath:$LIB_WDK" ntoskrnl.lib hal.lib wdmsec.lib bufferoverflowfastfailk.lib libcntpr.lib

rm -f "$OUT/pkg_smmu/qcom_smmu.sys"
osslsigncode sign -pkcs12 ${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx -pass "" \
  -n "OnePlus Pad 2 Pro SM8750 SMMU" -h sha256 \
  -in "$OUT/obj_smmu/qcom_smmu.unsigned.sys" -out "$OUT/pkg_smmu/qcom_smmu.sys"
ls -lh "$OUT/pkg_smmu/qcom_smmu.sys"
${ERHAI_WOA_ROOT}/venv/bin/python ${ERHAI_WOA_ROOT}/tools/erhai_catalog.py "$OUT/pkg_smmu/qcom_smmu.inf"
fi

echo "=== [2/2] 编译并签名 qcom_wlan.sys (KMDF 1.33 + NetAdapterCx 2.5 + WiFiCx 1.2) ==="
WLAN_FLAGS=(
  "${COMMON_FLAGS[@]}"
  -DNETADAPTER_VERSION_MAJOR=2 -DNETADAPTER_VERSION_MINOR=5 -DNET_VERSION_MAJOR=2 -DNET_VERSION_MINOR=5
  -DWIFI_VERSION_MAJOR=1 -DWIFI_VERSION_MINOR=2
  -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=33
  -I"$SRC_WLAN"
  -I"$SRC_SMMU/.."
  -I"$SRC_WLAN/.."
  -isystem "$OUT/inc_fix" -isystem "$INC_KMDF"
  -isystem "$INC_NETCX"
  -isystem "$INC_NETCX_SHARED"
  -isystem "$INC_WIFICX"
  -isystem "$INC_WLAN"
)

C_FILES=(
  driver.c tdls.c tdls-crypto.c ce.c dp.c stage6.c stage7.c
  capabilities.c phy.c phy-advanced.c aggregation.c twt.c
  channel-switch.c station.c management.c keys.c stage7-dp.c
  pcie.c mhi.c qrtr.c qmi.c
)
CPP_FILES=(
  stage8.cpp balance.cpp sae.cpp ft.cpp roaming.cpp
  p2p.cpp hotspot.cpp stage8-queue.cpp stage8-keys.cpp
)

OBJS=()
for f in "${C_FILES[@]}"; do
  obj="$OUT/obj_wlan/${f%.c}.obj"
  clang "${WLAN_FLAGS[@]}" -std=c17 -o "$obj" "$SRC_WLAN/$f"
  OBJS+=("$obj")
done
for f in "${CPP_FILES[@]}"; do
  obj="$OUT/obj_wlan/${f%.cpp}.obj"
  clang++ "${WLAN_FLAGS[@]}" -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -o "$obj" "$SRC_WLAN/$f"
  OBJS+=("$obj")
done

clang "${COMMON_FLAGS[@]}" -fno-builtin -o "$OUT/obj_wlan/loadcfg.obj" ${ERHAI_WOA_ROOT}/drivers/erhai_wifi/erhai_shims.c
OBJS+=("$OUT/obj_wlan/loadcfg.obj")

clang -E -xc -DRC_INVOKED=1 -D_WIN32=1 -ivfsoverlay ${ERHAI_WOA_ROOT}/wdk/vfs.json \
  -isystem "$INC_SDK/um" -isystem "$INC_SDK/shared" \
  "$SRC_WLAN/kmdf/qcom_wlan.rc" -o "$OUT/obj_wlan/qcom_wlan.pp.rc"
llvm-rc /no-preprocess /fo "$OUT/obj_wlan/qcom_wlan.res" "$OUT/obj_wlan/qcom_wlan.pp.rc"
OBJS+=("$OUT/obj_wlan/qcom_wlan.res")

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:FxDriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj_wlan/qcom_wlan.unsigned.sys" \
  "${OBJS[@]}" \
  "/libpath:$LIB_WDK" "/libpath:$LIB_KMDF" "/libpath:$LIB_NETCX" "/libpath:$LIB_WIFICX" "/libpath:$LIB_WLAN" \
  wdfdriverentry.lib wdfldr.lib netadaptercxstub.lib wificxstub.lib WificxTLVGenParse.lib \
  cng.lib fwpkclnt.lib netio.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib

rm -f "$OUT/pkg_wlan/qcom_wlan.sys"
osslsigncode sign -pkcs12 ${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx -pass "" \
  -n "OnePlus Pad 2 Pro WCN7861 Wi-Fi 7" -h sha256 \
  -in "$OUT/obj_wlan/qcom_wlan.unsigned.sys" -out "$OUT/pkg_wlan/qcom_wlan.sys"
ls -lh "$OUT/pkg_wlan/qcom_wlan.sys"
osslsigncode verify -CAfile ${ERHAI_WOA_ROOT}/certs/erhai_test.cer -in "$OUT/pkg_wlan/qcom_wlan.sys"
${ERHAI_WOA_ROOT}/venv/bin/python ${ERHAI_WOA_ROOT}/tools/erhai_catalog.py "$OUT/pkg_wlan/qcom_wlan.inf"
