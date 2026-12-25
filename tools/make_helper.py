"""Steps behind the Makefile, so it needs no particular shell (cmd, PowerShell or Git Bash).

usage: python tools/make_helper.py <step>
  help       list the make targets
  deps       install what is missing (Git, Visual Studio Build Tools with C++) with
             winget, then clone PS2Recomp and PCSX2 at the pinned commits
  check      report every dependency; exit 1 if something required is missing
  build      configure if needed, then build WarriorsOrochi.exe and WarriorsOrochi-Setup.exe
  install    build, then refresh the player folder "Warriors Orochi" (keeps saves and settings)
  reinstall  after editing the code: update patches and build configuration, compile only
             what changed, replace the player folder's programs (keeps saves and settings)
  package    one zip with the program, the source and the logs, next to this folder
  player-zip one zip with the player folder only (no saves, settings or disc files)
  run        open the Setup from the player folder
"""
from pathlib import Path
import getpass, glob, os, re, shutil, subprocess, sys, zipfile

PORT = Path(__file__).resolve().parents[1]
VENDOR = PORT / 'vendor/PS2Recomp'
PCSX2 = PORT / 'thirdparty/pcsx2'
BUILD = PORT / 'build-tools'
RELEASE = BUILD / 'ps2xRuntime/Release'
PLAYER = PORT / 'Warriors Orochi'
LIBRARIES = PLAYER / 'programa'
ISO = None  # the active region's disc, set below from tools/region.py
PACKAGE = PORT.parent / 'Warriors Orochi Port - pacote completo.zip'
PLAYER_ZIP = PORT.parent / 'WarriorsOrochi-Port-Windows.zip'
PS2RECOMP = ('https://github.com/ran-j/PS2Recomp.git', 'eb8688b2fd191129f103a39543002c005b33409c')
PCSX2_PIN = ('https://github.com/PCSX2/pcsx2.git', 'fd9d310ccbb6b8b62c976da8886a3c8fd3a10ff3')
PROGRAMS = ('WarriorsOrochi.exe', 'WarriorsOrochi-Setup.exe')
VSWHERE = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'

MAKE_HELP = """make targets:
  make deps       install what is missing (Git, Visual Studio Build Tools with C++) and download
                  PS2Recomp and PCSX2 at the versions the port uses
  make check      check that every dependency is present
  make generate   read the ISO and generate the game code (needs the ISO next to this folder)
  make build      compile the game and the Setup
  make install    build + refresh the "Warriors Orochi" player folder (keeps saves and settings)
  make reinstall  after editing the code (also new .cpp files, patches, VU1 config): update the
                  build configuration, compile only what changed and replace the game's
                  programs (keeps saves and settings; the build is reused, not redone)
  make test       run the regression tests
  make package    one zip with the program, the source and the logs, to send to someone
  make run        open the Setup
  make all        deps, check, generate, install and test"""

sys.path.insert(0, str(PORT / 'tools'))
import program_libraries
import region
ISO = region.iso()


def say(text):
    print(f'[make] {text}', flush=True)


def run(args, **kwargs):
    say(' '.join(str(a) for a in args))
    subprocess.run([str(a) for a in args], check=True, **kwargs)


def output(args):
    try:
        return subprocess.run([str(a) for a in args], capture_output=True, text=True).stdout.strip()
    except OSError:
        return ''


# ---------------------------------------------------------------- detection

def visual_studio():
    """Install path of a Visual Studio 2022 with the x64 C++ compiler, or ''."""
    if not VSWHERE.exists():
        return ''
    return output([VSWHERE, '-latest', '-products', '*', '-version', '[17.0,18.0)',
                   '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'])


def cmake_path():
    found = shutil.which('cmake')
    if found:
        return found
    vs = visual_studio()
    candidate = Path(vs) / 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' if vs else None
    return str(candidate) if candidate and candidate.exists() else ''


def windows_sdk():
    roots = glob.glob(r'C:\Program Files (x86)\Windows Kits\10\Include\10.*')
    return sorted(roots)[-1].rsplit('\\', 1)[-1] if roots else ''


def head(repo):
    return output(['git', '-C', repo, 'rev-parse', 'HEAD'])


def pcsx2_included_in_repository():
    """True quando thirdparty/pcsx2 veio dentro do repositorio do port (pasta
    com os arquivos do PCSX2 ja corrigidos, mas sem um .git proprio). E o caso
    de quem clona o GitHub do port: nao ha o que baixar nem o que aplicar.
    Ex.: thirdparty/pcsx2/pcsx2/GS/GS.cpp existe e thirdparty/pcsx2/.git nao."""
    return (PCSX2 / 'pcsx2/GS/GS.cpp').exists() and not (PCSX2 / '.git').exists()


def pcsx2_patch_present_in_files(patch):
    """Sem .git nao da para usar "git apply --check -R": confere pelo conteudo.
    Para cada arquivo do patch, a primeira linha ADICIONADA (comecando com "+")
    tem que existir no arquivo. Ex.: 0002 adiciona "bool g_orochi_sprite_edge_inset"
    a GSRendererHW.cpp."""
    target, wanted = None, {}
    for line in patch.read_text(encoding='utf8').splitlines():
        if line.startswith('+++ b/'):
            target = line[6:]
        elif target and target not in wanted and line.startswith('+') and line[1:].strip():
            wanted[target] = line[1:].strip()
    return bool(wanted) and all((PCSX2 / name).exists() and text in (PCSX2 / name).read_text(encoding='utf8', errors='replace')
                                for name, text in wanted.items())


def pcsx2_patches_applied():
    patches = sorted((PORT / 'patches/pcsx2').glob('*.patch'))
    # PCSX2 dentro do repositorio (sem .git): confere pelo conteudo dos arquivos.
    if pcsx2_included_in_repository():
        return all(pcsx2_patch_present_in_files(p) for p in patches), len(patches)
    return all(subprocess.run(['git', '-C', str(PCSX2), 'apply', '--check', '-R', str(p)], capture_output=True).returncode == 0
               for p in patches), len(patches)


# The build's deepest file (a toml11 test inside build-tools/_deps) is about 185
# characters below this folder; Windows stops at 260, so git fails to check it out
# and the configure step fails at "Build step for toml11".
MAX_FOLDER_LENGTH = 60


def short_path_problem():
    length = len(str(PORT))
    if length <= MAX_FOLDER_LENGTH:
        return ''
    return (f'this folder path has {length} characters, the build needs at most {MAX_FOLDER_LENGTH}: '
            'move the folder to a short path such as C:\\WO (the ISO goes next to it, e.g. '
            f'C:\\{ISO.name})')


def pathcheck():
    problem = short_path_problem()
    if problem:
        sys.exit(f'[make] {problem}')


def checks():
    """(name, ok, detail, required) for every dependency."""
    rows = []
    problem = short_path_problem()
    rows.append(('Short folder path', not problem, problem or f'{len(str(PORT))} characters', True))
    v = sys.version_info
    rows.append(('Python 3.12+', v >= (3, 12), f'{v.major}.{v.minor}.{v.micro}', True))
    git = output(['git', '--version'])
    rows.append(('Git', bool(git), git or 'not found: make deps', True))
    vs = visual_studio()
    rows.append(('Visual Studio 2022 C++', bool(vs), vs or 'not found: make deps', True))
    cm = cmake_path()
    rows.append(('CMake', bool(cm), output([cm, '--version']).splitlines()[0] if cm else 'not found (comes with Visual Studio)', True))
    sdk = windows_sdk()
    rows.append(('Windows 10/11 SDK', bool(sdk), sdk or 'not found (comes with the Visual Studio C++ tools)', True))
    ps2 = head(VENDOR) if (VENDOR / '.git').exists() else ''
    rows.append(('PS2Recomp', ps2 == PS2RECOMP[1], ps2[:12] + (' (pinned)' if ps2 == PS2RECOMP[1] else ' (other commit)') if ps2 else 'missing: make deps', True))
    pc = head(PCSX2) if (PCSX2 / '.git').exists() else ''
    # Linha original desativada: so aceitava um clone git do PCSX2. Agora o PCSX2
    # que vem dentro do repositorio do port (sem .git) tambem conta.
    # rows.append(('PCSX2', pc == PCSX2_PIN[1], pc[:12] + (' (pinned)' if pc == PCSX2_PIN[1] else ' (other commit)') if pc else 'missing: make deps', True))
    if pcsx2_included_in_repository():
        rows.append(('PCSX2', True, 'included in this repository', True))
    else:
        rows.append(('PCSX2', pc == PCSX2_PIN[1], pc[:12] + (' (pinned)' if pc == PCSX2_PIN[1] else ' (other commit)') if pc else 'missing: make deps', True))
    # Linha original desativada: a checagem dos patches tambem vale sem .git.
    # if pc:
    if pc or pcsx2_included_in_repository():
        ok, count = pcsx2_patches_applied()
        rows.append(('PCSX2 port patches', ok, f'{count} applied' if ok else 'not applied: make deps', True))
    rows.append(('Game ISO', ISO.exists(), f'{ISO.name} next to this folder' if ISO.exists() else f'put "{ISO.name}" next to this folder', True))
    rows.append(('Generated game code', (PORT / 'generated').exists(), 'present' if (PORT / 'generated').exists() else 'missing: make generate', False))
    configured = (BUILD / 'ps2xRuntime/ps2EntryRunner.vcxproj').exists()
    rows.append(('Game build configured', configured, 'yes' if configured else 'not yet: make install configures it', False))
    rows.append(('Player folder', (PLAYER / PROGRAMS[0]).exists(), 'yes' if (PLAYER / PROGRAMS[0]).exists() else 'not yet: make install', False))
    # O renderizador PCSX2 entra no programa? (pcsx2-resources so existe com ele)
    has_pcsx2 = (PLAYER / 'pcsx2-resources').exists()
    rows.append(('PCSX2 renderer in the game', has_pcsx2,
                 'yes' if has_pcsx2 else 'not yet: make install (it reconfigures with the PCSX2 renderer)', False))
    return rows


# ---------------------------------------------------------------- steps

def check():
    rows = checks()
    width = max(len(r[0]) for r in rows)
    for name, ok, detail, required in rows:
        mark = 'OK' if ok else ('FALTA' if required else 'ainda nao')
        print(f'  {mark:9s} {name:{width}s}  {detail}')
    missing = [r[0] for r in rows if r[3] and not r[1]]
    if missing:
        sys.exit(f'[make] missing: {", ".join(missing)}')
    say('all required dependencies are present')


def winget_install(package, *extra):
    if not shutil.which('winget'):
        sys.exit(f'[make] winget is not available; install {package} by hand')
    run(['winget', 'install', '--id', package, '-e', '--accept-source-agreements', '--accept-package-agreements', *extra])


def clone(path, url, commit):
    if (path / '.git').exists():
        if head(path) != commit:
            run(['git', '-C', path, 'fetch', 'origin'])
            run(['git', '-C', path, 'checkout', commit])
        else:
            say(f'{path.relative_to(PORT)} already at {commit[:12]}')
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    run(['git', 'clone', url, path])
    run(['git', '-C', path, 'checkout', commit])


def deps():
    if not output(['git', '--version']):
        winget_install('Git.Git')
        os.environ['PATH'] += os.pathsep + r'C:\Program Files\Git\cmd'
    if not visual_studio():
        say('installing Visual Studio 2022 Build Tools with C++ (large download; Windows may ask for permission)')
        winget_install('Microsoft.VisualStudio.2022.BuildTools', '--override',
                       '--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')
    clone(VENDOR, *PS2RECOMP)
    # Linhas originais desativadas (o clone e o laco de patches agora so rodam
    # quando o PCSX2 nao veio dentro do repositorio):
    # clone(PCSX2, *PCSX2_PIN)
    # for patch in sorted((PORT / 'patches/pcsx2').glob('*.patch')):
    # PCSX2 dentro do repositorio (sem .git): ja vem com os patches; clonar por
    # cima de uma pasta existente falharia ("already exists and is not empty").
    if pcsx2_included_in_repository():
        ok, count = pcsx2_patches_applied()
        say(f'PCSX2 is included in this repository ({count} port patches {"present" if ok else "NOT all present"})')
    else:
        clone(PCSX2, *PCSX2_PIN)
    for patch in sorted((PORT / 'patches/pcsx2').glob('*.patch')) if not pcsx2_included_in_repository() else []:
        applied = subprocess.run(['git', '-C', str(PCSX2), 'apply', '--check', '-R', str(patch)], capture_output=True).returncode == 0
        if not applied:
            run(['git', '-C', PCSX2, 'apply', patch])
    say('dependencies ready. FFmpeg, raylib and the other libraries are downloaded by the build itself, '
        'which also applies the PS2Recomp patches.')


def pcsx2_renderer_disabled_in_cache():
    """True se build-tools/CMakeCache.txt tem o PCSX2 desligado.
    Ex.: a linha "OROCHI_PCSX2_GS:BOOL=OFF" -> True; "...=ON" ou cache
    ausente -> False."""
    cache = BUILD / 'CMakeCache.txt'
    return cache.exists() and 'OROCHI_PCSX2_GS:BOOL=OFF' in cache.read_text(encoding='utf8', errors='replace')


def build():
    pathcheck()
    if not (PORT / 'generated').exists():
        sys.exit('[make] no generated game code yet: run "make generate" first (needs the ISO next to this folder)')
    # "make generate" leaves a tools-only configuration (no game project); the
    # game build needs the native one, configured once.
    # Linha original desativada: alem de configurar quando falta o projeto do
    # jogo, agora tambem reconfigura quando o cache foi criado sem o PCSX2
    # (OROCHI_PCSX2_GS:BOOL=OFF, padrao antigo): sem isso o build continuaria
    # sem o renderizador PCSX2 e o Setup travado em "Proprio do port".
    # if not (BUILD / 'ps2xRuntime/ps2EntryRunner.vcxproj').exists():
    if not (BUILD / 'ps2xRuntime/ps2EntryRunner.vcxproj').exists() or pcsx2_renderer_disabled_in_cache():
        run([sys.executable, PORT / 'tools/workflow.py', 'configure-native'], cwd=PORT)
    run([cmake_path() or 'cmake', '--build', BUILD, '--config', 'Release', '--target', 'ps2EntryRunner', 'orochi_setup', '--parallel'])
    for name in PROGRAMS:
        if not (RELEASE / name).exists():
            sys.exit(f'[make] {name} was not built')
    say(f'built: {RELEASE.relative_to(PORT)}')


def runtime_folders():
    # The Visual C++ runtime goes with the programs, so another PC needs no installer.
    vs = visual_studio()
    roots = glob.glob(os.path.join(vs, r'VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT')) if vs else []
    if not roots:
        say('Visual C++ runtime DLLs not found; the programs will need the Visual C++ installer')
    return [Path(root) for root in sorted(roots)[-1:]]


def install_shader_cache_seed():
    """Extrai assets/shader-cache-seed.zip (2 MB; 41 MB extraido) para
    "Warriors Orochi/programa/shader-cache-seed". Na primeira abertura, o jogo copia
    esses shaders ja compilados para data/shader-cache (src/pcsx2_gs_bridge.cpp,
    seedShaderCacheWhenEmpty) e nao trava compilando shaders na primeira
    batalha. Sem o zip, nada acontece (os shaders so compilam na hora)."""
    seed_zip = PORT / 'assets/shader-cache-seed.zip'
    if not seed_zip.exists():
        return
    target = LIBRARIES / 'shader-cache-seed'
    target.mkdir(exist_ok=True)
    with zipfile.ZipFile(seed_zip) as archive:
        for name in archive.namelist():
            if '/' in name or '\\' in name or name.startswith('.'):
                continue  # so os dois arquivos do cache, nada de caminhos
            (target / name).write_bytes(archive.read(name))
    say(f'shader cache seed ready: {target.relative_to(PORT)}')


def install(build_first=True):
    if build_first:
        build()
    # At the top only what the player opens: the two programs and LEIA-ME.txt. Their
    # libraries, resources and licenses go in "programa", saves and settings in "data".
    libraries = program_libraries.write(RELEASE, runtime_folders())
    LIBRARIES.mkdir(parents=True, exist_ok=True)
    for name in PROGRAMS:
        shutil.copy2(RELEASE / name, PLAYER / name)
    for name in [*libraries, f'{LIBRARIES.name}.manifest']:
        shutil.copy2(RELEASE / LIBRARIES.name / name, LIBRARIES / name)
    if (RELEASE / 'pcsx2-resources').exists():
        shutil.copytree(RELEASE / 'pcsx2-resources', LIBRARIES / 'pcsx2-resources', dirs_exist_ok=True)
    install_shader_cache_seed()
    (LIBRARIES / 'licencas').mkdir(exist_ok=True)
    for name in ('LICENSE', 'NOTICES.md'):
        shutil.copy2(PORT / name, LIBRARIES / 'licencas' / name)
    # The settings used to be beside the programs; the programs move them too.
    old, settings = PLAYER / 'orochi-settings.ini', PLAYER / 'data/orochi-settings.ini'
    if old.exists() and not settings.exists():
        settings.parent.mkdir(exist_ok=True)
        old.replace(settings)
    shutil.copy2(PORT / 'assets/player/BIBLIOTECAS.txt', LIBRARIES / 'licencas/BIBLIOTECAS.txt')
    shutil.copy2(PORT / 'assets/player/LEIA-ME.txt', PLAYER / 'LEIA-ME.txt')
    say(f'player folder ready (2 programs, {len(libraries)} libraries): {PLAYER}')


# The player folder: what "make reinstall" keeps (settings, saves and screenshots in
# data/, a disc image someone put there); the rest are programs it replaces.
KEEP_IN_PLAYER = {'data', 'orochi-settings.ini'}


def remove(path):
    """Delete a file or folder tree, read-only files included (git objects)."""
    def writable(function, name, *_):
        os.chmod(name, 0o666)
        function(name)
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path, onexc=writable)
    elif path.exists() or path.is_symlink():
        os.chmod(path, 0o666)
        path.unlink()


def programs_running():
    """The port's programs open right now from this folder (a copy elsewhere does not matter)."""
    names = ','.join(Path(name).stem for name in PROGRAMS)
    listing = output(['powershell', '-NoProfile', '-Command', f'(Get-Process {names} -ErrorAction SilentlyContinue).Path'])
    paths = [Path(line.strip()) for line in listing.splitlines() if line.strip()]
    return sorted({p.name for p in paths if p.is_relative_to(PORT)})


def refresh_pcsx2_patches():
    """Put PCSX2 back to the pinned commit plus this source's patches (they may have changed)."""
    patches = sorted((PORT / 'patches/pcsx2').glob('*.patch'))
    if pcsx2_patches_applied()[0]:
        say('PCSX2 already matches the port patches')
        return
    files = sorted({name for p in patches for name in
                    re.findall(r'^\+\+\+ b/(.+)$', p.read_text(encoding='utf8'), flags=re.M)})
    run(['git', '-C', PCSX2, 'checkout', PCSX2_PIN[1], '--', *files])
    for patch in patches:
        run(['git', '-C', PCSX2, 'apply', patch])


def reinstall():
    """Incremental reinstall after editing the code: bring the patches and the build
    configuration up to date (new .cpp files, VU1 translations, game patches), compile
    only what changed, then replace the player folder's programs with the new ones.
    Nothing else is deleted: the build, the generated game code, saves and settings stay."""
    pathcheck()
    if not (PORT / 'generated').exists():
        sys.exit('[make] no generated game code yet: run "make generate" first (needs the ISO next to this folder)')
    running = programs_running()
    if running:
        sys.exit(f'[make] close {" and ".join(running)} first')
    refresh_pcsx2_patches()
    # Re-run CMake on the existing build: it picks up new or removed source files and
    # the PS2Recomp patches; unchanged files keep their compiled objects.
    run([sys.executable, PORT / 'tools/workflow.py', 'configure-native'], cwd=PORT)
    build()
    old = [p for p in sorted(PLAYER.iterdir())
           if p.name.lower() not in KEEP_IN_PLAYER and p.suffix.lower() != '.iso'] if PLAYER.exists() else []
    for item in old:
        remove(item)
    say(f'replaced {len(old)} old program files in the player folder (data/ and settings kept)')
    install(build_first=False)


def personal_markers():
    user = getpass.getuser().lower()
    home = str(Path.home()).lower()
    return [m.encode() for m in {user, home, home.replace('\\', '/')} if len(m) >= 4]


def package():
    if not (PLAYER / PROGRAMS[0]).exists():
        sys.exit('[make] no player folder yet: run "make install"')
    markers = personal_markers()
    top = 'warriors-orochi-port'
    skipped, count = [], 0
    temporary = PACKAGE.with_name(PACKAGE.name + '.tmp')
    with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        def add(path, name):
            nonlocal count
            data = path.read_bytes()
            if any(m in data.lower() for m in markers):
                skipped.append(name)
                return
            z.writestr(name, data)
            count += 1

        add(PORT / 'assets/package/LEIA-ME-PRIMEIRO.txt', f'{top}/LEIA-ME-PRIMEIRO.txt')
        # The program: no saves, settings, logs or files read from the disc (data/).
        for root, dirs, files in os.walk(PLAYER):
            if Path(root) == PLAYER:
                dirs[:] = [d for d in dirs if d.lower() != 'data']
            for f in files:
                if f.lower() in ('orochi-settings.ini', 'port.log') or f.lower().endswith(('.iso', '.pdb')):
                    continue
                p = Path(root) / f
                add(p, f'{top}/{PLAYER.name}/{p.relative_to(PLAYER).as_posix()}')
        # The source: never the game, its generated code, builds or dependencies.
        skip_dirs = {'build-tools', 'local', 'generated', 'vendor', 'thirdparty', 'logs', 'relatorios',
                     'Warriors Orochi', '__pycache__', '.git'}
        for root, dirs, files in os.walk(PORT):
            dirs[:] = [d for d in dirs if d not in skip_dirs]
            for f in files:
                if os.path.splitext(f)[1].lower() in ('.iso', '.bin', '.elf', '.exe', '.dll', '.pdb', '.ilk', '.chd', '.pyc', '.tmp'):
                    continue
                p = Path(root) / f
                add(p, f'{top}/codigo-fonte/{p.relative_to(PORT).as_posix()}')
        add(PORT / 'assets/package/COMPILAR.txt', f'{top}/codigo-fonte/COMPILAR.txt')
        # Logs of this PC, for comparison.
        if (PLAYER / 'data/port.log').exists():
            add(PLAYER / 'data/port.log', f'{top}/logs/port-ultima-execucao.log')
        if (PORT / 'logs').exists():
            for log in sorted((PORT / 'logs').glob('*.log')):
                add(log, f'{top}/logs/{log.name}')
    os.replace(temporary, PACKAGE)
    say(f'{PACKAGE}: {count} files, {PACKAGE.stat().st_size >> 20} MB')
    if skipped:
        say(f'left out because they name this PC or its user: {", ".join(skipped)}')


def player_zip():
    """The player folder alone, as someone would download it: no saves, settings or files
    read from the disc. The programs hold the game's own code, translated, so where this
    zip may be shared is the project owner's decision (NOTICES.md)."""
    names = [*PROGRAMS, 'LEIA-ME.txt']
    files = [PLAYER / name for name in names] + sorted(p for p in LIBRARIES.rglob('*') if p.is_file())
    if not all(p.exists() for p in files):
        sys.exit('[make] no player folder yet: run "make install"')
    markers = personal_markers()
    named = [p.name for p in files if any(m in p.read_bytes().lower() for m in markers)]
    if named:
        sys.exit(f'[make] these name this PC or its user: {", ".join(named)}')
    temporary = PLAYER_ZIP.with_name(PLAYER_ZIP.name + '.tmp')
    with zipfile.ZipFile(temporary, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in files:
            z.write(p, f'{PLAYER.name}/{p.relative_to(PLAYER).as_posix()}')
    os.replace(temporary, PLAYER_ZIP)
    say(f'{PLAYER_ZIP}: {len(files)} files, {PLAYER_ZIP.stat().st_size >> 20} MB')


def run_setup():
    setup = PLAYER / PROGRAMS[1]
    if not setup.exists():
        sys.exit('[make] no player folder yet: run "make install"')
    subprocess.Popen([str(setup)], cwd=PLAYER)


if __name__ == '__main__':
    steps = {'help': lambda: print(MAKE_HELP), 'pathcheck': pathcheck, 'deps': deps, 'check': check, 'build': build, 'install': install,
             'reinstall': reinstall, 'package': package, 'player-zip': player_zip, 'run': run_setup}
    if len(sys.argv) != 2 or sys.argv[1] not in steps:
        sys.exit(__doc__)
    try:
        steps[sys.argv[1]]()
    except PermissionError as error:
        sys.exit(f'[make] {error.filename or "a file"} is in use: close the game and the Setup, then run it again')
    except subprocess.CalledProcessError as error:
        sys.exit(f'[make] step failed ({error.returncode}): {" ".join(map(str, error.cmd))}')
