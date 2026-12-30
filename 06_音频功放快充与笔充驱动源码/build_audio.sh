#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_suite
AUD=$OUT/src_erhai_audio
SHARED=$OUT/shared_inc
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
WDK_ROOT=${ERHAI_WOA_ROOT}/wdk
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
PFX=${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer

mkdir -p "$OUT/obj/audio" "$OUT/pkg_audio_v261218"
rm -f "$OUT/obj/audio"/*.obj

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

AUD_INC=(
  -I"$AUD" -I"$AUD/ar" -I"$AUD/power"
  -I"$OUT/src_erhai_sensors" -I"$OUT/src_erhai_batt"
  -I"$SHARED" -I"$SHARED/qcom-sensors" -I"$SHARED/qcom-smmu" -I"$SHARED/qcom-keys" -I"$SHARED/ti-batt"
)

for cfile in \
  "$AUD/driver.c" \
  "$AUD/link.c" \
  "$AUD/charge.c" \
  "$AUD/erhai_aw88261.c" \
  "$AUD/erhai_mic.c" \
  "$AUD/erhai_audio_run.c" \
  "$AUD/ar/PianoGpr.c" \
  "$AUD/ar/PianoAudioReach.c" \
  "$AUD/ar/AudioSequence.c" \
  "$AUD/ar/BatteryBattmgr.c"
do
  bname=$(basename "$cfile" .c)
  clang "${COMMON_FLAGS[@]}" "${AUD_INC[@]}" -o "$OUT/obj/audio/${bname}.obj" "$cfile"
done

for cppfile in \
  "$AUD/wavert.cpp" \
  "$AUD/erhai_fastchg.cpp" \
  "$AUD/erhai_penchg.cpp" \
  "$AUD/erhai_torch.cpp"
do
  bname=$(basename "$cppfile" .cpp)
  clang++ "${COMMON_FLAGS[@]}" -std=c++17 -fno-exceptions -fno-rtti "${AUD_INC[@]}" \
    -o "$OUT/obj/audio/${bname}.obj" "$cppfile"
done

clang --target=aarch64-pc-windows-msvc -c -o "$OUT/obj/audio/qcom_smc.obj" "$AUD/qcom_smc.S"

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /libpath:"$LIB_WDK" \
  "$OUT/obj/audio"/*.obj "$OUT/obj/loadcfg.obj" \
  ntoskrnl.lib hal.lib wdmsec.lib portcls.lib ks.lib ksguid.lib ntstrsafe.lib bufferoverflowfastfailk.lib libcntpr.lib \
  /out:"$OUT/obj/audio/sia9177_unsigned.sys"

rm -f "$OUT/pkg_audio_v261218/sia9177.sys"
osslsigncode sign -pkcs12 "$PFX" -pass "" -n "OnePlus Pad 2 Pro Audio & Power Hub (Cc)" -h sha256 \
  -in "$OUT/obj/audio/sia9177_unsigned.sys" -out "$OUT/pkg_audio_v261218/sia9177.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$OUT/pkg_audio_v261218/sia9177.sys" >/dev/null
ls -lh "$OUT/pkg_audio_v261218/sia9177.sys"
echo "SIA9177_BUILD_OK"
