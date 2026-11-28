#!/usr/bin/env python3
"""The installer's build kit from the release build (build/kit): the runtime as objects, no game code.

    python3 -I tools/kit.py <build dir> <XenonRecomp binary> <kit dir>

bin/XenonRecomp     the recompiler (thirdparty/XenonRecomp with patches/xenonrecomp, arm64, macOS 15)
recomp/             config/hp5/*.toml (addresses and jump tables only) and ppc_context.h, XenonRecomp's inputs;
                    ppc.sha256: the SHA-256 of every file XenonRecomp makes from the USA default.xex (checked after it
                    runs on the player's Mac: the same code this kit was tested with)
include/            what the recompiled code includes besides itself: SIMDe and runtime/cpu's four force-includes
lib/                the runtime's objects (runtime/: the kernel, GPU, audio, input, UI; no recompiled code) and its
                    static libraries (XenonUtilsLite, o1heap, imgui, FFmpeg-XMA's libavcodec and libavutil: LGPL,
                    relinked on the player's Mac); link.txt = the build's link line with the recompiled code's archive
                    as @PPC@, the kit as @KIT@ and the app's Frameworks as @FW@; cflags.txt = the build's flags for the
                    recompiled code (include paths and force-includes as @KIT@ and @PPC@)
app/                the app without its program (scripts/macos/make_app.py's bundle: Frameworks with SDL3, the Vulkan
                    loader, glslang, SPIRV-Tools and MoltenVK, the licences, Info.plist; no icon: the installer makes it
                    from the player's disc, mac/make_icon.sh)
manifest_hp5.inc    the disc's file names, sizes and SHA-256 (runtime/install), for mac/import_disc.py
mac/build_game.sh recompiles the player's default.xex, compiles it with clang and links (on their Mac).
"""
import glob
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
XR = os.path.join(ROOT, 'thirdparty', 'XenonRecomp')
build, recomp, kit = (os.path.abspath(a) for a in sys.argv[1:4])
shutil.rmtree(kit, ignore_errors=True)
for d in ('bin', 'recomp/config/hp5', 'include/cpu', 'lib', 'app'):
    os.makedirs(os.path.join(kit, d))


def run(*args, **kw):
    return subprocess.run(args, check=True, capture_output=True, text=True, **kw).stdout


# the recompiler and its inputs
shutil.copy2(recomp, os.path.join(kit, 'bin', 'XenonRecomp'))
run('strip', os.path.join(kit, 'bin', 'XenonRecomp'))
for f in glob.glob(os.path.join(ROOT, 'config', 'hp5', '*.toml')):
    shutil.copy2(f, os.path.join(kit, 'recomp', 'config', 'hp5'))
shutil.copy2(os.path.join(XR, 'XenonUtils', 'ppc_context.h'), os.path.join(kit, 'recomp'))
shutil.copy2(os.path.join(ROOT, 'runtime', 'install', 'manifest_hp5.inc'), kit)

# the expected output: XenonRecomp run here on this Mac's USA default.xex (the one the release was tested with)
xex = os.path.join(ROOT, 'game-hp5', 'files', 'default.xex')
with tempfile.TemporaryDirectory() as t:
    os.makedirs(os.path.join(t, 'config', 'hp5'))
    os.makedirs(os.path.join(t, 'game-hp5', 'files'))
    os.makedirs(os.path.join(t, 'ppc-hp5'))
    for f in glob.glob(os.path.join(kit, 'recomp', 'config', 'hp5', '*')):
        shutil.copy2(f, os.path.join(t, 'config', 'hp5'))
    os.symlink(xex, os.path.join(t, 'game-hp5', 'files', 'default.xex'))
    log = run(os.path.join(kit, 'bin', 'XenonRecomp'), os.path.join(t, 'config', 'hp5', 'hp5.toml'),
              os.path.join(kit, 'recomp', 'ppc_context.h'))
    if 'FATAL' in log:
        raise SystemExit('kit.py: XenonRecomp reported FATAL errors')
    out = os.path.join(t, 'ppc-hp5')
    names = sorted(os.listdir(out))
    with open(os.path.join(kit, 'recomp', 'ppc.sha256'), 'w') as f:
        for n in names:
            f.write('%s  %s\n' % (hashlib.sha256(open(os.path.join(out, n), 'rb').read()).hexdigest(), n))
    ncpp = sum(n.endswith('.cpp') for n in names)

# what the recompiled code includes
shutil.copytree(os.path.join(XR, 'thirdparty', 'simde'), os.path.join(kit, 'include', 'simde'),
                ignore=shutil.ignore_patterns('test', '.git*', '*.md', 'meson*', 'CMakeLists.txt'))
for h in ('guest_tso.h', 'indirect.h', 'guest_time.h', 'guest_mmio.h'):
    shutil.copy2(os.path.join(ROOT, 'runtime', 'cpu', h), os.path.join(kit, 'include', 'cpu'))

cmds = run('ninja', '-C', build, '-t', 'commands', 'SpeedBreaker').strip().splitlines()
# the recompiled code's flags: the build's, its include paths and force-includes pointing into the kit
gen = shlex.split(next(c for c in cmds if c.endswith('/ppc_recomp.0.cpp')))
cflags, it = [], iter(gen[1:])
for a in it:
    if a in ('-MT', '-MF', '-o', '-c', '-isysroot'):
        next(it)
        continue
    if a == '-MD' or a.startswith(('-ffile-prefix-map', '-isysroot')):
        continue
    if a.startswith('-I'):
        p = a[2:]
        if p.endswith('ppc-hp5'):
            cflags.append('-I@PPC@')
        elif p.endswith('simde'):
            cflags.append('-I@KIT@/include/simde')
        continue                                  # XenonUtils: ppc_context.h is XenonRecomp's copy in @PPC@
    if a == '-include':
        cflags += ['-include', '@KIT@/include/cpu/' + os.path.basename(next(it))]
        continue
    cflags.append(a)
open(os.path.join(kit, 'lib', 'cflags.txt'), 'w').write('\n'.join(cflags) + '\n')

# the link line: the runtime's objects and libraries into lib/, the dylibs as the app's Frameworks
link = shlex.split(cmds[-1].split('&&')[1])
assert os.path.basename(link[0]).startswith('clang++'), link[0]
out, objs, seen = [], [], set()
for a in link[1:]:
    # the build's -O3 stays: Apple's clang passes it to the linker, which lays the code out by it (without it the
    # program came out 63 KB larger and unlike the tested one)
    if a in ('-arch', 'arm64', '-isysroot', '-o', 'runtime/hpootp') \
            or a.startswith(('-mmacosx-version-min', '-Wl,-search_paths_first', '-Wl,-headerpad', '-Wl,-rpath',
                             '/Library/Developer/', '/Applications/Xcode')):
        continue
    if a.endswith('.o'):
        name = a.split('SpeedBreaker.dir/')[-1].replace('/', '_')
        shutil.copy2(os.path.join(build, a), os.path.join(kit, 'lib', name))
        objs.append('@KIT@/lib/' + name)
    elif a.endswith('libNfsmwRecompLib.a'):
        out.append('@PPC@/libNfsmwRecompLib.a')           # built on the player's Mac
    elif a.endswith('.a'):
        p = a if os.path.isabs(a) else os.path.join(build, a)
        name = os.path.basename(p)
        assert name not in seen, name
        seen.add(name)
        shutil.copy2(p, os.path.join(kit, 'lib', name))
        out.append('@KIT@/lib/' + name)
    elif a.endswith('.dylib'):
        ident = run('otool', '-D', a).splitlines()[-1].strip()       # @rpath/libvulkan.1.dylib for libvulkan.dylib
        out.append('@FW@/' + os.path.basename(ident))
    else:
        out.append(a)
open(os.path.join(kit, 'lib', 'link.txt'), 'w').write('\n'.join(objs + out) + '\n')
# The objects and libraries as built (a release build has no debug information, and its source paths are mapped to
# ".": tests/dmg_no_game_code.sh checks for this Mac's home folder): the player's link then gives the tested program,
# byte for byte in its code. strip -S would change the code's layout.

# the app without its program: make_app.py's bundle of this build, the game's binary taken out
with tempfile.TemporaryDirectory() as t:
    print(run(sys.executable, '-I', os.path.join(ROOT, 'scripts', 'macos', 'make_app.py'), build, t,
              '--min-macos=15.0').strip())
    app = glob.glob(os.path.join(t, '*.app'))[0]
    os.remove(os.path.join(app, 'Contents', 'MacOS', 'hpootp'))
    shutil.rmtree(os.path.join(app, 'Contents', '_CodeSignature'), ignore_errors=True)
    shutil.copytree(app, os.path.join(kit, 'app', os.path.basename(app)), symlinks=True)
missing = [n[4:] for n in out if n.startswith('@FW@/')
           and not os.path.exists(os.path.join(kit, 'app', os.path.basename(app), 'Contents', 'Frameworks', n[5:]))]
if missing:
    raise SystemExit('kit.py: not in the app\'s Frameworks: ' + ', '.join(missing))
print(f'kit: {kit}: {len(objs)} objects, {len(seen)} libraries, {len(out)} link args, {len(cflags)} cflags, '
      f'{ncpp} recompiled sources expected')
