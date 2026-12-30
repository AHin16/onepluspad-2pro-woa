#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_suite
CAM_SRC="$OUT/src_erhai_cam"
ORIG_SRC=${ERHAI_REF_ROOT}/src
ORIG_CAM="$ORIG_SRC/qcom-cam"

WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
WDK_ROOT=${ERHAI_WOA_ROOT}/wdk
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
INC_KMDF="$WDK/Include/wdf/kmdf/1.33"
LIB_KMDF="$WDK/Lib/wdf/kmdf/ARM64/1.33"

VC=${ERHAI_WOA_ROOT}/msvc/vc/Contents/VC/Tools/MSVC/14.44.35207
SDK_LIB_ARM64=${ERHAI_WOA_ROOT}/msvc/sdk_arm64/c
VFS_UM=${ERHAI_WOA_ROOT}/out/mesa/vfs_windows.json

PFX=${ERHAI_WOA_ROOT}/certs/erhai_test.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer
SHIM=${ERHAI_WOA_ROOT}/drivers/erhai_wifi/erhai_shims.c

mkdir -p "$OUT"/{obj/cam,obj/cam_video,obj/cam_gpu,pkg_cam,pkg_cam_video}

# 仅在本地不存在时复制平台通用源，避免覆盖适配修改
for f in cci.c cpas.c scm.c; do
  if [ ! -f "$CAM_SRC/$f" ]; then
    cp "$ORIG_CAM/$f" "$CAM_SRC/$f"
  fi
done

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

KMDF_FLAGS=(
  "${COMMON_FLAGS[@]}"
  -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=33
  -isystem ${ERHAI_WOA_ROOT}/drivers/erhai_wifi/inc_fix
  -isystem "$INC_KMDF"
)

clang "${COMMON_FLAGS[@]}" -fno-builtin -o "$OUT/obj/cam/loadcfg.obj" "$SHIM"

sign_bin() {
  local in_bin="$1" out_bin="$2" desc="$3"
  rm -f "$out_bin"
  osslsigncode sign -pkcs12 "$PFX" -pass "" -n "$desc" -h sha256 -in "$in_bin" -out "$out_bin" >/dev/null
  osslsigncode verify -CAfile "$CA" -in "$out_bin" >/dev/null
  echo "  [SIGNED] $(basename "$out_bin") ($(stat -c%s "$out_bin") bytes)"
}

echo "=== [1/3] 编译 qcom_cam.sys (SM8750 双摄控制与采集 KMDF) ==="
CAM_OBJS=()
for f in driver.c cci.c sensors.c focus.c flash.c platform.c rpmh.c capture.c cpas.c scm.c; do
  clang "${KMDF_FLAGS[@]}" -std=c17 \
    -I"$CAM_SRC" -I"$ORIG_CAM" -I"$ORIG_SRC" \
    -o "$OUT/obj/cam/${f%.c}.obj" "$CAM_SRC/$f"
  CAM_OBJS+=("$OUT/obj/cam/${f%.c}.obj")
done
for s in scm-slow.S cpu-map.S; do
  clang --target=aarch64-pc-windows-msvc -c -o "$OUT/obj/cam/${s%.S}.obj" "$CAM_SRC/$s"
  CAM_OBJS+=("$OUT/obj/cam/${s%.S}.obj")
done

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:FxDriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj/cam/qcom_cam.unsigned.sys" \
  "${CAM_OBJS[@]}" "$OUT/obj/cam/loadcfg.obj" \
  "/libpath:$LIB_WDK" "/libpath:$LIB_KMDF" "/libpath:$WDK_ROOT" \
  wdfdriverentry.lib wdfldr.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib
sign_bin "$OUT/obj/cam/qcom_cam.unsigned.sys" "$OUT/pkg_cam/qcom_cam.sys" "OnePlus Pad 2 Pro SM8750 Camera Controller"

echo "=== [2/3] 编译 qcom_cam_gpu.exe (Adreno D3D11 RAW 去马赛克服务) ==="
clang-cl --target=aarch64-pc-windows-msvc -fuse-ld=lld \
  /clang:-ivfsoverlay /clang:"$VFS_UM" \
  /imsvc "$VC/include" \
  /imsvc "$INC_SDK/ucrt" /imsvc "$INC_SDK/shared" /imsvc "$INC_SDK/um" /imsvc "$INC_SDK/winrt" \
  /imsvc "$INC_WDK/um" /imsvc "$INC_WDK/shared" \
  /I "$ORIG_CAM" \
  /std:c++17 /O2 /EHsc /MT /DUNICODE /D_UNICODE \
  -Wno-missing-field-initializers -Wno-unused-parameter -Wno-microsoft \
  /Fo:"$OUT/obj/cam_gpu/service.obj" \
  /Fe:"$OUT/obj/cam_gpu/qcom_cam_gpu.unsigned.exe" \
  "$ORIG_CAM/gpu/service.cpp" \
  /link /LIBPATH:"$VC/lib/arm64" /LIBPATH:"$SDK_LIB_ARM64/um/arm64" /LIBPATH:"$SDK_LIB_ARM64/ucrt/arm64" \
  d3d11.lib dxgi.lib d3dcompiler.lib advapi32.lib
sign_bin "$OUT/obj/cam_gpu/qcom_cam_gpu.unsigned.exe" "$OUT/pkg_cam/qcom_cam_gpu.exe" "OnePlus Pad 2 Pro Camera GPU Processor"

cp -f "$CAM_SRC/qcom_cam.inf" "$OUT/pkg_cam/qcom_cam.inf"
python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$OUT/pkg_cam/qcom_cam.inf" \
  --sys "$OUT/pkg_cam/qcom_cam.sys" \
  --sys "$OUT/pkg_cam/qcom_cam_gpu.exe" \
  --hwid "ROOT\QCOM_CAM" \
  --out "$OUT/pkg_cam/qcom_cam.cat" --pfx "$PFX" --ca "$CA" >/dev/null
echo "  [CAT OK] qcom_cam.cat"

echo "=== [3/3] 编译 qcom_cam_video.sys (AVStream 相机驱动) ==="
clang "${COMMON_FLAGS[@]}" -std=c17 \
  -I"$CAM_SRC" -I"$ORIG_CAM/video" -I"$ORIG_CAM" -I"$ORIG_SRC" \
  -o "$OUT/obj/cam_video/avstream.obj" "$CAM_SRC/avstream.c"
lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj/cam_video/qcom_cam_video.unsigned.sys" \
  "$OUT/obj/cam_video/avstream.obj" "$OUT/obj/cam/loadcfg.obj" \
  "/libpath:$LIB_WDK" "/libpath:$WDK_ROOT" \
  ks.lib ksguid.lib wdmsec.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib
sign_bin "$OUT/obj/cam_video/qcom_cam_video.unsigned.sys" "$OUT/pkg_cam_video/qcom_cam_video.sys" "OnePlus Pad 2 Pro Camera Video Driver"

cp -f "$CAM_SRC/qcom_cam_video.inf" "$OUT/pkg_cam_video/qcom_cam_video.inf"
python3 ${ERHAI_WOA_ROOT}/tools/mkcat.py \
  --inf "$OUT/pkg_cam_video/qcom_cam_video.inf" \
  --sys "$OUT/pkg_cam_video/qcom_cam_video.sys" \
  --hwid "QCOM\SC1300CS" \
  --hwid "QCOM\SC820CS" \
  --out "$OUT/pkg_cam_video/qcom_cam_video.cat" --pfx "$PFX" --ca "$CA" >/dev/null
echo "  [CAT OK] qcom_cam_video.cat"

echo "=== ALL CAMERA PACKAGES BUILT ==="
ls -lh "$OUT/pkg_cam" "$OUT/pkg_cam_video"
