#!/usr/bin/env bash
set -euo pipefail

OUT=${ERHAI_WOA_ROOT}/drivers/erhai_suite
SRC="$OUT/src_erhai_gpu_base/qcom-gpu"
ERHAI_GPU=$OUT/src_erhai_gpu
WDK=${ERHAI_WOA_ROOT}/wdk/wdk/c
SDK=${ERHAI_WOA_ROOT}/wdk/sdk/c
WDK_ROOT=${ERHAI_WOA_ROOT}/wdk
INC_WDK=$(ls -d "$WDK"/Include/10.0.* | tail -n 1)
INC_SDK=$(ls -d "$SDK"/Include/10.0.* | tail -n 1)
LIB_WDK=$(ls -d "$WDK"/Lib/10.0.*/km/ARM64 | tail -n 1)
PFX=${ERHAI_WOA_ROOT}/certs/leaf_prod/leaf_prod.pfx
CA=${ERHAI_WOA_ROOT}/certs/erhai_test.cer

mkdir -p "$OUT/obj/gpu" "$OUT/pkg_gpu"

# 构造统一源码暂存树：保证所有编译单元看到完全一致的 gpu.h / adapter.h 结构体布局，且不污染参考源码目录
STAGE="$OUT/obj/gpu/stage_src"
rm -rf "$STAGE"
mkdir -p "$STAGE/qcom-gpu/wddm"
cp -a "$SRC"/*.c "$SRC"/*.h "$STAGE/qcom-gpu/" 2>/dev/null || true
cp -a "$SRC/wddm"/*.c "$SRC/wddm"/*.h "$SRC/wddm"/*.inc "$SRC/wddm"/*.rc "$STAGE/qcom-gpu/wddm/" 2>/dev/null || true
for sib in "$SRC"/../*; do
  base=$(basename "$sib")
  [ "$base" = "qcom-gpu" ] && continue
  ln -sfn "$sib" "$STAGE/$base"
done
for f in uapi.h gpu.h policy.h iris.h iris-memory.h gmu.c gpu.c hardware.c mmu.c iris.c power.c; do
  [ -f "$ERHAI_GPU/$f" ] && cp -f "$ERHAI_GPU/$f" "$STAGE/qcom-gpu/$f"
done
for f in dpu.c dpu.h dp_bridge.h dp_bridge.cpp adapter.h adapter-info.c scheduler.c bridge.c memory.c miniport.c display-power.c display.c gpu-scanout.c gpu-scanout-builder.h scanout.c sparse.inc video-escape.h; do
  [ -f "$ERHAI_GPU/$f" ] && cp -f "$ERHAI_GPU/$f" "$STAGE/qcom-gpu/wddm/$f"
done
mkdir -p "$STAGE/qcom-gpu/wddm/dp"
cp -af "$ERHAI_GPU/dp"/*.h "$STAGE/qcom-gpu/wddm/dp/"

cat > "$OUT/obj/gpu/smc.S" <<'ASM'
    .text
    .globl GpuSmc
    .p2align 2
GpuSmc:
    stp x19, x20, [sp, #-32]!
    stp x29, x30, [sp, #16]
    mov x19, x0
    ldp x0, x1, [x19]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
    smc #0
    mrs x18, tpidr_el1
    and x18, x18, #0xfffffffffffff000
    stp x0, x1, [x19]
    stp x2, x3, [x19, #16]
    stp x4, x5, [x19, #32]
    stp x6, x7, [x19, #48]
    ldp x29, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret

    .globl IrisSmc
    .p2align 2
IrisSmc:
    stp x19, x20, [sp, #-32]!
    stp x29, x30, [sp, #16]
    mov x19, x0
    ldp x0, x1, [x19]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
1:
    smc #0
    mrs x18, tpidr_el1
    and x18, x18, #0xfffffffffffff000
    cmp w0, #1
    b.ne 2f
    ldr x1, [x19, #8]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldr x7, [x19, #56]
    b 1b
2:
    stp x0, x1, [x19]
    stp x2, x3, [x19, #16]
    stp x4, x5, [x19, #32]
    stp x6, x7, [x19, #48]
    ldp x29, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret
ASM
clang --target=aarch64-pc-windows-msvc -c -o "$OUT/obj/gpu/smc.obj" "$OUT/obj/gpu/smc.S"

FLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.40 -nostdinc
  -O2 -c -ffreestanding -fno-stack-protector -mstrict-align -std=c17
  -D_ARM64_=1 -DARM64=1 -D_WIN64=1 -D_KERNEL_MODE=1
  -DNTDDI_VERSION=0x0A000010 -D_WIN32_WINNT=0x0A00 -DPOOL_NX_OPTIN=1
  -D_UNICODE -DUNICODE
  -I"$STAGE/qcom-gpu" -I"$STAGE/qcom-gpu/wddm" -I"$STAGE"
  -isystem "$INC_WDK/km" -isystem "$INC_WDK/km/crt" -isystem "$INC_WDK/shared"
  -isystem "$INC_SDK/shared" -isystem "$INC_SDK/km"
  -Wno-unknown-pragmas -Wno-ignored-attributes -Wno-microsoft -Wno-pragma-pack
  -Wno-ignored-pragma-intrinsic -Wno-unused-parameter -Wno-unused-function
  -Wno-missing-field-initializers -Wno-duplicate-decl-specifier -Wno-dangling-else
  -Wno-sizeof-array-div -Wno-incompatible-function-pointer-types
  -ivfsoverlay "$WDK_ROOT/vfs.json"
)

if [ ! -f "$OUT/obj/loadcfg.obj" ]; then
  clang "${FLAGS[@]}" -fno-builtin -o "$OUT/obj/loadcfg.obj" ${ERHAI_WOA_ROOT}/drivers/erhai_wifi/erhai_shims.c
fi
OBJS=("$OUT/obj/gpu/smc.obj" "$OUT/obj/loadcfg.obj")
for f in gmu.c hardware.c power.c gpu.c mmu.c iris.c; do
  clang "${FLAGS[@]}" -o "$OUT/obj/gpu/${f%.c}.obj" "$STAGE/qcom-gpu/$f"
  OBJS+=("$OUT/obj/gpu/${f%.c}.obj")
done
for f in dpu.c adapter-info.c scheduler.c shared-memory.c bridge.c memory.c miniport.c display-power.c display.c gpu-scanout.c scanout.c; do
  clang "${FLAGS[@]}" -o "$OUT/obj/gpu/wddm_${f%.c}.obj" "$STAGE/qcom-gpu/wddm/$f"
  OBJS+=("$OUT/obj/gpu/wddm_${f%.c}.obj")
done
CPP_FLAGS=()
for fl in "${FLAGS[@]}"; do
  [ "$fl" = "-std=c17" ] && continue
  CPP_FLAGS+=("$fl")
done
CLANG_RES_INC=$(clang -print-resource-dir)/include
clang++ "${CPP_FLAGS[@]}" -std=c++20 -fno-exceptions -fno-rtti \
  -isystem "$CLANG_RES_INC" \
  -I"$STAGE/qcom-gpu/wddm/dp" \
  -o "$OUT/obj/gpu/wddm_dp_bridge.obj" "$STAGE/qcom-gpu/wddm/dp_bridge.cpp"
OBJS+=("$OUT/obj/gpu/wddm_dp_bridge.obj")

# 版本资源和安装清单只能有一个版本来源。
GPU_VERSION=$(python3 -c 'import pathlib,re,sys; print(re.search(r"(?im)^DriverVer\s*=\s*[\d/]+,\s*(\d+\.\d+\.\d+\.\d+)\s*$", pathlib.Path(sys.argv[1]).read_text()).group(1))' "$OUT/pkg_gpu/qcom_gpu.inf")
clang -E -xc -DRC_INVOKED=1 -D_WIN32=1 \
  -ivfsoverlay "$WDK_ROOT/vfs.json" \
  -isystem "$INC_SDK/um" -isystem "$INC_SDK/shared" \
  "-DALS_DRIVER_VERSION=${GPU_VERSION//./,}" \
  "-DALS_DRIVER_VERSION_TEXT=$GPU_VERSION" \
  "$SRC/wddm/qcom_gpu.rc" -o "$OUT/obj/gpu/qcom_gpu.pp.rc"
llvm-rc /no-preprocess /fo "$OUT/obj/gpu/qcom_gpu.res" "$OUT/obj/gpu/qcom_gpu.pp.rc"
OBJS+=("$OUT/obj/gpu/qcom_gpu.res")

lld-link /driver /subsystem:native,10.0 /dynamicbase /fixed:no \
  /include:ErhaiRelocAnchor /machine:arm64 /entry:DriverEntry \
  /nodefaultlib /release /version:10.0 /tsaware:no /integritycheck \
  /out:"$OUT/obj/gpu/qcom_gpu.unsigned.sys" \
  "${OBJS[@]}" \
  "/libpath:$LIB_WDK" "/libpath:$WDK_ROOT" \
  displib.lib wdmsec.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib libcntpr.lib

rm -f "$OUT/pkg_gpu/qcom_gpu.sys"
osslsigncode sign -pkcs12 "$PFX" -pass "" -n "OnePlus Pad 2 Pro Adreno 830 GPU" -h sha256 \
  -in "$OUT/obj/gpu/qcom_gpu.unsigned.sys" -out "$OUT/pkg_gpu/qcom_gpu.sys" >/dev/null
osslsigncode verify -CAfile "$CA" -in "$OUT/pkg_gpu/qcom_gpu.sys" >/dev/null
${ERHAI_WOA_ROOT}/venv/bin/python ${ERHAI_WOA_ROOT}/tools/erhai_catalog.py "$OUT/pkg_gpu/qcom_gpu.inf"
ls -lh "$OUT/pkg_gpu/qcom_gpu.sys"
echo "GPU KM BUILD SUCCEEDED"
