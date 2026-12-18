"""Builds the game in this folder from the player's own dumps in one run: what the launcher (launcher/) starts.

The steps are those of docs/setup-windows.md, without installing anything: the C toolchain is MSYS2's UCRT64 packages
unpacked into toolchain/msys2 (tools/toolchain_msys2.py), and the shader translator and hactool come prebuilt with the
release (build/xlate, toolchain/hactool). Each finished step is noted in build/setup_state.json, so a run that stopped
goes on where it stopped; changed inputs start it over.

Output for the launcher, one line each: "STEP <n> <total> <key>" when a step begins, "PERCENT <0-100>" within a step,
"PLAN <step,step,...>" first (only the steps this run needs: a
second run redoes what is missing or changed, which is the launcher's Repair and update), "LOG <text>" for everything the tools print (also in build/setup.log), "DONE <path of pokinative.exe>" at the end, or
"ERROR <step> <text>" and exit code 1. When an input the player chose is wrong (a firmware without the font titles),
"INPUT <input> <reason>" (input: firmware) comes right before the ERROR line, so a launcher can name that input and show
the reason alone. No key values are ever printed.

The shared system fonts come from an XCI, or from the console's firmware (a folder of NCA files or a .zip of one). A base
game as NSP or NUP without firmware uses the free fallback fonts of runtime/fonts instead (no Nintendo button icons).

  python tools/setup_build.py --base GAME.xci|GAME.nsp --update UPDATE.nsp --keys prod.keys [--firmware FOLDER|ZIP]
  python tools/setup_build.py --base GAME.nup [--keys prod.keys] [--firmware FOLDER|ZIP] [--dlc DLC.nsp]

A NUP is unencrypted, so a NUP alone needs no prod.keys; a firmware or a DLC (.nsp) with it does.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import toolchain_msys2  # noqa: E402
import nup  # noqa: E402

STATE = ROOT / 'build' / 'setup_state.json'
LOG = ROOT / 'build' / 'setup.log'
WIN = os.name == 'nt'
EXE = ROOT / 'build' / 'game' / ('pokinative.exe' if WIN else 'pokinative')
HACTOOL = ROOT / 'toolchain' / 'hactool' / ('hactool.exe' if WIN else 'hactool')
XLATE = ROOT / 'build' / 'xlate' / ('totk_xlate.exe' if WIN else 'totk_xlate')
LINUX_PREFIX = ROOT / 'toolchain' / 'linux'
PORTABLE = ROOT / 'toolchain' / 'portable'
PORTABLE_DEPS = ROOT / 'toolchain' / 'deps-linux'
ZIG = ROOT / 'toolchain' / 'zig' / 'zig'
MSYS = ROOT / 'toolchain' / 'msys2'
FREE_GB = 30   # docs/setup-windows.md: about 30 GB during the setup

STEPS = ['check', 'toolchain', 'extract', 'fonts', 'romfs', 'dlc', 'menu', 'fps', 'icon', 'lift', 'build', 'selftest', 'shaders',
         'cleanup']
UI_LIST = ROOT / 'tools' / 'data' / 'ui_patch_violet_4.0.0.txt'


def out(line):
    print(line, flush=True)


class StepError(Exception):
    pass


class InputError(StepError):
    """An input the player chose is wrong: which one (the launcher's input name, such as firmware), and the reason for the
    player as the text."""

    def __init__(self, name, reason):
        super().__init__(reason)
        self.input = name


# A firmware given with a NUP but no prod.keys: the firmware's NCAs are encrypted. RecompLauncher asks for prod.keys
# only for an .xci, an .nsp or a DLC (recomplauncher.json), so the reason says how to go on. The launchers use the same
# text.
FIRMWARE_NEEDS_KEYS = ('Reading the firmware needs prod.keys, which a .nup alone does not: leave the firmware out to '
                       'play with the free fonts, or give your prod.keys too.')


def magic(path, offset, want):
    try:
        with open(path, 'rb') as f:
            f.seek(offset)
            return f.read(len(want)) == want
    except OSError:
        return False


def check(a):
    """The inputs are what they claim to be; nothing is read from them beyond a few header bytes."""
    if not a.base.is_file():
        raise StepError(f'base game not found: {a.base}')
    is_nup = a.base.suffix.lower() == '.nup'
    is_xci = a.base.suffix.lower() == '.xci' and magic(a.base, 0x100, b'HEAD')
    is_nsp = a.base.suffix.lower() == '.nsp' and magic(a.base, 0, b'PFS0')
    if a.firmware and not a.firmware.is_dir() and not a.firmware.is_file():
        raise StepError(f'firmware folder or .zip not found: {a.firmware}')
    if is_nup:
        if a.update:
            raise StepError('a NUP package already supplies the game update; do not select a separate update')
        try:
            with nup.Package(a.base) as package:
                package.game_title()
        except nup.NupError as e:
            raise StepError(str(e)) from None
    elif not is_xci and not is_nsp:
        raise StepError('the base game must be an XCI or NSP dump, or a NUP package')
    if not is_nup and not a.update:
        raise StepError('an XCI or NSP base game needs its separate update (.nsp)')
    for kind, p in ([('update', a.update)] if a.update else []) + [('dlc', d) for d in a.dlc]:
        if not p.is_file():
            raise StepError(f'{kind} not found: {p}')
        if p.suffix.lower() != '.nsp' or not magic(p, 0, b'PFS0'):
            raise StepError(f'the {kind} must be an NSP file: {p.name}')
    # prod.keys decrypt an XCI or NSP, a DLC (.nsp) and the firmware's NCAs; a NUP is unencrypted and alone needs none.
    if not a.keys and is_nup and not a.dlc and a.firmware:
        raise InputError('firmware', FIRMWARE_NEEDS_KEYS)
    if not a.keys and not (is_nup and not a.dlc):
        raise StepError('prod.keys are needed for an XCI or NSP base game and for a DLC (.nsp): give them with --keys')
    if a.keys:
        if not a.keys.is_file():
            raise StepError(f'prod.keys not found: {a.keys}')
        text = a.keys.read_text(encoding='utf-8', errors='replace')
        if not re.search(r'^\s*header_key\s*=', text, re.M):
            raise StepError(f'{a.keys.name} has no header_key: is it prod.keys from your console?')
    if a.firmware:
        import extract_fonts   # only here: it needs the cryptography package of the tools
        try:
            extract_fonts.check_firmware(a.firmware, a.keys)
        except extract_fonts.FirmwareError as e:
            raise InputError('firmware', str(e)) from None
        except ValueError as e:   # prod.keys the vendored reader cannot parse
            raise StepError(str(e)) from None
    free = shutil.disk_usage(ROOT).free / 2**30
    if free < FREE_GB:
        raise StepError(f'only {free:.0f} GB free on the target drive, about {FREE_GB} GB are needed')
    for p, what in [(HACTOOL, 'hactool'), (XLATE, 'the shader translator')]:
        if not p.is_file():
            raise StepError(f'{what} is missing ({p}): the release folder is incomplete')
    q = lambda p: "'" + str(p.resolve()) + "'" if WIN else json.dumps(str(p.resolve()), ensure_ascii=False)
    dlc = ', '.join(q(d) for d in a.dlc)
    update = q(a.update) if a.update else '""'
    keys = q(a.keys) if a.keys else '""'   # empty for a NUP alone: the extract tools then load no keys
    (ROOT / 'config.local.toml').write_text(
        f'# Written by tools/setup_build.py\n[game]\nbase = {q(a.base)}\nupdate = {update}\ndlc = [{dlc}]\n\n'
        f'[keys]\nprod = {keys}\n', encoding='utf-8')


# A line that names the reason a step failed, and the two lines after it: what the compiler or the resource compiler
# says about it comes after the line that announces the failure. The last lines of the output are not it - a build that
# stops at one file still compiles the files that do not depend on it, so its last lines are warnings from elsewhere and
# the report the player sends says nothing about the cause (issue #65).
PROGRESS_LINE = re.compile(r'^\[\d+/\d+\]')   # a compiler progress line says nothing about the failure
FAIL_LINE = re.compile(r"^(FAILED|ninja: error)[: ]|\berror:|fatal error|can't open", re.IGNORECASE)


def run(step, cmd, env, progress=None):
    """cmd with its output in the log; progress(line) may return a percentage."""
    with open(LOG, 'a', encoding='utf-8') as log:
        log.write(f'\n=== {step}: {" ".join(str(c) for c in cmd)}\n')
        p = subprocess.Popen([str(c) for c in cmd], cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding='utf-8', errors='replace', bufsize=1)
        tail, why, after = [], [], 0
        for line in p.stdout:
            line = line.rstrip()
            log.write(line + '\n')
            out(f'LOG {line}')
            tail = (tail + [line])[-12:]
            if FAIL_LINE.search(line):
                after = 3
            if after and line and not PROGRESS_LINE.match(line) and len(why) < 6:
                why.append(line[:300])
            after = max(after - 1, 0)
            pct = progress(line) if progress else None
            if pct is not None:
                out(f'PERCENT {pct}')
        code = p.wait()
    if code:
        raise StepError(f'{cmd[1] if len(cmd) > 1 else cmd[0]} ended with exit code {code}: '
                        + ' | '.join(why or tail[-4:]))


def menu():
    """game/ui_patch.txt, the list behind the PC settings entry of the main menu (tools/pc_menu.py makes it from a run
    with TOTK_DATA_WATCH=1; for Violet 4.0.0 the reference copy is the same). A list the player made stays."""
    target = ROOT / 'game' / 'ui_patch.txt'
    if not target.is_file():
        shutil.copy2(UI_LIST, target)


def icon(py, env):
    """Prepare the Windows executable icon; a failure is reported without stopping the build."""
    try:
        run('icon', [py, 'tools/game_icon.py'], env)
    except StepError as e:
        out(f'LOG warning: no icon for pokinative.exe ({e})')


def lift_progress(line):
    m = re.search(r'(\d+)/(\d+) files', line)
    return 100 * int(m.group(1)) // int(m.group(2)) if m else None


SHADER_PHASES = [   # (pattern of a progress line, share of the step where its phase begins, its share)
    (re.compile(r'shader census: (\d+) of (\d+) packs'), 0, 25),
    (re.compile(r'gfx_shader: prepare: (\d+) of (\d+) pairs'), 25, 60),
    (re.compile(r'preparation progress: (\d+) of (\d+) variants'), 85, 15),
]


def shader_progress(line):
    for pat, at, share in SHADER_PHASES:
        m = pat.search(line)
        if m and int(m.group(2)):
            return at + share * int(m.group(1)) // int(m.group(2))
    return None


def shaders(env):
    """Every shader of the game, prepared ahead (docs/progress.md, shader pre-build): the shader census unpacks the
    game's data with its own decoder and writes the seed (all programs of its BNSH containers, the player's own data,
    next to pokinative.exe); pokinative.exe --prepare-shaders translates them and builds them into the driver's cache, restarting
    itself if the driver crashes on one. The game still runs without it (shaders then build at their first draw), so a
    failure here is logged and the build goes on."""
    try:
        run('shaders', [EXE], dict(env, TOTK_SHADER_CENSUS='1'), shader_progress)
        run('shaders', [EXE, '--prepare-shaders'], env, shader_progress)
    except StepError as e:
        out(f'LOG shader preparation failed, the shaders build while playing instead: {e}')


def ninja_progress(line):
    m = re.match(r'\[(\d+)/(\d+)\]', line)
    return 100 * int(m.group(1)) // int(m.group(2)) if m else None


# What each step reads from this folder (globs below ROOT): a release that changes them reruns the step, and the steps
# that use its result (DEPENDENTS). What each step leaves: missing, the step runs again (the launcher's Repair).
STEP_INPUTS = {
    'extract': ['tools/extract.py', 'tools/switchfs.py', 'tools/nso.py', 'tools/nup.py'],
    'fonts': ['tools/extract_fonts.py'],
    'romfs': ['tools/extract_romfs.py', 'tools/romfs_index.py', 'tools/nup.py'],
    'dlc': ['tools/extract_dlc.py', 'tools/nup.py'],
    'menu': ['tools/data/ui_patch_violet_4.0.0.txt'],
    'fps': ['tools/fps_patches.py', 'tools/sv_host_targets.py', 'tools/data/violet_host_targets_v400.txt'],
    'icon': ['tools/game_icon.py', 'tools/nup.py', 'launcher/assets/icon-violet.png', 'launcher/assets/icon-scarlet.png'],
    'lift': ['recomp/**/*.py', 'tools/lift.py'],
    'build': ['runtime/**/*', 'tools/build_game.py', 'tools/romfs_index.py'],
    # Only what decides the seed, the translations and the prepared list: a rebuild of pokinative.exe for any other
    # runtime change alone must not redo the census, the translations and the driver warm (issue #137: hours on
    # every update). The game files are covered by the fingerprint reset in main(); vk_pipeline.c by its library
    # state, vk_caps.c by the host answers mixed into the translator identity (gfx_shader.c) and the shipped
    # totk_xlate.id by every translator change (tools/build_xlate.py identity()).
    'shaders': ['runtime/gfx_shader.c', 'runtime/gfx.h', 'runtime/shader_census.c', 'runtime/vk_caps.c',
                'runtime/vk_pipeline.c', 'build/xlate/totk_xlate.id'],
}
STEP_OUTPUTS = {
    'extract': ['game/extracted/update/exefs/main', 'game/report/m1-report.txt'],
    'fonts': ['game/firmware/shared-fonts'],
    'romfs': ['game/romfs/romfs.bin', 'game/romfs/index.json'],
    'dlc': ['game/dlc'],
    'menu': ['game/ui_patch.txt'],
    'fps': ['build/fps_patches.txt', 'build/sv_host_targets.txt', 'build/svhost_supported.txt'],
    'build': [EXE.relative_to(ROOT).as_posix()],
    'lift': ['generated/layout.json'],
    'shaders': ['build/game/shader-prepared.bin'],
}
DEPENDENTS = {
    'extract': ['romfs', 'dlc', 'fps', 'lift', 'build', 'selftest', 'shaders'],
    'romfs': ['build', 'selftest', 'shaders'],
    'fps': ['lift', 'build', 'selftest'],
    'icon': ['build', 'selftest'],
    'lift': ['build', 'selftest'],
    'build': ['selftest'],
    # Not 'shaders' for build: a rebuild alone does not change the seed, the translations or the prepared list (issue #137);
    # the shaders step reruns on its own inputs above, on a fresh game (the fingerprint reset) and when extract or
    # romfs produced new game data. Missed preparation only costs first-draw compiles, never correctness.
}
INFO = ROOT / 'build' / 'setup_info.json'
GAMES = {'01008F6008C5E000': 'violet', '0100A3D008C5C000': 'scarlet'}


def inputs_hash(step):
    h = hashlib.sha256()
    if step == 'build' and os.environ.get('POKINATIVE_LAUNCHER_VERSION'):
        for key in ('POKINATIVE_LAUNCHER_VERSION', 'POKINATIVE_BUILD_LABEL'):
            h.update(key.encode() + b'\0' + os.environ.get(key, '').encode() + b'\0')
    for pattern in STEP_INPUTS.get(step, []):
        for f in sorted(ROOT.glob(pattern)):
            if f.is_file() and '__pycache__' not in f.parts:
                h.update(f.relative_to(ROOT).as_posix().encode() + b'\0' + f.read_bytes())
    return h.hexdigest()


def outputs_present(step):
    if step == 'icon' and WIN:
        return (ROOT / 'build' / 'game' / 'icon.ico').is_file()
    return all((ROOT / o).exists() for o in STEP_OUTPUTS.get(step, []))


def write_info():
    """build/setup_info.json for the launcher: which game this is (its colours), from the extract report."""
    report = ROOT / 'game' / 'report' / 'm1-report.txt'
    text = report.read_text(encoding='utf-8', errors='replace') if report.is_file() else ''
    game = next((g for tid, g in GAMES.items() if tid in text), 'unknown')
    INFO.write_text(json.dumps({'game': game}), encoding='utf-8')


def cleanup():
    """What only the first build needed: the toolchain (fetched again in half a minute) and temporary game files. The
    generated C and its objects stay, so an update that changes the runtime only relinks in minutes."""
    for p in [ROOT / 'game' / 'tmp', ROOT / 'game' / 'tmp-icon', MSYS]:
        shutil.rmtree(p, ignore_errors=True)


def fingerprint(a):
    parts = [str(p.resolve()) + ':' + str(p.stat().st_size) + ':' + str(p.stat().st_mtime_ns)
             for p in [a.base, a.update, *a.dlc, a.keys] if p and p.is_file()]
    if a.firmware:
        parts.append('firmware:' + str(a.firmware.resolve()))
    return hashlib.sha256('\n'.join(parts).encode()).hexdigest()


def fonts_source(a):
    """1 when there is a source for the shared system fonts: a firmware, or a base game XCI. Without one (an NSP or NUP
    base game, no firmware) the fonts step is left out and the game uses the free fallback fonts of runtime/fonts."""
    return bool(a.firmware) or a.base.suffix.lower() == '.xci'


def plan(state, fonts=True):
    """The steps to run, in order: not done yet, their output gone, or their inputs changed since they ran; and every
    step that uses the result of one of those. fonts=False leaves the fonts step out (no source for them)."""
    done, hashes = state['done'], state.setdefault('hashes', {})
    work = set()
    for step in STEPS:
        if step in ('check', 'toolchain', 'cleanup', 'selftest') or (step == 'fonts' and not fonts):
            continue
        current = inputs_hash(step)
        if step not in done or not outputs_present(step) or hashes.get(step, current) != current:
            work.add(step)
    expanded = True
    while expanded:   # every step that uses a planned step's result, transitively (romfs -> build -> selftest)
        expanded = False
        for step in list(work):
            new = [s for s in DEPENDENTS.get(step, []) if s not in work]
            if new:
                work.update(new)
                expanded = True
    if 'build' in work and not (ROOT / 'generated' / 'layout.json').is_file():
        work.update(['lift', 'fps'])   # build_game.py compiles from generated/: an older install's cleanup removed it
    if 'selftest' not in done:
        work.add('selftest')
    if work & {'lift', 'build'} and (not WIN or toolchain_msys2.missing(MSYS)):
        work.add('toolchain')   # also when a stopped run left it part way through: fetch() carries on where it stopped
    return ['check'] + [s for s in STEPS if s in work and s not in ('check', 'cleanup')] + ['cleanup']


def linux_toolchain():
    required = [ZIG, PORTABLE / 'bin' / 'clang', PORTABLE / 'bin' / 'llvm-ar', PORTABLE / 'bin' / 'ninja',
                PORTABLE_DEPS / 'include' / 'SDL3' / 'SDL.h', PORTABLE_DEPS / 'include' / 'vulkan' / 'vulkan.h',
                PORTABLE_DEPS / 'include' / 'opus' / 'opus.h', PORTABLE_DEPS / 'include' / 'vpx' / 'vpx_decoder.h',
                PORTABLE_DEPS / 'include' / 'vma' / 'vk_mem_alloc.h',
                PORTABLE_DEPS / 'lib' / 'libopus.a', PORTABLE_DEPS / 'lib' / 'libvpx.a',
                PORTABLE_DEPS / 'lib' / 'libzstd.a', PORTABLE_DEPS / 'lib' / 'libSDL3.so',
                PORTABLE_DEPS / 'lib' / 'libSDL3.so.0', PORTABLE_DEPS / 'lib' / 'libvulkan.so',
                PORTABLE_DEPS / 'lib' / 'libclang_rt.builtins-x86_64.a']
    if all(file.is_file() for file in required):
        out('LOG Bundled Linux compiler and development libraries found')
        return
    missing = [name for name in ('clang', 'ld.lld', 'ninja', 'pkg-config') if not shutil.which(name)]
    if shutil.which('pkg-config'):
        for name in ('vulkan', 'opus', 'vpx', 'libzstd'):
            if subprocess.run(['pkg-config', '--exists', name]).returncode:
                missing.append(name + ' development files')
    if not (LINUX_PREFIX / 'include' / 'SDL3' / 'SDL.h').is_file():
        missing.append('bundled SDL3 headers')
    if missing:
        os_release = Path('/etc/os-release').read_text(errors='replace').lower() if Path('/etc/os-release').is_file() else ''
        if 'id=steamos' in os_release or 'id="steamos"' in os_release:
            raise StepError('The AppImage is missing build tools. Use the complete current AppImage; missing: '
                            + ', '.join(missing))
        raise StepError('Linux build dependencies missing: ' + ', '.join(missing) +
                        '. Ubuntu/Debian: sudo apt install clang lld ninja-build pkg-config libvulkan-dev '
                        'libopus-dev libvpx-dev libzstd-dev. See docs/launcher-linux.md.')
    out('LOG Linux compiler and libraries found')


def build_native(py, env):
    command = [py, 'tools/build_game.py']
    if not WIN and ZIG.is_file():
        env['POKINATIVE_PORTABLE_ZIG'] = '1'
        env['ZIG_GLOBAL_CACHE_DIR'] = str(ROOT / 'build' / 'zig-cache')
        command += ['--toolchain', PORTABLE, '--ninja', PORTABLE / 'bin' / 'ninja', '--deps', PORTABLE_DEPS]
    run('build', command, env, ninja_progress)
    if not WIN:
        libdir = (PORTABLE_DEPS if ZIG.is_file() else LINUX_PREFIX) / 'lib'
        for lib in libdir.glob('libSDL3.so*'):
            shutil.copy2(lib, EXE.parent / lib.name)


def lift_native(py, env):
    command = [py, 'tools/lift.py', '--patches', 'build/sv_host_targets.txt']
    if ZIG.is_file() and not WIN:
        env['POKINATIVE_PORTABLE_ZIG'] = '1'
        env['ZIG_GLOBAL_CACHE_DIR'] = str(ROOT / 'build' / 'zig-cache')
        command += ['--clang', PORTABLE / 'bin' / 'clang', '--ninja', PORTABLE / 'bin' / 'ninja']
    run('lift', command, env, lift_progress)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--base', type=Path, required=True, help='base game XCI, NSP, or RecompLauncher NUP package')
    ap.add_argument('--update', type=Path, help='update NSP; included in a NUP package')
    ap.add_argument('--dlc', type=Path, action='append', default=[], help='DLC NSP (repeatable, optional)')
    ap.add_argument('--keys', type=Path, help='prod.keys; needed for an XCI or NSP, a DLC and a firmware, not for a '
                    'NUP alone (it is unencrypted)')
    ap.add_argument('--firmware', type=Path, help="the console's firmware for the shared fonts: a folder of its system "
                    'NCAs or a .zip of one; optional (an NSP or NUP base game without it uses free fallback fonts)')
    ap.add_argument('--keep', action='store_true', help='keep the toolchain and the temporary files')
    a = ap.parse_args()

    (ROOT / 'build').mkdir(exist_ok=True)
    fp = fingerprint(a)
    state = json.loads(STATE.read_text(encoding='utf-8')) if STATE.is_file() else {}
    if state.get('inputs') != fp:
        state = {'inputs': fp, 'done': [], 'hashes': {}}
    done, hashes = state['done'], state.setdefault('hashes', {})
    ucrt = MSYS / 'ucrt64'
    env = dict(os.environ, PYTHONUNBUFFERED='1', PYTHONIOENCODING='utf-8')
    if WIN:
        env['POKINATIVE_UCRT'] = str(ucrt)
    else:
        env.pop('POKINATIVE_UCRT', None)
        if ZIG.is_file():
            env.pop('POKINATIVE_LINUX_PREFIX', None)
        else:
            env['POKINATIVE_LINUX_PREFIX'] = str(LINUX_PREFIX)
    py = sys.executable
    actions = {
        'check': lambda: check(a),
        'toolchain': lambda: toolchain_msys2.fetch(MSYS, log=out) if WIN else linux_toolchain(),
        'extract': lambda: run('extract', [py, 'tools/extract.py'], env),
        'fonts': lambda: run('fonts', [py, 'tools/extract_fonts.py'] + (['--firmware', a.firmware] if a.firmware else []), env),
        'romfs': lambda: run('romfs', [py, 'tools/extract_romfs.py'], env),
        'dlc': lambda: run('dlc', [py, 'tools/extract_dlc.py'], env),
        'menu': menu,
        'fps': lambda: (run('fps', [py, 'tools/fps_patches.py'], env),
                        run('fps', [py, 'tools/sv_host_targets.py'], env)),
        'icon': lambda: icon(py, env) if WIN else out('LOG Linux launcher uses the bundled edition artwork'),
        'lift': lambda: lift_native(py, env),
        'build': lambda: build_native(py, env),
        'selftest': lambda: run('selftest', [EXE, '--selftest'], env),
        'shaders': lambda: shaders(env),
        'cleanup': lambda: None if a.keep else cleanup(),
    }
    steps = plan(state, fonts_source(a))
    out('PLAN ' + ','.join(steps))
    if not fonts_source(a):
        out('LOG no firmware given for an NSP or NUP base game: the game uses the free fallback fonts (Noto Sans '
            'CJK, Japanese included); the Nintendo button icons stay blank')
    for n, step in enumerate(steps, 1):
        out(f'STEP {n} {len(steps)} {step}')
        if step in done and step not in ('check', 'cleanup'):
            done.remove(step)   # running again: not done until it ends
            STATE.write_text(json.dumps(state), encoding='utf-8')
        try:
            actions[step]()
        except (StepError, RuntimeError, OSError) as e:
            if isinstance(e, InputError):
                out(f'INPUT {e.input} {e}')
            out(f'ERROR {step} {e}')
            sys.exit(1)
        if step not in done:
            done.append(step)
        if step in STEP_INPUTS:
            hashes[step] = inputs_hash(step)
        STATE.write_text(json.dumps(state), encoding='utf-8')
        if step == 'extract' or not INFO.is_file():
            write_info()
    out(f'DONE {EXE}')


if __name__ == '__main__':
    main()
