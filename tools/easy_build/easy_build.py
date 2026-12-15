#!/usr/bin/env python3
"""The one-click build behind BUILD.bat: checks the PC and the game folder, then builds the Switch files into SD/.

    BUILD.bat                 the whole build (run it again after an update: finished steps are skipped)
    BUILD.bat /check          the checks only, nothing is built or changed
    BUILD.bat /anyxex         go on with a default.xex other than the tested one
    BUILD.bat /nopause        do not wait for a key at the end

Tools are found by themselves; an unusual install is named with an environment variable: DEVKITPRO, VULKAN_SDK,
LLVM_DIR, MSYS2_ROOT.

The commands are those of tools/build_host.bat + cfg_host.bat, tools/codegen.ps1, shaders/tools/build_ue3_scan.ps1,
tools/switch_shaders.ps1, tools/deko3d_build_tools.sh and tools/build_switch.bat, which name the build PC's own folders.
"""
import ctypes
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.path.join(ROOT, 'out', 'easy_build')
STATE = os.path.join(WORK, 'state.json')
LOG = os.path.join(ROOT, 'build_log.txt')
GAME = os.path.join(ROOT, 'game')
APP = os.path.join(ROOT, 'app')
GEN = os.path.join(APP, 'generated')
NX = os.path.join(APP, 'out', 'switch-lto')
SD = os.path.join(ROOT, 'SD')
SD_APP = os.path.join(SD, 'switch', 'remember-me-nx')
REXGLUE = os.path.join(ROOT, 'sdk', 'out', 'win-amd64', 'rexglue.exe')
RECOMP_SRC = os.path.join(ROOT, 'app', 'thirdparty', 'reblue-XenosRecomp')
DXC_DIR = os.path.join(RECOMP_SRC, 'thirdparty', 'dxc-bin')
TOOLS_OUT = os.path.join(ROOT, 'out', 'deko3d_tools')
SHADERS = os.path.join(ROOT, 'out', 'deko3d_shaders')
DUMP = os.path.join(ROOT, 'out', 'renut_shader_dump')
RECIPE = os.path.join(ROOT, 'shaders', 'pipeline_list.bin')
SD_UPDATE = os.path.join(ROOT, 'SD_UPDATE')

XEX_SHA256 = 'f4052004789a360d77959801870efef84e26230e0a8fc9a9af6b08d3c0e186c0'
GAME_FILES, GAME_BYTES, SHADER_COUNT = 2516, 6560080412, 21593
NOT_GAME = ('$SystemUpdate', 'PUT YOUR GAME HERE.txt')

CORES = os.cpu_count() or 4


class BuildError(Exception):
    pass


def fwd(p):
    return p.replace('\\', '/')


def say(text=''):
    print(text, flush=True)
    log(text)


def log(text):
    with open(LOG, 'a', encoding='utf-8', errors='replace') as f:
        f.write(text + '\n')


def duration(s):
    s = int(s)
    if s < 60:
        return f'{s} s'
    if s < 3600:
        return f'{s // 60} min {s % 60} s'
    return f'{s // 3600} h {s % 3600 // 60} min'


# ---------------------------------------------------------------- finding the tools

def first_file(*paths):
    return next((p for p in paths if p and os.path.isfile(p)), None)


def which(name, path):
    return shutil.which(name, path=path)


def vs_environment():
    """The Visual Studio Build Tools' folder and the environment its vcvars64.bat sets."""
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                           'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.isfile(vswhere):
        return None, None
    r = subprocess.run([vswhere, '-latest', '-products', '*', '-requires',
                        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'],
                       capture_output=True, text=True)
    vs = r.stdout.strip().split('\n')[0].strip()
    if not vs:
        return None, None
    vcvars = os.path.join(vs, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
    r = subprocess.run(f'"{vcvars}" >nul && set', shell=True, capture_output=True, text=True, errors='replace')
    env = {}
    for line in r.stdout.splitlines():
        k, sep, v = line.partition('=')
        if sep and k:
            env[k.upper()] = v
    if r.returncode != 0 or 'INCLUDE' not in env:
        return vs, None
    return vs, env


def find_tools():
    """Returns (tools, problems). Every problem is a plain sentence with what to install."""
    t, bad = {}, []

    if sys.version_info < (3, 10) or sys.maxsize < 2 ** 32:
        bad.append('Python 3.10 or newer (64-bit) is needed. Get it from https://www.python.org/downloads/ '
                   'and tick "Add python.exe to PATH".')
    try:
        import numpy  # noqa: F401  (tools/early_alpha.py: without it the shaders are slower, silently)
    except ImportError:
        bad.append('The Python package "numpy" is missing. Open a command prompt and run:\n'
                   f'       "{sys.executable}" -m pip install numpy')

    vs, env = vs_environment()
    if not env:
        bad.append('Visual Studio 2022 Build Tools are missing. Get them from\n'
                   '       https://visualstudio.microsoft.com/visual-cpp-build-tools/\n'
                   '       and tick "Desktop development with C++" (it brings the Windows SDK, CMake and Ninja).')
        env = {k.upper(): v for k, v in os.environ.items()}
    t['env'] = env
    path = env.get('PATH', '')

    vs_cmake = os.path.join(vs or '?', 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake')
    for name, rel in (('cmake', os.path.join('CMake', 'bin', 'cmake.exe')), ('ninja', os.path.join('Ninja', 'ninja.exe'))):
        exe = which(name, os.environ.get('PATH', '')) or first_file(os.path.join(vs_cmake, rel)) or which(name, path)
        # devkitPro's MSYS2 cmake and ninja mangle Windows paths
        if exe and 'msys' in exe.lower():
            exe = first_file(os.path.join(vs_cmake, rel))
        if not exe:
            bad.append(f'{name} is missing. In the Visual Studio Installer, add "C++ CMake tools for Windows", '
                       'or get CMake from https://cmake.org/download/ and Ninja from https://ninja-build.org/')
        t[name] = exe

    clang = first_file(os.path.join(os.environ.get('LLVM_DIR', '?'), 'bin', 'clang.exe'),
                       os.path.join(os.environ.get('ProgramFiles', r'C:\Program Files'), 'LLVM', 'bin', 'clang.exe'),
                       which('clang', os.environ.get('PATH', '')),
                       os.path.join(vs or '?', 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang.exe'))
    version = 0
    if clang:
        out = subprocess.run([clang, '--version'], capture_output=True, text=True).stdout
        m = re.search(r'clang version (\d+)', out)
        version = int(m.group(1)) if m else 0
    need = ('clang++.exe', 'lld-link.exe', 'llvm-ar.exe', 'llvm-rc.exe')
    if not clang or version < 19 or any(not os.path.isfile(os.path.join(os.path.dirname(clang), n)) for n in need):
        bad.append('LLVM (Clang) 19 or newer is missing' + (f' (found version {version})' if clang else '') +
                   '. Get the Windows installer (LLVM-...-win64.exe) from\n'
                   '       https://github.com/llvm/llvm-project/releases/latest')
    t['llvm'] = os.path.dirname(clang) if clang else None

    dk = os.environ.get('DEVKITPRO', '')
    dk = next((d for d in (dk, r'C:\devkitPro') if d and not d.startswith('/')
               and os.path.isdir(os.path.join(d, 'devkitA64'))), None)
    needed = ('devkitA64/bin/aarch64-none-elf-g++.exe', 'libnx/switch.specs', 'libnx/include/deko3d.h',
              'libnx/lib/libdeko3d.a', 'tools/bin/elf2nro.exe', 'tools/bin/nacptool.exe')
    missing = [n for n in needed if not dk or not os.path.isfile(os.path.join(dk, n))]
    if missing:
        bad.append('devkitPro with the Switch tools is missing. Get the installer from\n'
                   '       https://github.com/devkitPro/installer/releases and tick "Switch Development".\n'
                   '       (Already installed? In its MSYS2 window run: pacman -S switch-dev deko3d)')
    t['devkitpro'] = fwd(dk) if dk else None

    vk = next((d for d in [os.environ.get('VULKAN_SDK', '')] + sorted(glob.glob(r'C:\VulkanSDK\*'), reverse=True)
               if d and all(os.path.isfile(os.path.join(d, *p)) for p in
                            (('Bin', 'dxc.exe'), ('Bin', 'dxcompiler.dll'), ('Bin', 'spirv-cross.exe'),
                             ('Lib', 'dxcompiler.lib')))), None)
    if not vk:
        bad.append('The Vulkan SDK is missing (only its shader tools are used). Get it from\n'
                   '       https://vulkan.lunarg.com/sdk/home#windows')
    t['vulkan'] = vk

    msys_roots = [os.environ.get('MSYS2_ROOT', ''), r'C:\msys64', os.path.join(dk or r'C:\devkitPro', 'msys2')]
    t['mingw'] = next((os.path.join(d, 'clang64', 'bin') for d in msys_roots
                       if d and os.path.isfile(os.path.join(d, 'clang64', 'bin', 'clang++.exe'))), None)
    if not t['mingw']:
        bad.append('MSYS2 with its Clang compiler is missing (it builds the console\'s shader compiler). Get MSYS2 from\n'
                   '       https://www.msys2.org/ , then in its window run:\n'
                   '       pacman -S --needed mingw-w64-clang-x86_64-clang')
    t['zstd'] = next((os.path.join(d, 'usr', 'bin', 'zstd.exe') for d in msys_roots
                      if d and os.path.isfile(os.path.join(d, 'usr', 'bin', 'zstd.exe'))), None)
    if not t['zstd']:
        bad.append('zstd is missing. In the MSYS2 window run: pacman -S --needed zstd')
    return t, bad


class MemoryStatus(ctypes.Structure):
    _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [
        (n, ctypes.c_ulonglong) for n in ('total', 'avail', 'page', 'availpage', 'virt', 'availvirt', 'ext')]


def machine_warnings():
    out = []
    ms = MemoryStatus()
    ms.length = ctypes.sizeof(ms)
    if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(ms)) and ms.total < 15 * 2 ** 30:
        out.append(f'This PC has {ms.total / 2 ** 30:.0f} GB of memory; 16 GB or more is advised. The build may fail '
                   'or take very long.')
    free = shutil.disk_usage(ROOT).free / 2 ** 30
    if free < 40 and not os.path.isfile(os.path.join(NX, 'renut.nro')):
        out.append(f'{free:.0f} GB free on this drive; a first build needs about 40 GB.')
    return out


# ---------------------------------------------------------------- the game folder

def game_files():
    """(relative path, size, mtime) of every file of the player's copy."""
    for d, dirs, files in os.walk(GAME):
        dirs[:] = [x for x in dirs if x not in NOT_GAME]
        for f in files:
            if f in NOT_GAME or f.lower().endswith('.iso'):
                continue
            p = os.path.join(d, f)
            st = os.stat(p)
            yield os.path.relpath(p, GAME), st.st_size, st.st_mtime_ns


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def check_game(any_xex):
    bad, warn = [], []
    xex = os.path.join(GAME, 'default.xex')
    if not os.path.isfile(xex):
        nested = glob.glob(os.path.join(glob.escape(GAME), '*', 'default.xex'))
        if nested:
            bad.append(f'The game files are one folder too deep: move everything inside\n'
                       f'       "{os.path.dirname(nested[0])}" up into "{GAME}".')
        else:
            bad.append(f'No default.xex in "{GAME}". Put your extracted Xbox 360 copy there '
                       '(see "PUT YOUR GAME HERE.txt").')
        return bad, warn
    cooked = os.path.join('ExampleGame', 'CookedXbox360Final')
    for rel in (cooked, os.path.join('ExampleGame', 'Movies'), os.path.join('ExampleGame', 'WwiseAudio'),
                os.path.join(cooked, 'GlobalShaderCache-Xbox360.bin')):
        if not os.path.exists(os.path.join(GAME, rel)):
            bad.append(f'"game\\{rel}" is missing: the game was not extracted completely.')
    if sha256(xex) != XEX_SHA256:
        text = ('game\\default.xex is not the version this port was made for (another region or an updated copy?). '
                'The port only works with that exact file.')
        if any_xex:
            warn.append(text + ' Going on because of /anyxex.')
        else:
            bad.append(text + '\n       To try anyway: BUILD.bat /anyxex')
    n = size = 0
    for _, s, _ in game_files():
        n, size = n + 1, size + s
    if n < GAME_FILES or size < GAME_BYTES:
        warn.append(f'The game folder has {n} files ({size / 1e9:.2f} GB); a complete copy has {GAME_FILES} '
                    f'({GAME_BYTES / 1e9:.2f} GB). Some files may be missing.')
    return bad, warn


def extract_iso_if_there():
    if os.path.isfile(os.path.join(GAME, 'default.xex')):
        return
    isos = glob.glob(os.path.join(glob.escape(GAME), '*.iso'))
    if len(isos) != 1:
        return
    say(f'Extracting {os.path.basename(isos[0])} into the game folder (a few minutes)...')
    run([sys.executable, os.path.join(ROOT, 'tools', 'extract_iso.py'), isos[0], '-o', GAME], os.environ.copy())


# ---------------------------------------------------------------- steps

def run(cmd, env, cwd=ROOT, crash_ok=False):
    """One command, its output in build_log.txt only. crash_ok: a Windows crash code (0xC0......) is returned, not raised."""
    log('\n> ' + subprocess.list2cmdline(cmd))
    start = shown = time.time()
    with open(LOG, 'a', encoding='utf-8', errors='replace') as f:
        p = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        while True:
            try:
                code = p.wait(timeout=10)
                break
            except subprocess.TimeoutExpired:
                if time.time() - shown >= 120:
                    shown = time.time()
                    print(f'      ...still working ({duration(shown - start)})', flush=True)
    if code != 0:
        if crash_ok and (code & 0xFFFFFFFF) >= 0xC0000000:
            return code
        raise BuildError(f'a command ended with error {code}: {os.path.basename(cmd[0])}')
    return 0


def fingerprint(files=(), trees=(), text=''):
    """A hash of files' contents, folders' file names, sizes and times, and a string."""
    h = hashlib.sha256(text.encode())
    for p in sorted(files):
        h.update(os.path.relpath(p, ROOT).encode())
        if os.path.isfile(p):
            h.update(sha256(p).encode())
    for tree in trees:
        for d, dirs, names in os.walk(tree):
            dirs.sort()
            if '__pycache__' in dirs:
                dirs.remove('__pycache__')
            for n in sorted(names):
                p = os.path.join(d, n)
                st = os.stat(p)
                h.update(f'{os.path.relpath(p, ROOT)}:{st.st_size}:{st.st_mtime_ns}'.encode())
    return h.hexdigest()


def load_state():
    try:
        with open(STATE, encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def step(title, key, inputs, outputs, action, estimate=''):
    """Runs action() unless its inputs are those of its last success and its outputs are there. True: it ran."""
    state = load_state()
    if inputs is not None and state.get(key) == inputs() and all(os.path.exists(o) for o in outputs):
        say(f'[ok]  {title}: nothing changed, skipped')
        return False
    say(f'[..]  {title}' + (f'  ({estimate})' if estimate else ''))
    state.pop(key, None)
    os.makedirs(WORK, exist_ok=True)
    with open(STATE, 'w', encoding='utf-8') as f:
        json.dump(state, f)
    start = time.time()
    try:
        action()
        gone = [o for o in outputs if not os.path.exists(o)]
        if gone:
            raise BuildError(f'it did not make {os.path.relpath(gone[0], ROOT)}')
    except BuildError as e:
        raise BuildError(f'Step "{title}" failed: {e}')
    except OSError as e:
        raise BuildError(f'Step "{title}" failed: {e}')
    if inputs is not None:
        state[key] = inputs()  # after the step: post_codegen rewrites one of its own inputs
        with open(STATE, 'w', encoding='utf-8') as f:
            json.dump(state, f)
    say(f'[ok]  {title}: done in {duration(time.time() - start)}')
    return True


def post_codegen_tools():
    """tools/post_codegen.py, the tools it names and the local modules those import."""
    tools = os.path.join(ROOT, 'tools')
    seen, todo = set(), [os.path.join(tools, 'post_codegen.py')]
    while todo:
        p = todo.pop()
        if p in seen or not os.path.isfile(p):
            continue
        seen.add(p)
        with open(p, encoding='utf-8', errors='replace') as f:
            text = f.read()
        names = re.findall(r'\b([a-z0-9_]+)\.py\b', text)
        for line in re.findall(r'^\s*(?:from|import)\s+([a-z0-9_, ]+)', text, re.M):
            names += [x.strip().split(' ')[0] for x in line.split(',')]
        todo += [os.path.join(tools, n + '.py') for n in names]
    return seen


def build(tools):
    py = sys.executable
    env = dict(tools['env'])
    llvm, dk = tools['llvm'], tools['devkitpro']
    env['PATH'] = ';'.join([llvm, os.path.dirname(tools['cmake']), os.path.dirname(tools['ninja']),
                            os.path.dirname(py), env.get('PATH', ''), os.path.join(tools['vulkan'], 'Bin')])
    env['VULKAN_SDK'] = tools['vulkan']  # tools/pc_env.bat has its Bin on PATH for the host builds too
    env['DEVKITPRO'] = dk
    env['PYTHONUTF8'] = '1'
    for k in ('BANJO_HLSL_DUMP_ONLY', 'BANJO_HLSL_OVERRIDE', 'BANJO_DEKO3D_SPIRV_DIR', 'BANJO_CENTROID',
              'UAM_BANJO_FLAGS', 'BANJO_SHADER_CACHE_LIST'):
        env.pop(k, None)
    cmake, ninja = tools['cmake'], fwd(tools['ninja'])
    clang, clangxx = fwd(os.path.join(llvm, 'clang.exe')), fwd(os.path.join(llvm, 'clang++.exe'))
    host = [f'-DCMAKE_MAKE_PROGRAM={ninja}', '-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_C_COMPILER={clang}',
            f'-DCMAKE_CXX_COMPILER={clangxx}', '-DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc',
            '-DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc', '-DCMAKE_LINKER_TYPE=LLD',
            '-DCMAKE_RC_COMPILER=' + fwd(os.path.join(llvm, 'llvm-rc.exe')),
            '-DCMAKE_AR=' + fwd(os.path.join(llvm, 'llvm-ar.exe')), '-DCMAKE_C_FLAGS=-march=x86-64-v2',
            '-DCMAKE_CXX_FLAGS=-march=x86-64-v2', f'-DPYTHON_EXECUTABLE={fwd(py)}', f'-DPython3_EXECUTABLE={fwd(py)}']
    xex = os.path.join(APP, 'assets', 'default.xex')
    os.makedirs(os.path.join(ROOT, 'out'), exist_ok=True)

    # 1. the code generator (tools/build_host.bat)
    def host_tool():
        out = os.path.join(ROOT, 'out', 'host')
        if not os.path.isfile(os.path.join(out, 'build.ninja')):
            run([cmake, '-S', os.path.join(ROOT, 'sdk'), '-B', out, '-G', 'Ninja', *host,
                 '-DREXGLUE_ENABLE_TRACY=OFF'], env)
        run([cmake, '--build', out, '--target', 'rexglue', '-j', str(CORES)], env)
    step('Code generator tool', 'host', lambda: fingerprint(trees=[os.path.join(ROOT, 'sdk', 'src'),
                                                                  os.path.join(ROOT, 'sdk', 'include')]),
         [REXGLUE], host_tool, 'first time: several minutes')

    # 2. default.xex
    def copy_xex():
        os.makedirs(os.path.dirname(xex), exist_ok=True)
        shutil.copyfile(os.path.join(GAME, 'default.xex'), xex)
    if not os.path.isfile(xex) or sha256(xex) != sha256(os.path.join(GAME, 'default.xex')):
        step('Copy default.xex', 'xex', None, [xex], copy_xex)

    # 3. the game's code to C++, then the optimisation passes: one unit (the passes cannot run twice on a tree)
    marks = [os.path.join(GEN, 'renut_recomp.0.cpp'), os.path.join(GEN, 'renut_pch.h'),
             os.path.join(ROOT, 'out', 'renut_image.bin')]

    def generate():
        os.makedirs(GEN, exist_ok=True)  # a fresh clone has no app\generated (git keeps no empty folder)
        for n in os.listdir(GEN):
            if n != 'rexglue.cmake':
                p = os.path.join(GEN, n)
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
             os.path.join(ROOT, 'tools', 'codegen.ps1')], env)
        say('      translating done, optimising the code (the long part)')
        run([py, os.path.join(ROOT, 'tools', 'post_codegen.py')], env)
        run(['cmd', '/c', os.path.join(ROOT, 'tools', 'check_post_codegen.bat')], env)

    def generate_inputs():
        files = [xex, REXGLUE, os.path.join(APP, 'renut_manifest.toml'), os.path.join(APP, 'renut_config.toml'),
                 os.path.join(APP, 'overrides.toml'), os.path.join(APP, 'indirect_promotions.txt'),
                 os.path.join(ROOT, 'tools', 'codegen.ps1')]
        files += glob.glob(os.path.join(glob.escape(APP), 'config', '*'))
        return fingerprint(files=files + list(post_codegen_tools()))
    step('Translate and optimise the game code', 'generate', generate_inputs, marks, generate,
         'about 25 min on a 36-thread PC, longer on smaller ones')

    # 4. the PC shader tools (tools/deko3d_build_tools.sh)
    spirv_cross = os.path.join(TOOLS_OUT, 'spirv-cross-build', 'spirv-cross.exe')
    uam_dir = os.path.join(TOOLS_OUT, 'uam-build')
    uam = os.path.join(uam_dir, 'uam.exe')
    dxc = os.path.join(DXC_DIR, 'bin', 'x64', 'dxc.exe')

    def shader_tools():
        vk = tools['vulkan']
        for src, dst in ((('Bin', 'dxc.exe'), dxc),
                         (('Bin', 'dxcompiler.dll'), os.path.join(DXC_DIR, 'bin', 'x64', 'dxcompiler.dll')),
                         (('Lib', 'dxcompiler.lib'), os.path.join(DXC_DIR, 'lib', 'x64', 'dxcompiler.lib')),
                         (('Bin', 'spirv-cross.exe'), spirv_cross)):
            if not os.path.isfile(dst):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(os.path.join(vk, *src), dst)
        mingw = tools['mingw']
        uenv = dict(env, PATH=mingw + ';' + env['PATH'])
        run([cmake, '-S', os.path.join(APP, 'thirdparty', 'uam'), '-B', uam_dir, '-G', 'Ninja',
             f'-DCMAKE_MAKE_PROGRAM={ninja}', '-DCMAKE_BUILD_TYPE=Release',
             '-DCMAKE_C_COMPILER=' + fwd(os.path.join(mingw, 'clang.exe')),
             '-DCMAKE_CXX_COMPILER=' + fwd(os.path.join(mingw, 'clang++.exe')), '-DCMAKE_EXE_LINKER_FLAGS=-static'],
            uenv)
        run([cmake, '--build', uam_dir, '--target', 'uam_tool', '-j', str(CORES)], uenv)
    step('Shader tools', 'shader_tools', lambda: fingerprint(trees=[os.path.join(APP, 'thirdparty', 'uam')]),
         [spirv_cross, uam, dxc], shader_tools, 'first time: a few minutes')

    # 5. the Xbox 360 shader translator (the PC build's xenos_recomp ExternalProject)
    recomp_dir = os.path.join(WORK, 'xenos_recomp')
    recomp = os.path.join(recomp_dir, 'XenosRecomp', 'XenosRecomp.exe')

    def translator():
        run([cmake, '-S', RECOMP_SRC, '-B', recomp_dir, '-G', 'Ninja', *host, '-DXENOS_RECOMP_RENUT=ON',
             '-DXENOS_RECOMP_DXIL=OFF'], env)
        run([cmake, '--build', recomp_dir, '--target', 'XenosRecomp', '-j', str(CORES)], env)
    step('Shader translator', 'translator',
         lambda: fingerprint(trees=[os.path.join(RECOMP_SRC, 'XenosRecomp')]), [recomp], translator,
         'first time: a few minutes')

    # 5b. glslangValidator for the PC (app/CMakeLists.txt BANJO_GLSLANG_VALIDATOR: out/glslang/StandAlone); the Switch build
    # compiles its EDRAM transfer shaders with it. Same flags as tools/build_glslang.bat.
    glsl_dir = os.path.join(ROOT, 'out', 'glslang')
    glslang = os.path.join(glsl_dir, 'StandAlone', 'glslangValidator.exe')

    def glslang_build():
        run([cmake, '-S', os.path.join(ROOT, 'sdk', 'thirdparty', 'glslang'), '-B', glsl_dir, '-G', 'Ninja', *host,
             '-DCMAKE_BUILD_TYPE=Release', '-DENABLE_OPT=OFF', '-DGLSLANG_TESTS=OFF', '-DENABLE_GLSLANG_BINARIES=ON',
             '-DENABLE_HLSL=OFF', '-DGLSLANG_ENABLE_INSTALL=OFF', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'], env)
        run([cmake, '--build', glsl_dir, '--target', 'glslangValidator', '-j', str(CORES)], env)
    step('GLSL compiler', 'glslang', lambda: fingerprint(trees=[os.path.join(ROOT, 'sdk', 'thirdparty', 'glslang')]),
         [glslang], glslang_build, 'first time: a few minutes')

    # 6. the game's shaders out of the player's files
    def extract():
        run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
             os.path.join(ROOT, 'shaders', 'tools', 'build_ue3_scan.ps1')], env)
        cooked = os.path.join(GAME, 'ExampleGame', 'CookedXbox360Final')
        files = [os.path.join(cooked, 'GlobalShaderCache-Xbox360.bin')]
        files += sorted(os.path.join(d, n) for d, _, names in os.walk(GAME) for n in names
                        if n.lower().endswith('.xxx'))
        listing = os.path.join(WORK, 'shader_files.txt')
        with open(listing, 'w', encoding='utf-8') as f:
            f.write('\n'.join(files) + '\n')
        shutil.rmtree(DUMP, ignore_errors=True)
        os.makedirs(DUMP)
        run([os.path.join(ROOT, 'out', 'tools', 'ue3_shader_scan.exe'), DUMP, '@' + listing], env)
        n = len(glob.glob(os.path.join(glob.escape(DUMP), '*.bin')))
        say(f'      {n} shaders found (a complete copy has {SHADER_COUNT})')
        if not n:
            raise BuildError('no shaders found in the game files')

    def extract_inputs():
        files = sorted(f'{p}:{s}' for p, s, _ in game_files() if p.lower().endswith(('.xxx', '.bin')))
        return fingerprint(files=[os.path.join(ROOT, 'shaders', 'tools', 'ue3_shader_scan.cpp')],
                           text='\n'.join(files))
    step('Read the shaders from the game files', 'extract', extract_inputs, [DUMP], extract, 'a few minutes')

    # 7. translate them for the Switch (tools/switch_shaders.ps1); built into the NRO
    pkg = os.path.join(APP, 'out', 'renut_switch')
    pkg_files = [os.path.join(pkg, n) for n in ('deko3d_glsl.bin', 'deko3d_glsl_switch.cpp',
                                                'shader_cache_switch.cpp', 'spirv_cache.zst')]
    glsl_opt = os.path.join(SHADERS, 'glsl_opt')

    def translate():
        early = os.path.join(SHADERS, 'early_alpha_hlsl')
        spirv = os.path.join(SHADERS, 'spirv')
        # The SPIR-V folder is kept when a run of this step is repeated (XenosRecomp resumes from the <stem>.smolv files in it, see
        # main.cpp): dxcompiler.dll crashes at random, so the second call below is rerun until it finishes. Kept only while the
        # stamp (translator, header and rewrite pass) is unchanged.
        stamp_file = os.path.join(spirv, '.stamp')
        stamp = fingerprint(files=[recomp, os.path.join(RECOMP_SRC, 'XenosRecomp', 'shader_common.h'),
                                   os.path.join(ROOT, 'tools', 'renut_early_alpha.py')])
        try:
            with open(stamp_file) as f:
                keep_spirv = f.read().strip() == stamp
        except OSError:
            keep_spirv = False
        for d in (early, spirv, os.path.join(SHADERS, 'glsl'), glsl_opt):
            if d == spirv and keep_spirv:
                continue
            shutil.rmtree(d, ignore_errors=True)
            os.makedirs(d)
        with open(stamp_file, 'w') as f:
            f.write(stamp)
        common = os.path.join(RECOMP_SRC, 'XenosRecomp', 'shader_common.h')
        say('      1 of 4: translating')
        run([recomp, DUMP, os.path.join(SHADERS, 'early_alpha_pass1.cpp'), common, early],
            dict(env, BANJO_HLSL_DUMP_ONLY='1'))
        run([py, os.path.join(ROOT, 'tools', 'renut_early_alpha.py'), early], env)
        for attempt in range(1, 32):
            code = run([recomp, DUMP, os.path.join(SHADERS, 'shader_cache_deko3d.cpp'), common],
                       dict(env, BANJO_HLSL_OVERRIDE=early, BANJO_DEKO3D_SPIRV_DIR=spirv), crash_ok=True)
            if code == 0:
                break
            done = len(glob.glob(os.path.join(glob.escape(spirv), '*.smolv')))
            say(f'      shaders done {done} of {len(glob.glob(os.path.join(glob.escape(early), "*.hlsl")))}'
                f' (the compiler crashed, try {attempt} of 31: going on)')
        else:
            raise BuildError('the shader compiler kept crashing (31 tries)')
        say('      2 of 4: converting')
        run([py, os.path.join(ROOT, 'tools', 'deko3d_shaders.py'), '--spirv', spirv, '--out', SHADERS, '--no-uam'],
            env)
        say('      3 of 4: optimising')
        run([py, os.path.join(ROOT, 'tools', 'deko3d_glsl_opt.py'), '--in', os.path.join(SHADERS, 'glsl'),
             '--out', glsl_opt], env)
        say('      4 of 4: packing')
        run([py, os.path.join(ROOT, 'tools', 'easy_build', 'package_shaders.py'), tools['zstd']], env)
        run([py, os.path.join(ROOT, 'tools', 'rm_pc_shader_cache.py')], env)
        run([py, os.path.join(ROOT, 'tools', 'renut_switch_shader_cache.py'), '--pc', os.path.join(APP, 'out', 'pc')],
            env)

    def translate_inputs():
        t = os.path.join(ROOT, 'tools')
        files = [os.path.join(t, n) for n in ('renut_early_alpha.py', 'early_alpha.py', 'deko3d_shaders.py',
                 'deko3d_glsl.py', 'deko3d_glsl_opt.py', 'deko3d_shader_package.py', 'rm_pc_shader_cache.py',
                 'renut_switch_shader_cache.py')]
        files += glob.glob(os.path.join(glob.escape(t), '*_shaders.txt'))
        files += glob.glob(os.path.join(glob.escape(t), '*_keep.txt'))
        return fingerprint(files=files, trees=[os.path.join(RECOMP_SRC, 'XenosRecomp')],
                           text=load_state().get('extract', ''))
    step('Convert the shaders for the Switch', 'translate', translate_inputs, pkg_files, translate,
         'the longest step: one to two hours the first time')

    # 8. the console's shader file, compiled here from the player's shaders and the recipe shaders\pipeline_list.bin
    # (which shaders are drawn with which render states; the game runs badly without it). The whole-game method of
    # 2026-12-10: --generic --clamp-guess and the list.
    dksh = os.path.join(SHADERS, 'deko3d_shaders.bin')

    def precompile():
        cmd = [py, os.path.join(ROOT, 'tools', 'deko3d_variant_cache.py'), '--generic', '--clamp-guess',
               '--list', RECIPE, '--jobs', str(CORES), '--out', dksh]
        if os.path.isfile(dksh):  # after an update: compile only what is new, drop what is no longer asked for
            cmd += ['--merge', dksh, '--prune']
        run(cmd, env)
        write_index(dksh)
    step('Compile the shader file for the console', 'precompile',
         lambda: fingerprint(files=[os.path.join(ROOT, 'tools', 'deko3d_variant_cache.py'), RECIPE, uam],
                             trees=[glsl_opt]),
         [dksh, dksh + '.idx'], precompile, 'about 50,000 shaders: 15-25 min on a 36-thread PC')

    # 9. the Switch build (tools/build_switch.bat with BANJO_SWITCH_LTO=ON, RENUT=ON)
    nro = os.path.join(NX, 'renut.nro')
    version = read_version()

    def switch_build():
        senv = dict(env)
        senv['PATH'] = ';'.join([os.path.dirname(tools['cmake']), os.path.dirname(tools['ninja']),
                                 os.path.join(dk, 'devkitA64', 'bin'), os.path.join(dk, 'tools', 'bin'),
                                 os.path.dirname(py), os.environ.get('PATH', ''),
                                 os.path.join(dk, 'msys2', 'usr', 'bin')])
        for k in ('INCLUDE', 'LIB', 'LIBPATH'):  # the Visual Studio ones must not reach the console's compiler
            senv.pop(k, None)
        if not os.path.isfile(os.path.join(NX, 'build.ninja')):
            run([cmake, '-S', APP, '-B', NX, '-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM={ninja}',
                 '-DCMAKE_BUILD_TYPE=Release',
                 '-DCMAKE_TOOLCHAIN_FILE=' + fwd(os.path.join(ROOT, 'tools', 'switch', 'cmake',
                                                              'switch-devkitA64.cmake')),
                 '-DDEVKITPRO=' + dk, '-DREXSDK_DIR=' + fwd(os.path.join(ROOT, 'sdk')),
                 # plume takes <this>/include for Vulkan's headers; no Vulkan driver is linked (deko3d only), so
                 # the build PC's Mesa SDK is not needed.
                 '-DREXGLUE_SWITCH_NVK_SDK=' + fwd(os.path.join(ROOT, 'sdk', 'thirdparty', 'vulkan-headers')),
                 '-DBANJO_RENUT_RENDERER=ON', f'-DPYTHON_EXECUTABLE={fwd(py)}', f'-DPython3_EXECUTABLE={fwd(py)}',
                 '-DBANJO_SWITCH_LTO=ON', f'-DBANJO_SWITCH_LTO_JOBS={max(2, CORES // 3)}'], senv)
        # The precompiled header of an earlier build fails with "redefinition" errors after post_codegen.
        gch = os.path.join(NX, 'CMakeFiles', 'renut_recomp.dir', 'cmake_pch.hxx.gch')
        pch = os.path.join(GEN, 'renut_pch.h')
        if os.path.isfile(gch) and os.path.getmtime(gch) < os.path.getmtime(pch):
            os.replace(gch, gch + '.old')
        run([cmake, '--build', NX, '-j', str(CORES)], senv)
        run(['cmd', '/c', os.path.join(ROOT, 'tools', 'check_post_codegen.bat')], senv)
    step(f'Build the Switch program (version {version})', 'switch', None, [nro], switch_build,
         'first time about 10 min on a 36-thread PC, much longer on smaller ones; seconds when nothing changed')
    return nro, dksh


def write_index(path):
    """deko3d_shaders.bin.idx as the console writes it (banjo_renut_deko3d.cpp WriteSidecarIndex): without it the
    first start reads the whole file, and an old one beside a new file must not stay."""
    entries = []
    length = os.path.getsize(path)
    with open(path, 'rb') as f:
        head = f.read(24)
        at = 24
        while at + 16 <= length:
            f.seek(at)
            key, size, magic = struct.unpack('<QI4s', f.read(16))
            if size < 64 or at + 12 + size > length or magic != b'DKSH':
                break
            entries.append(struct.pack('<QQII', key, at + 12, size, 0))
            at += 12 + size
    if head[:4] != b'BDKC' or not entries:
        raise BuildError('the compiled shader file is empty or unreadable')
    with open(path + '.idx', 'wb') as f:
        f.write(struct.pack('<4sI16sQII', b'BDKI', 1, head[8:24], at, len(entries), 0))
        f.write(b''.join(entries))


# ---------------------------------------------------------------- the SD folder

def same(a, b):
    if not os.path.isfile(b):
        return False
    x, y = os.stat(a), os.stat(b)
    return x.st_size == y.st_size and abs(x.st_mtime - y.st_mtime) < 2


def place(src, dst, link=False):
    """Copies (or hard-links: no second 6 GB) a file when it changed. True: it did."""
    if same(src, dst):
        return False
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        os.remove(dst)
    if link:
        try:
            os.link(src, dst)
            return True
        except OSError:
            pass
    shutil.copy2(src, dst)
    return True


def assemble(nro, dksh):
    say('[..]  Put together the SD folder')
    start = time.time()
    updating = os.path.isfile(os.path.join(SD_APP, 'remember-me-nx.nro'))
    program = [(nro, 'remember-me-nx.nro'), (dksh, 'deko3d_shaders.bin'), (dksh + '.idx', 'deko3d_shaders.bin.idx')]
    changed = [name for src, name in program if place(src, os.path.join(SD_APP, name))]
    # The console adds to these two as it runs, and the settings menu writes the toml: made once, then left alone.
    toml = os.path.join(SD_APP, 'remember_me_nx.toml')
    if not os.path.isfile(toml):
        place(os.path.join(ROOT, 'dist', 'switch', 'remember-me-nx', 'remember_me_nx.toml'), toml)
    if place(RECIPE, os.path.join(SD_APP, 'pipeline_list.bin')):
        changed.append('pipeline_list.bin')
    n = 0
    for rel, _, _ in game_files():
        n += place(os.path.join(GAME, rel), os.path.join(SD_APP, 'game_root', rel), link=True)
    if n:
        changed.append(f'game_root ({n} files)')
    # For a card that already has the game: only the program and its shaders, so settings and saves stay.
    shutil.rmtree(SD_UPDATE, ignore_errors=True)
    if updating:
        for _, name in program:
            place(os.path.join(SD_APP, name), os.path.join(SD_UPDATE, 'switch', 'remember-me-nx', name), link=True)
    say(f'[ok]  SD folder: done in {duration(time.time() - start)}')
    return updating, changed


def finish(result, total):
    updating, changed = result
    say('')
    say(f'BUILD FINISHED in {duration(total)}.')
    say('')
    say('  1. Copy to the root of your SD card (you get /switch/remember-me-nx/ on it):')
    say(f'       first time:            everything inside  {SD}')
    if updating:
        say(f'       the card has it already: everything inside  {SD_UPDATE}')
        say('       (only the program and shaders: your settings and saves stay)')
        say('       Changed by this build: ' + (', '.join(changed) or 'nothing'))
    say('  2. Do not start it from the Album: it needs the full memory. Make a forwarder with Sphaira')
    say('     (https://github.com/NaGaa95/sphaira/releases): find Remember Me, press X, Install Forwarder,')
    say('     set Address Space to 39-bit, Create Forwarder.')
    say('     (Or hold R while starting any installed game, and pick Remember Me in the homebrew menu.)')


def read_version():
    with open(os.path.join(ROOT, 'VERSION'), encoding='ascii') as f:
        return f.read().strip()


def main():
    args = {a.lower().lstrip('/-') for a in sys.argv[1:]}
    unknown = args - {'check', 'anyxex', 'nopause'}
    check_only = 'check' in args
    with open(LOG, 'w', encoding='utf-8') as f:
        f.write(time.strftime('%Y-%m-%d %H:%M:%S') + '\n')
    say(f'Remember Me NX {read_version()} - build from your own copy of the game')
    say('')
    if unknown:
        say('Unknown option: ' + ', '.join(sorted(unknown)) + '. Options: /check /anyxex /nopause')
        return 2

    say('Checking this PC...')
    tools, bad = find_tools()
    if ' ' in ROOT or not ROOT.isascii():
        bad.append(f'This folder\'s path has spaces or special letters: "{ROOT}". '
                   'Move it to a short one such as C:\\remember-me-nx.')
    for k in ('cmake', 'ninja', 'llvm', 'devkitpro', 'vulkan', 'mingw', 'zstd'):
        log(f'  {k}: {tools.get(k)}')
    say(f'  {len(bad)} thing(s) missing' if bad else '  all tools found')
    say('Checking the game folder...')
    if not check_only and not bad:
        try:
            extract_iso_if_there()
        except BuildError as e:
            bad.append(f'The .iso could not be extracted ({e}). See build_log.txt.')
    game_bad, warn = check_game('anyxex' in args)
    say('  game folder is wrong' if game_bad else '  game folder found')
    for w in machine_warnings() + warn:
        say('  WARNING: ' + w)
    bad += game_bad
    if bad:
        say('')
        say('Please fix these first, then run BUILD.bat again:')
        for i, b in enumerate(bad, 1):
            say(f'  {i}. {b}')
        return 1
    if check_only:
        say('')
        say('Everything needed is there. Run BUILD.bat to build.')
        return 0

    say('')
    say(f'Building with {CORES} threads. The first build takes two to three hours on a fast PC.')
    say('Full output: build_log.txt')
    say('')
    start = time.time()
    try:
        nro, dksh = build(tools)
        finish(assemble(nro, dksh), time.time() - start)
    except (BuildError, OSError) as e:
        say('')
        say(f'BUILD STOPPED. {e}')
        say(f'The reason is near the end of {LOG}.')
        say('Fix it and run BUILD.bat again: finished steps are kept.')
        return 1
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
