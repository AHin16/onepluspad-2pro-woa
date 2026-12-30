import os
#!/usr/bin/env python3
"""增量交叉编译一加 Pad 2 Pro (erhai) 改进版 a830_umd（ARM64 / X64）"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shutil
import subprocess
import sys

ace_src = Path(os.environ.get('ERHAI_REF_SRC', 'ref_src'))
local = ace_src / 'mesa'
umd = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/drivers/erhai_suite/src_erhai_umd')
output = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/out/mesa')
source = output / 'source'
shader_source = output / 'vkd3d-1.14'
vfs_path = output / 'vfs_windows.json'

vc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/vc/Contents/VC/Tools/MSVC/14.44.35207')
sdk_inc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/wdk/sdk/c/Include/10.0.26100.0')
wdk_inc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/wdk/wdk/c/Include/10.0.26100.0')
sdk_lib_arm64 = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/sdk_arm64/c')
sdk_lib_x64 = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/sdk_x64/c')
sdk_lib_x86 = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/sdk_x86/c')

headers = [vc / 'include'] + [sdk_inc / name for name in ['ucrt', 'shared', 'um', 'winrt']] + [wdk_inc / 'um', wdk_inc / 'shared']
arm64_lib_dirs = [vc / 'lib/arm64', sdk_lib_arm64 / 'um/arm64', sdk_lib_arm64 / 'ucrt/arm64']
x64_lib_dirs = [vc / 'lib/x64', sdk_lib_x64 / 'um/x64', sdk_lib_x64 / 'ucrt/x64']
x86_lib_dirs = [vc / 'lib/x86', sdk_lib_x86 / 'um/x86', sdk_lib_x86 / 'ucrt/x86']

def make_compiler(triple):
    c = ['clang-cl', f'--target={triple}', '-fuse-ld=lld', '/clang:-ivfsoverlay', '/clang:' + str(vfs_path)]
    for h in headers:
        c += ['/imsvc', str(h)]
    return c

umd_cpp_names = ['core', 'd3d11', 'driver', 'interop', 'pipeline', 'query', 'resource', 'shader', 'state', 'video']

def build_arch(arch):
    is_ec = (arch == 'x64')
    is_x86 = (arch == 'x86')
    triple = 'i686-pc-windows-msvc' if is_x86 else ('arm64ec-pc-windows-msvc' if is_ec else 'aarch64-pc-windows-msvc')
    machine = 'X86' if is_x86 else ('ARM64EC' if is_ec else 'ARM64')
    comp = make_compiler(triple)
    # ARM64 与 ARM64EC 均链接 arm64 库目录；x86 链接 x86 库目录
    lnk = ['/LIBPATH:' + str(p) for p in (x86_lib_dirs if is_x86 else arm64_lib_dirs)]
    base_build = output / ('umd-arm64' if is_x86 else ('umd-' + arch))
    out_build = output / ('erhai-umd-' + arch)
    ec_c_cache = output / 'erhai-umd-arm64ec'
    x86_c_cache = output / 'erhai-umd-x86-c'
    out_build.mkdir(parents=True, exist_ok=True)

    shader_dir = shader_source / 'libs/vkd3d-shader'
    common_dir = shader_source / 'libs/vkd3d-common'
    includes = [umd, base_build, shader_source / 'include', shader_source / 'include/private', shader_dir,
                source / 'include', local, Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/drivers/erhai_suite/src_erhai_gpu'), ace_src / 'qcom-gpu/wddm']
    args = ['/nologo', '/O2', '/MT' if (is_ec or is_x86) else '/MD', '/DNDEBUG', '/D_CRT_SECURE_NO_WARNINGS', '/D_USE_MATH_DEFINES',
            '/DLIBVKD3D_SHADER_SOURCE', '/DVKD3D_NO_TRACE_MESSAGES', '/DVKD3D_NO_DEBUG_MESSAGES', '/DVKD3D_NO_ERROR_MESSAGES', '/DUSE_GCC_ATOMIC_BUILTINS']
    args += ['/I' + str(p) for p in includes]
    cpp_flags = ['/W4', '/WX', '/clang:-Wno-unused-parameter', '/clang:-Wno-missing-field-initializers',
                 '/clang:-ferror-limit=8', '/std:c++20', '/EHa']

    if is_x86:
        x86_c_cache.mkdir(parents=True, exist_ok=True)
        c_sources = (
            [common_dir / n for n in ['debug.c', 'error.c', 'memory.c', 'utf8.c']] +
            [shader_dir / n for n in ['checksum.c', 'd3d_asm.c', 'd3dbc.c', 'dxbc.c', 'dxil.c', 'fx.c', 'glsl.c',
                                      'hlsl.c', 'hlsl_codegen.c', 'hlsl_constant_ops.c', 'ir.c', 'msl.c',
                                      'spirv.c', 'tpf.c', 'vkd3d_shader_main.c']] +
            [base_build / n for n in ['hlsl.tab.c', 'hlsl.yy.c', 'preproc.tab.c', 'preproc.yy.c']]
        )
        c_flags = ['/W0', '/TC']
        def compile_c(src):
            obj = x86_c_cache / (src.stem + '.obj')
            if obj.exists() and obj.stat().st_mtime >= src.stat().st_mtime:
                return obj
            res = subprocess.run(comp + args + c_flags + ['/c', str(src), '/Fo' + str(obj)], capture_output=True, text=True)
            if res.returncode:
                print(f'=== FAIL {src} ===\n{res.stdout}{res.stderr}', flush=True)
                raise RuntimeError(str(src))
            return obj
        with ThreadPoolExecutor(max_workers=6) as pool:
            c_objs = list(pool.map(compile_c, c_sources))

    def compile_cpp(name):
        src = umd / (name + '.cpp')
        obj = out_build / (name + '.obj')
        res = subprocess.run(comp + args + cpp_flags + ['/c', str(src), '/Fo' + str(obj)], capture_output=True, text=True)
        if res.returncode:
            print(f'=== FAIL {src} ===\n{res.stdout}{res.stderr}', flush=True)
            raise RuntimeError(str(src))
        return obj

    with ThreadPoolExecutor(max_workers=4) as pool:
        cpp_objs = list(pool.map(compile_cpp, umd_cpp_names))

    # 复用预编译好的 vkd3d-shader + vkd3d-common .obj
    if not is_x86:
        umd_obj_names = {n + '.obj' for n in umd_cpp_names}
        c_obj_dir = ec_c_cache if is_ec else base_build
        c_objs = sorted(p for p in c_obj_dir.glob('*.obj') if p.name not in umd_obj_names)
        assert len(c_objs) > 10, f'Expected vkd3d-shader objs in {c_obj_dir}, found {len(c_objs)}'

    dll_out = out_build / f'a830_umd_{arch}.dll'
    defn = base_build / 'a830_umd.def'
    cmd = ['lld-link', '/DLL', '/MACHINE:' + machine, '/OUT:' + str(dll_out),
           '/DEF:' + str(defn), *lnk, *[str(o) for o in c_objs], *[str(o) for o in cpp_objs],
           'kernel32.lib', 'user32.lib', 'gdi32.lib', 'advapi32.lib', 'oldnames.lib', 'uuid.lib']
    subprocess.run(cmd, check=True)
    print(f'BUILT OK ({machine}): {dll_out} ({dll_out.stat().st_size} bytes)', flush=True)
    return dll_out

if __name__ == '__main__':
    targets = sys.argv[1:] or ['arm64']
    for t in targets:
        build_arch(t)
