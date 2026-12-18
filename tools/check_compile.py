"""Syntax-check every runtime and vendored source that builds without lifted game code.

    python tools/check_compile.py

Every file the real Linux build compiles is compiled here with clang
-fsyntax-only -Wall and the build's own defines, so a change that breaks the
Linux build fails here before a release build finds it. The vendored FSR 3
sources are included: they are part of the Linux build, and the portability
shims in ffx_types.h keep them compiling (see below).

Only what the lift writes from game files is skipped, with the reason:

- layout.h (boot.c, frame_rate.c, loader.c, memory.c) and romfs_config.h
  (romfs.c) come from the lift and never enter this repository.
- The other OS's files are skipped the way build_game.py skips them: *_win.*
  and platform/win32.c off Windows, *_sdl.* and platform/linux.c on Windows,
  and pokinative.rc (Windows resources).

Headers come from toolchain/deps-linux/include when the bundled toolchain is
present (a developer machine or an unpacked AppImage); otherwise the SDL 3 and
Vulkan headers the AppImage build uses are fetched into toolchain/deps-check
with the same pinned downloads as make_appimage.py, and the opus, vpx, zstd
and vulkan headers come from the distribution's development packages
(libvulkan-dev libopus-dev libvpx-dev libzstd-dev, also listed in the CI
workflow). menu_mod.inc and roboto_ttf.inc are generated here from the
repository's own menu_mod.lua and Roboto-Medium.ttf, byte-identical to the
build's (build_game.py writes the same bytes into build/game). Standard
library only, so it runs in CI before any environment is set up.
"""

import hashlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNTIME = ROOT / 'runtime'
CACHE = ROOT / 'toolchain' / 'appimage-downloads'
CHECK_DEPS = ROOT / 'toolchain' / 'deps-check'

# The same pinned downloads as make_appimage.py (SDL headers only, no build).
SDL_URL = 'https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz'
SDL_SHA = 'f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f'
VULKAN_URL = 'https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.335'
VULKAN_SHA = '8ee39bee575bdccc1ecacd0bdb26f181841de35d7409a3eca468c6b622daa2f1'
VMA_URL = ('https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/'
           'v3.4.0/include/vk_mem_alloc.h')
VMA_SHA = '8487b7995ad3b263eb73bc5b9a77d71aa69b6bef5d58a715c02d2663afd81f1a'

WINDOWS = sys.platform in ('win32', 'cygwin', 'msys')

# Files that need headers the lift writes from game files (layout.h, romfs_config.h).
LIFT_ONLY = {'boot.c', 'frame_rate.c', 'loader.c', 'memory.c', 'romfs.c'}


def fetch(url, digest, filename):
    CACHE.mkdir(parents=True, exist_ok=True)
    target = CACHE / filename
    if target.is_file():
        with target.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() == digest:
                return target
    temp = target.with_suffix('.download')
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'PokiNative-Check/1'}),
                                    timeout=120) as response, temp.open('wb') as f:
            shutil.copyfileobj(response, f)
        with temp.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != digest:
                raise RuntimeError(f'Checksum mismatch for {filename}')
        temp.replace(target)
    finally:
        temp.unlink(missing_ok=True)
    return target


def include_dirs():
    """The bundled include tree when present, else the pinned headers under toolchain/deps-check."""
    bundled = ROOT / 'toolchain' / 'deps-linux' / 'include'
    if (bundled / 'SDL3' / 'SDL.h').is_file():
        return [bundled, bundled / 'vma'], False
    include = CHECK_DEPS / 'include'
    if not (include / 'SDL3' / 'SDL.h').is_file():
        with tempfile.TemporaryDirectory() as work:
            with tarfile.open(fetch(SDL_URL, SDL_SHA, 'sdl3.tar.gz')) as tar:
                members = [m for m in tar.getmembers() if '/include/' in m.name and m.isfile()]
                tar.extractall(work, members=members, filter='data')
            src = next(Path(work).rglob('include'))   # the tarball's single include tree (SDL3-3.4.20/include)
            shutil.copytree(src, include, dirs_exist_ok=True)
    if not (include / 'vulkan' / 'vulkan.h').is_file():
        with tempfile.TemporaryDirectory() as work:
            with tarfile.open(fetch(VULKAN_URL, VULKAN_SHA, 'vulkan-headers.tar.gz')) as tar:
                members = [m for m in tar.getmembers() if '/include/' in m.name]
                tar.extractall(work, members=members, filter='data')
            src = next(Path(work).glob('Vulkan-Headers-*/include'))
            shutil.copytree(src, include, dirs_exist_ok=True)
    (include / 'vma').mkdir(parents=True, exist_ok=True)
    vma = include / 'vma' / 'vk_mem_alloc.h'
    if not vma.is_file():
        shutil.copyfile(fetch(VMA_URL, VMA_SHA, 'vk_mem_alloc.h'), vma)
    return [include, include / 'vma'], True


def other_os(path):
    """The same skip rule as build_game.py's other_os: the other OS's window, platform and resource files."""
    name = path.name
    stem = name.rsplit('.', 1)[0]
    if WINDOWS:
        return stem.endswith('_sdl') or name == 'linux.c'
    return stem.endswith('_win') or name in ('win32.c', 'pokinative.rc')


def byte_array_include(source, name, out_dir):
    """build_game.py writes build/game/<name> as the file's bytes in 0x%02x form, 16 per line."""
    data = source.read_bytes()
    text = ''.join(f'0x{byte:02x},' + ('\n' if i % 16 == 15 else ' ') for i, byte in enumerate(data))
    (out_dir / name).write_text(text)


def sources(generated_inc_dir):
    """The Linux build's source list (tools/build_game.py runtime_sources): every runtime *.c and *.cpp,
    platform/*.c, ui/*.cpp and Dear ImGui of this OS, then AMD FSR 2's core and Vulkan backend and FSR 3's
    shared, backends and components."""
    pats = ['*.c', '*.cpp', 'platform/*.c', 'ui/*.cpp',
            'third_party/imgui/*.cpp', 'third_party/imgui/backends/*.cpp']
    for pat in pats:
        for path in sorted(RUNTIME.glob(pat)):
            if path.name in LIFT_ONLY or other_os(path):
                continue
            yield path
    yield RUNTIME / 'third_party' / 'fsr2' / 'ffx_fsr2.cpp'
    yield RUNTIME / 'third_party' / 'fsr2' / 'vk' / 'ffx_fsr2_vk.cpp'
    fsr3 = RUNTIME / 'third_party' / 'fsr3' / 'src'
    for pat in ('shared/*.cpp', 'shared/*.h', 'backends/shared/*.cpp', 'backends/shared/blob_accessors/*.cpp',
                'backends/vk/*.cpp', 'components/*/*.cpp'):
        for path in sorted(fsr3.glob(pat)):
            if path.is_file() and path.suffix == '.cpp':
                yield path


def main():
    if not shutil.which('clang'):
        print('check_compile: clang not found')
        return 1
    dirs, fetched = include_dirs()
    fsr3 = RUNTIME / 'third_party' / 'fsr3'
    checked, failed = 0, 0
    with tempfile.TemporaryDirectory() as inc_work:
        inc = Path(inc_work)
        byte_array_include(RUNTIME / 'lua' / 'menu_mod.lua', 'menu_mod.inc', inc)
        byte_array_include(RUNTIME / 'ui' / 'fonts' / 'Roboto-Medium.ttf', 'roboto_ttf.inc', inc)
        flags = ['clang', '-fsyntax-only', '-Wall', '-fno-strict-aliasing',
                 '-DFFX_FSR3UPSCALER', '-DFFX_FI', '-DFFX_OF', '-DFFX_GCC',
                 '-I', str(RUNTIME), '-I', str(RUNTIME / 'third_party' / 'imgui'),
                 '-I', str(inc)]
        for p in ('include', 'src/shared', 'src/backends/shared', 'src/backends/shared/blob_accessors',
                  'src/components', 'generated'):
            flags += ['-I', str(fsr3 / p)]
        for d in dirs:
            flags += ['-I', str(d)]
        for path in sources(inc):
            run = subprocess.run([*flags, str(path)], capture_output=True, text=True)
            if run.returncode:
                failed += 1
                first = next((line for line in run.stderr.splitlines() if 'error:' in line), 'unknown error')
                print(f'FAIL {path.relative_to(ROOT)}: {first}')
            checked += 1
    print(f'check_compile: {checked} files checked{", headers fetched into toolchain/deps-check" if fetched else ""}, '
          f'{failed} failed')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
