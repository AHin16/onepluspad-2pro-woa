#!/usr/bin/env python3
"""交叉编译一加 Pad 2 Pro (erhai) Adreno 830 完整用户态渲染栈
包含：Mesa 26.2.4 (Turnip Vulkan 1.4 + Zink OpenGL)、vkd3d 1.14 + a830_umd (D3D10/11)、
Iris 视频硬编/硬解 MFT、ARM64X 转发器、vkd3d-proton 3.1 + DXVK 2.7.1 (D3D12)
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request

root = Path(os.environ.get('ERHAI_REF_ROOT', 'ref_root'))
local = root / 'src/mesa'
output = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/out/mesa')
source = output / 'source'
build = output / 'arm64'
package = output / 'umd-package'
destination = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/drivers/erhai_suite/pkg_gpu_d3d12')

vc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/vc/Contents/VC/Tools/MSVC/14.44.35207')
redist = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/vc/Contents/VC/Redist/MSVC/14.44.35112')
sdk_inc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/wdk/sdk/c/Include/10.0.26100.0')
wdk_inc = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/wdk/wdk/c/Include/10.0.26100.0')
sdk_lib_arm64 = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/sdk_arm64/c')
sdk_lib_x64 = Path(os.environ.get('ERHAI_WOA_ROOT', '.') + '/msvc/sdk_x64/c')

mesa_version = '26.2.4'
mesa_commit = '96cb43121031992b85767f9c1be8f3f48e22b1d2'
mesa_sha256 = 'bce5f7fbebb934373b86c999a064d52fb5065878dc57f287f95346648ec832e9'
vkd3d_version = '1.14'
vkd3d_sha256 = 'c94015d59ebe8ae72c4d802af5ca1517d9744548842a4e776534612a8d905485'


def run(*args, cwd=None):
    print('>>>', ' '.join(str(a) for a in args), flush=True)
    subprocess.run([str(arg) for arg in args], check=True, cwd=cwd)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def copy(original, destination_path):
    destination_path.parent.mkdir(parents=True, exist_ok=True)
    if destination_path.exists():
        if original.read_bytes() == destination_path.read_bytes():
            return
        destination_path.chmod(0o644)
    shutil.copyfile(original, destination_path)


def ensure_case_insensitive_libs(lib_dirs):
    """在大小写敏感的 Linux 文件系统上为 .Lib 创建全小写软链，确保 lld-link 找到所有库"""
    for d in lib_dirs:
        if not d.is_dir():
            continue
        for p in list(d.iterdir()):
            low = p.name.lower()
            if low != p.name:
                target = d / low
                if not target.exists():
                    target.symlink_to(p.name)


def build_vfs_overlay(dirs, out_path):
    """生成 Clang VFS 大小写不敏感映射表，彻底解决 Linux 下 Windows 头文件大小写问题"""
    roots = []
    for base in dirs:
        if not base.is_dir():
            continue
        entries = []
        for dirpath, dirnames, filenames in os.walk(base):
            rel = os.path.relpath(dirpath, base)
            sub_entries = []
            for fn in filenames:
                sub_entries.append({
                    'type': 'file',
                    'name': fn,
                    'external-contents': os.path.join(dirpath, fn),
                })
            if rel == '.':
                entries.extend(sub_entries)
            else:
                # 构建嵌套目录树
                cur = entries
                for part in Path(rel).parts:
                    found = next((e for e in cur if e['type'] == 'directory' and e['name'] == part), None)
                    if not found:
                        found = {'type': 'directory', 'name': part, 'contents': []}
                        cur.append(found)
                    cur = found['contents']
                cur.extend(sub_entries)
        roots.append({
            'type': 'directory',
            'name': str(base),
            'contents': entries,
        })
    overlay = {
        'version': 0,
        'case-sensitive': False,
        'roots': roots,
    }
    write(out_path, json.dumps(overlay))
    return out_path


def download(url, path, checksum):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists():
        print('Downloading ' + url, flush=True)
        temporary = path.with_name(path.name + '.part')
        with urllib.request.urlopen(url, timeout=120) as response, temporary.open('wb') as target:
            shutil.copyfileobj(response, target)
        if hashlib.sha256(temporary.read_bytes()).hexdigest() != checksum:
            raise ValueError('Unexpected source archive: ' + str(temporary))
        temporary.replace(path)
    elif hashlib.sha256(path.read_bytes()).hexdigest() != checksum:
        raise ValueError('Unexpected source archive: ' + str(path))


output.mkdir(parents=True, exist_ok=True)

headers = [vc / 'include'] + [sdk_inc / name for name in ['ucrt', 'shared', 'um', 'winrt']] + [wdk_inc / 'um', wdk_inc / 'shared']
arm64_lib_dirs = [vc / 'lib/arm64', sdk_lib_arm64 / 'um/arm64', sdk_lib_arm64 / 'ucrt/arm64']
x64_lib_dirs = [vc / 'lib/x64', sdk_lib_x64 / 'um/x64', sdk_lib_x64 / 'ucrt/x64']

print('Preparing case-insensitive VFS overlay and lib symlinks...', flush=True)
ensure_case_insensitive_libs(arm64_lib_dirs + x64_lib_dirs)
vfs_path = build_vfs_overlay(headers, output / 'vfs_windows.json')

# 1. 下载并准备 Mesa 26.2.4 源码与补丁
if not source.exists():
    archive = output / ('mesa-' + mesa_version + '.tar.xz')
    download('https://archive.mesa3d.org/' + archive.name, archive, mesa_sha256)
    print('Extracting ' + archive.name, flush=True)
    with tarfile.open(archive) as archive_file:
        archive_file.extractall(output, filter='data')
    (output / ('mesa-' + mesa_version)).rename(source)
    (source / '.woa-upstream').write_text(mesa_sha256)
    run('git', '-C', source, 'init', '--quiet')

patch = local / 'mesa.patch'
if subprocess.run(['git', '-C', str(source), 'apply', '--ignore-whitespace', '--reverse', '--check', str(patch)], capture_output=True).returncode:
    run('git', '-C', source, 'apply', '--ignore-whitespace', '--check', patch)
    run('git', '-C', source, 'apply', '--ignore-whitespace', patch)

vulkan = source / 'src/freedreno/vulkan'
for name in ['tu_knl_windows.cc', 'tu_wsi_windows.cc', 'tu_wsi_windows.h', 'a830_composition.h']:
    copy(local / name, vulkan / name)
abi = (root / 'src/qcom-gpu/wddm/abi.h').read_text().replace('#include "../uapi.h"', '#include "qcom_gpu_uapi.h"')
for name in ['a830_windows.h', 'a830_host.h', 'a830_completion.h']:
    copy(local / name, vulkan / name)
copy(root / 'src/qcom-gpu/uapi.h', vulkan / 'qcom_gpu_uapi.h')
write(vulkan / 'a830_wddm_abi.h', abi)
copy(local / 'qcom_vulkan.h', source / 'src/gallium/drivers/zink/qcom_vulkan.h')

def make_compiler(triple):
    c = ['clang-cl', f'--target={triple}', '-fuse-ld=lld', '/clang:-ivfsoverlay', '/clang:' + str(vfs_path)]
    for h in headers:
        c += ['/imsvc', str(h)]
    return c

compiler_arm64 = make_compiler('aarch64-pc-windows-msvc')
compiler_x64 = make_compiler('x86_64-pc-windows-msvc')
link_arm64 = ['/LIBPATH:' + str(p) for p in arm64_lib_dirs]
link_x64 = ['/LIBPATH:' + str(p) for p in x64_lib_dirs]

resource_compiler = ['python3', os.environ.get('ERHAI_WOA_ROOT', '.') + '/out/mesa/rc_wrap.py']
for h in headers:
    resource_compiler += ['/I', str(h)]

cross_arm64 = output / 'cross-arm64.ini'
write(cross_arm64, f"""[binaries]
c = {compiler_arm64!r}
cpp = {compiler_arm64!r}
ar = 'llvm-lib'
strip = 'llvm-strip'
windres = {resource_compiler!r}
[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = []
cpp_args = []
c_link_args = {link_arm64!r}
cpp_link_args = {link_arm64!r}
""")

cross_x64 = output / 'cross-x64.ini'
write(cross_x64, f"""[binaries]
c = {compiler_x64!r}
cpp = {compiler_x64!r}
ar = 'llvm-lib'
strip = 'llvm-strip'
windres = {resource_compiler!r}
[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
[properties]
needs_exe_wrapper = true
[built-in options]
c_args = []
cpp_args = []
c_link_args = {link_x64!r}
cpp_link_args = {link_x64!r}
""")

# 检查 Mesa 是否需要下载 zlib / DirectX-Headers wraps
mesa_options = [
    '--buildtype=release', '--wrap-mode=default', '--force-fallback-for=zlib,DirectX-Headers',
    '-Dplatforms=windows', '-Dvulkan-drivers=freedreno', '-Dfreedreno-kmds=windows',
    '-Dgallium-drivers=zink', '-Dgallium-wgl-dll-name=a830_gl_arm64', '-Dllvm=disabled', '-Dglx=disabled', '-Degl=disabled',
    '-Dgbm=disabled', '-Dgles1=disabled', '-Dgles2=disabled', '-Dopengl=true',
    '-Dshader-cache=disabled', '-Dexpat=disabled', '-Dzlib=enabled', '-Dzstd=disabled',
    '-Dbuild-tests=false', '-Dspirv-tools=disabled', '-Dtools=[]', '-Ddefault_library=static',
    '-Dtu-build-id=' + hashlib.sha256(mesa_commit.encode() + patch.read_bytes()).hexdigest()]


def build_mesa(directory, cross_file, config, *targets):
    if all((directory / t).exists() for t in targets):
        print('Targets already built in', directory, 'skipping meson/ninja', flush=True)
        return
    setup = ['--reconfigure'] if (directory / 'build.ninja').exists() else []
    cached = directory / 'meson-private/cmd_line.txt'
    if setup and (not cached.exists() or str(cross_file) not in cached.read_text() or cross_file.stat().st_mtime > (directory / 'meson-private/coredata.dat').stat().st_mtime):
        setup = ['--wipe']
    run('meson', 'setup', *setup, directory, source, '--cross-file', cross_file, *config)
    run('ninja', '-C', directory, '-j', min(os.cpu_count() or 1, 8), *targets)


print('=== [STAGE 1/5] Building Mesa ARM64 (Turnip Vulkan + Zink OpenGL) ===', flush=True)
build_mesa(build, cross_arm64, mesa_options, 'src/freedreno/vulkan/vulkan_freedreno.dll', 'src/gallium/targets/wgl/a830_gl_arm64.dll')
package.mkdir(parents=True, exist_ok=True)
turnip = build / 'src/freedreno/vulkan/vulkan_freedreno.dll'
copy(turnip, package / turnip.name)
opengl = build / 'src/gallium/targets/wgl/a830_gl_arm64.dll'
copy(opengl, package / opengl.name)

crt = redist / 'arm64/Microsoft.VC143.CRT'
queue, seen = [turnip, opengl], set()
while queue:
    imports = subprocess.check_output(['llvm-readobj', '--coff-imports', str(queue.pop())], text=True)
    for name in re.findall(r'^  Name: (.+)$', imports, re.M):
        name = name.lower()
        if name in seen:
            continue
        seen.add(name)
        dependency = crt / name
        if dependency.is_file():
            copy(dependency, package / name)
            queue.append(dependency)
for req_crt in ['msvcp140.dll', 'vcruntime140.dll']:
    if not (package / req_crt).exists() and (crt / req_crt).is_file():
        copy(crt / req_crt, package / req_crt)

write(package / 'freedreno_icd.json', json.dumps({
    'file_format_version': '1.0.0', 'ICD': {'library_path': '.\\vulkan_freedreno.dll', 'api_version': '1.4.0'}}, indent=2) + '\n')
copy(source / 'docs/license.rst', package / 'LICENSE.Mesa')

print('=== [STAGE 2/5] Downloading & Building vkd3d-shader + a830_umd + Iris Codecs (ARM64) ===', flush=True)
shader_source = output / ('vkd3d-' + vkd3d_version)
archive = output / ('vkd3d-' + vkd3d_version + '.tar.xz')
download('https://dl.winehq.org/vkd3d/source/' + archive.name, archive, vkd3d_sha256)
if not shader_source.exists():
    with tarfile.open(archive) as archive_file:
        archive_file.extractall(output, filter='data')
if not (shader_source / '.git').exists():
    run('git', '-C', shader_source, 'init', '--quiet')
shader_patch = local / 'shader.patch'
if subprocess.run(['git', '-C', str(shader_source), 'apply', '--reverse', '--check', str(shader_patch)], capture_output=True).returncode:
    run('git', '-C', shader_source, 'apply', '--check', shader_patch)
    run('git', '-C', shader_source, 'apply', shader_patch)

umd = local / 'umd'


def build_forwarder(directory, target, definitions, native=None):
    directory.mkdir(parents=True, exist_ok=True)
    objects = []
    for arch, triple, machine in [('arm64', 'aarch64-pc-windows-msvc', 'arm64'), ('x64', 'arm64ec-pc-windows-msvc', 'x64')]:
        definition = directory / (arch + '.def')
        write(definition, definitions[arch])
        obj = directory / (arch + '.obj')
        src_name = native if arch == 'arm64' else None
        opts = ['/O2', '/std:c++17', '/W4', '/WX'] if src_name else []
        run(*make_compiler(triple), '/c', '/Zl', '/GS-', *opts, '/Fo' + str(obj), local / (src_name or 'd3d12_forward.c'))
        objects.append(obj)
        if not src_name:
            library = directory / (arch + '.lib')
            run('lld-link', '/lib', '/machine:' + machine, '/def:' + str(definition), '/out:' + str(library))
            objects.append(library)
    run('lld-link', '/dll', '/noentry', '/nodefaultlib', '/machine:arm64x',
        '/defarm64native:' + str(directory / 'arm64.def'), '/def:' + str(directory / 'x64.def'),
        *objects, *(link_arm64 + ['kernel32.lib'] if native else []), '/out:' + str(target), '/implib:' + str(directory / 'forward.lib'))


def build_umd(arch, comp, lnk):
    umd_build = output / ('umd-' + arch)
    machine = 'X64' if arch == 'x64' else 'ARM64'
    umd_build.mkdir(parents=True, exist_ok=True)
    write(umd_build / 'config.h', f"""#define PACKAGE_VERSION "{vkd3d_version}"
#define PACKAGE_STRING "vkd3d {vkd3d_version}"
#define HAVE_BUILTIN_CLZ 1
#define HAVE_BUILTIN_POPCOUNT 1
#define HAVE_BUILTIN_ADD_OVERFLOW 1
#define HAVE_ATOMIC_EXCHANGE_N 1
#define HAVE_SYNC_ADD_AND_FETCH 1
#define HAVE_SYNC_BOOL_COMPARE_AND_SWAP 1
#define HAVE_SPIRV_UNIFIED1_SPIRV_H 1
#define HAVE_SPIRV_UNIFIED1_GLSL_STD_450_H 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
""")
    write(umd_build / 'unistd.h', '#pragma once\n#include <io.h>\n#include <process.h>\n#define isatty _isatty\n#define fileno _fileno\n#define getpid _getpid\n')
    write(umd_build / 'vkd3d_version.h', '#define VKD3D_VCS_ID "' + vkd3d_version + '"\n')
    spirv = umd_build / 'spirv/unified1'
    spirv.mkdir(parents=True, exist_ok=True)
    for name in ['spirv.h', 'GLSL.std.450.h']:
        copy(source / 'src/compiler/spirv' / name, spirv / name)
    shader = shader_source / 'libs/vkd3d-shader'
    for name in ['hlsl', 'preproc']:
        if not (umd_build / (name + '.tab.c')).exists():
            run('bison', '-d', '-o', umd_build / (name + '.tab.c'), shader / (name + '.y'))
            run('flex', '-o', umd_build / (name + '.yy.c'), shader / (name + '.l'))
    includes = [umd_build, shader_source / 'include', shader_source / 'include/private', shader,
                source / 'include', local, root / 'src/qcom-gpu/wddm', umd]
    args = ['/nologo', '/O2', '/MT' if arch == 'x64' else '/MD', '/DNDEBUG', '/D_CRT_SECURE_NO_WARNINGS', '/D_USE_MATH_DEFINES',
            '/DLIBVKD3D_SHADER_SOURCE', '/DVKD3D_NO_TRACE_MESSAGES', '/DVKD3D_NO_DEBUG_MESSAGES', '/DVKD3D_NO_ERROR_MESSAGES', '/DUSE_GCC_ATOMIC_BUILTINS', '/w']
    args += ['/I' + str(path) for path in includes]
    files = list(shader.glob('*.c'))
    files += [umd_build / (name + suffix) for name in ['hlsl', 'preproc'] for suffix in ['.tab.c', '.yy.c']]
    files += [shader_source / 'libs/vkd3d-common' / (name + '.c') for name in ['debug', 'memory', 'error', 'utf8']]

    def compile_file(path):
        obj = umd_build / (path.stem + '.obj')
        cpp = path.suffix == '.cpp'
        if cpp or not obj.exists():
            flags = ['/clang:-ferror-limit=8', '/std:c++20', '/EHa'] if cpp else ['/std:c11']
            opts = [arg for arg in args if arg != '/w'] + ['/W4', '/WX', '/clang:-Wno-unused-parameter', '/clang:-Wno-missing-field-initializers'] if cpp else args
            result = subprocess.run(comp + opts + flags + ['/c', str(path), '/Fo' + str(obj)], capture_output=True, text=True)
            if result.returncode:
                print(result.stdout + result.stderr, flush=True)
                raise RuntimeError(str(path))
        return obj

    with ThreadPoolExecutor(max_workers=6) as pool:
        objects = list(pool.map(compile_file, files))
        objects += list(pool.map(compile_file, [
            umd / (name + '.cpp') for name in ['core', 'd3d11', 'driver', 'interop', 'pipeline', 'query', 'resource', 'shader', 'state', 'video']]))
    definition = umd_build / 'a830_umd.def'
    write(definition, 'LIBRARY a830_umd\nEXPORTS\nOpenAdapter10\nOpenAdapter10_2\n')
    run('lld-link', '/DLL', '/MACHINE:' + machine, '/OUT:' + str(umd_build / ('a830_umd_' + arch + '.dll')),
        '/DEF:' + str(definition), *lnk,
        *objects, 'kernel32.lib', 'user32.lib', 'gdi32.lib', 'advapi32.lib', 'oldnames.lib', 'uuid.lib')
    copy(umd_build / ('a830_umd_' + arch + '.dll'), package / ('a830_umd_' + arch + '.dll'))


def build_codec(name, arch, comp, lnk):
    directory = output / (name + '-' + arch)
    directory.mkdir(parents=True, exist_ok=True)
    obj = directory / (name + '.obj')
    run(*comp, '/nologo', '/O2', '/MT' if arch == 'x64' else '/MD', '/EHsc', '/std:c++17', '/W4', '/WX',
        '/DNDEBUG', '/DUNICODE', '/D_UNICODE', '/c', local / (name + '.cpp'), '/Fo' + str(obj))
    definition = directory / (name + '.def')
    write(definition, 'EXPORTS\nDllGetClassObject\nDllCanUnloadNow\n')
    dll = package / ('a830_' + name + '_' + arch + '.dll')
    run('lld-link', '/DLL', '/MACHINE:' + ('X64' if arch == 'x64' else 'ARM64'), '/OUT:' + str(dll),
        '/DEF:' + str(definition), *lnk, obj, 'kernel32.lib', 'gdi32.lib', 'advapi32.lib', 'ole32.lib',
        'oleaut32.lib', 'mfuuid.lib', 'mfplat.lib', 'mf.lib', 'uuid.lib', 'dxgi.lib')


if not (package / 'a830_umd_arm64.dll').exists():
    build_umd('arm64', compiler_arm64, link_arm64)
if not (package / 'a830_encoder_arm64.dll').exists():
    build_codec('encoder', 'arm64', compiler_arm64, link_arm64)
if not (package / 'a830_decoder_arm64.dll').exists():
    build_codec('decoder', 'arm64', compiler_arm64, link_arm64)
copy(shader_source / 'COPYING', package / 'COPYING.vkd3d')

print('=== [STAGE 3/5] Building Mesa x64 + a830_umd x64 + Iris Codecs x64 ===', flush=True)
options_x64 = [option.replace('a830_gl_arm64', 'a830_gl_x64') for option in mesa_options] + ['-Db_vscrt=mt']
build_x64 = output / 'x64'
build_mesa(build_x64, cross_x64, options_x64, 'src/freedreno/vulkan/vulkan_freedreno.dll', 'src/gallium/targets/wgl/a830_gl_x64.dll')
if not (package / 'a830_umd_x64.dll').exists():
    build_umd('x64', compiler_x64, link_x64)
for codec in ['encoder', 'decoder']:
    if not (package / ('a830_' + codec + '_x64.dll')).exists():
        build_codec(codec, 'x64', compiler_x64, link_x64)

print('=== [STAGE 4/5] Building ARM64X Forwarders ===', flush=True)
build_forwarder(output / 'umd-forwarder', package / 'a830_umd.dll', {
    arch: 'EXPORTS\n' + ''.join(name + '=a830_umd_' + arch + '.' + name + '\n'
        for name in ['OpenAdapter10', 'OpenAdapter10_2']) for arch in ['arm64', 'x64']})
build_forwarder(output / 'encoder-forwarder', package / 'a830_encoder.dll', {
    arch: 'EXPORTS\n' + ''.join(name + ('=a830_encoder_x64.' + name if arch == 'x64' else '') + '\n'
        for name in ['DllGetClassObject', 'DllCanUnloadNow']) for arch in ['arm64', 'x64']}, 'encoder-forward.cpp')
build_forwarder(output / 'decoder-forwarder', package / 'a830_decoder.dll', {
    arch: 'EXPORTS\n' + ''.join(name + ('=a830_decoder_x64.' + name if arch == 'x64' else '') + '\n'
        for name in ['DllGetClassObject', 'DllCanUnloadNow']) for arch in ['arm64', 'x64']}, 'decoder-forward.cpp')
copy(build_x64 / 'src/gallium/targets/wgl/a830_gl_x64.dll', package / 'a830_gl_x64.dll')
build_forwarder(output / 'gl-forwarder', package / 'a830_gl.dll', {
    arch: 'EXPORTS\n' + ''.join(name + '=a830_gl_' + arch + '.' + name + '\n'
        for name in re.findall(r'^  Name: (.+)$', subprocess.check_output([
            'llvm-readobj', '--coff-exports', str(package / ('a830_gl_' + arch + '.dll'))], text=True), re.M))
    for arch in ['arm64', 'x64']})
copy(build_x64 / 'src/freedreno/vulkan/vulkan_freedreno.dll', package / 'vulkan_freedreno_x64.dll')
write(package / 'freedreno_icd_x64.json', (package / 'freedreno_icd.json').read_text().replace('vulkan_freedreno.dll', 'vulkan_freedreno_x64.dll'))

print('=== [STAGE 5/5] Building vkd3d-proton 3.1 + DXVK 2.7.1 (D3D12) ===', flush=True)


def patched_source(name, repository, tag, revision, patch_name):
    directory = output / name
    if not directory.exists():
        run('git', 'clone', '--depth', '1', '--branch', tag, '--recurse-submodules', '--shallow-submodules', repository, directory)
    if subprocess.check_output(['git', '-C', str(directory), 'rev-parse', 'HEAD'], text=True).strip() != revision:
        raise ValueError('Unexpected ' + name + ' revision')
    p = local / patch_name
    if subprocess.run(['git', '-C', str(directory), 'apply', '--ignore-whitespace', '--reverse', '--check', str(p)], capture_output=True).returncode:
        run('git', '-C', directory, 'apply', '--ignore-whitespace', '--check', p)
        run('git', '-C', directory, 'apply', '--ignore-whitespace', p)
    return directory


d3d12_source = patched_source('vkd3d-proton-3.1', 'https://github.com/HansKristian-Work/vkd3d-proton.git',
    'v3.1', '4522cc1a8b1347f1ab1b0f7b14a23ed9444d95d1', 'vkd3d.patch')
copy(local / 'd3d12_dxgi.h', d3d12_source / 'libs/d3d12/d3d12_dxgi.h')
dxgi_source = patched_source('dxvk-2.7.1', 'https://github.com/doitsujin/dxvk.git',
    'v2.7.1', 'c3dd74be6baec53786d4e064a572185b70347a17', 'dxgi.patch')
copy(local / 'qcom_vulkan.h', d3d12_source / 'libs/d3d12core/qcom_vulkan.h')
copy(local / 'qcom_vulkan.h', dxgi_source / 'src/vulkan/qcom_vulkan.h')
for name in ['a830_composition.h', 'dxgi_composition.h']:
    copy(local / name, dxgi_source / 'src/dxgi' / name)

d3d12_cross = output / 'd3d12.ini'
write(d3d12_cross, """[binaries]
widl = ['x86_64-w64-mingw32-widl', '-I/usr/share/mingw-w64/include']
[built-in options]
c_args = ['/DNOMINMAX', '/DVKD3D_NO_DEBUG_MESSAGES', '/clang:-Wno-incompatible-pointer-types']
cpp_args = ['/EHsc', '/DVKD3D_NO_DEBUG_MESSAGES']
""")

destination.mkdir(parents=True, exist_ok=True)
for arch, config in [('arm64', cross_arm64), ('x64', cross_x64)]:
    directory = output / ('vkd3d-proton-' + arch)
    setup = ['--reconfigure'] if (directory / 'build.ninja').exists() else []
    run('meson', 'setup', *setup, directory, d3d12_source, '--cross-file', config, '--cross-file', d3d12_cross,
        '--buildtype', 'release', '-Db_ndebug=true', '-Db_vscrt=mt', '-Denable_trace=false')
    run('ninja', '-C', directory, '-j', min(os.cpu_count() or 1, 8))
    for name in ['d3d12', 'd3d12core']:
        copy(directory / 'libs' / name / (name + '.dll'), destination / ('qcom_' + name + '_' + arch + '.dll'))
    dxgi_cross = output / ('dxgi-' + arch + '.ini')
    write(dxgi_cross, config.read_text().replace('windres =', 'rc ='))
    directory = output / ('dxvk-' + arch)
    setup = ['--reconfigure'] if (directory / 'build.ninja').exists() else []
    run('meson', 'setup', *setup, directory, dxgi_source, '--cross-file', dxgi_cross,
        "-Dcpp_args=['/EHsc', '/DDXVK_NO_LOG', '/clang:-Wno-pragma-pack']",
        '--buildtype', 'release', '-Db_ndebug=true', '-Db_vscrt=mt', '-Denable_d3d8=false', '-Denable_d3d9=false',
        '-Denable_d3d10=false', '-Denable_d3d11=false')
    run('ninja', '-C', directory, '-j', min(os.cpu_count() or 1, 8), 'src/dxgi/dxgi.dll')
    copy(directory / 'src/dxgi/dxgi.dll', destination / ('qcom_dxgi_' + arch + '.dll'))

forwarder = output / 'd3d12-forwarder'
forwarder.mkdir(parents=True, exist_ok=True)
exports = {
    'arm64': [None, 'SetAppCompatStringPointer', 'D3D12CreateDevice', 'D3D12GetDebugInterface',
        'D3D12CoreCreateLayeredDevice', 'D3D12CoreGetLayeredDeviceSize', 'D3D12CoreRegisterLayers',
        'D3D12CreateRootSignatureDeserializer', 'D3D12CreateVersionedRootSignatureDeserializer',
        'D3D12DeviceRemovedExtendedData', 'D3D12EnableExperimentalFeatures', 'D3D12GetInterface',
        'D3D12PIXEventsReplaceBlock', 'D3D12PIXGetThreadInfo', 'D3D12PIXNotifyWakeFromFenceSignal',
        'D3D12PIXReportCounter', 'D3D12SerializeRootSignature', 'D3D12SerializeVersionedRootSignature', 'GetBehaviorValue'],
    'x64': [None, 'D3D12CoreCreateLayeredDevice', 'D3D12CreateDevice', 'D3D12GetDebugInterface',
        'D3D12CoreGetLayeredDeviceSize', 'D3D12CoreRegisterLayers', 'D3D12CreateRootSignatureDeserializer',
        'D3D12CreateVersionedRootSignatureDeserializer', 'D3D12EnableExperimentalFeatures', 'D3D12GetInterface',
        'D3D12PIXEventsReplaceBlock', 'D3D12PIXGetThreadInfo', 'D3D12PIXNotifyWakeFromFenceSignal',
        'D3D12PIXReportCounter', 'D3D12SerializeRootSignature', 'D3D12SerializeVersionedRootSignature',
        'GetBehaviorValue', 'SetAppCompatStringPointer', 'D3D12DeviceRemovedExtendedData']}
translated = set(exports['x64'][2:4] + exports['x64'][6:10] + exports['x64'][14:16])
definitions = {}
for arch in ['arm64', 'x64']:
    entries = []
    for ordinal, name in enumerate(exports[arch], 99):
        module = 'qcom_d3d12_' + arch if name in translated else 'qcom_d3d12_system'
        entries.append('    ' + (name or 'Ordinal99') + '=' + module + '.' + (name or '#99') +
            ' @' + str(ordinal) + ('' if name else ' NONAME'))
    definitions[arch] = 'EXPORTS\n' + '\n'.join(entries) + '\n'
build_forwarder(forwarder, destination / 'd3d12.dll', definitions)
print('=== ALL GPU USERMODE STACK BUILT SUCCESSFULLY ===', flush=True)
