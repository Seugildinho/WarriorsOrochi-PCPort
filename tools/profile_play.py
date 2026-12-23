"""Profile the port while someone plays: where does the time go when it slows down?

Starts "Warriors Orochi\\WarriorsOrochi.exe" as the Setup left it (or attaches to one
already running) and, about 200 times a second, notes which function every thread
is in (it reads each thread's instruction pointer: no debugger, no pauses the
player would notice). When the game closes it writes relatorios/perfil-<date>.txt:

  - each thread's share of the time, busy or waiting, and its busiest functions;
  - the same for the slow seconds only: the port logs "[Orochi:speed]" for every
    second below 57 VBlanks (data/port.log), on the same clock as this tool.

Generated game functions are named FUN_<PS2 address> / orochi_block_<address>.
Names come from WarriorsOrochi.pdb of the build (build-tools/ps2xRuntime/Release),
which must be the build that is running (the tool checks the PE timestamp).

    python tools/profile_play.py              start the game and profile until it closes
    python tools/profile_play.py --attach     profile a game that is already running
    python tools/profile_play.py --seconds 120 --rate 200
"""
from pathlib import Path
import argparse, collections, ctypes, datetime, os, re, struct, subprocess, sys, time
from ctypes import wintypes

PORT = Path(__file__).resolve().parents[1]
GAME = PORT / 'Warriors Orochi'
BUILD_EXE = PORT / 'build-tools/ps2xRuntime/Release/WarriorsOrochi.exe'

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
TH32CS_SNAPTHREAD = 0x4
THREAD_ACCESS = 0x0002 | 0x0008 | 0x0040 | 0x0800  # suspend/resume, get context, query info, limited info
PROCESS_ACCESS = 0x0400 | 0x0010 | 0x1000          # query info, vm read, limited info
CONTEXT_CONTROL = 0x00100001
WAIT_NAMES = re.compile(r'(Zw|Nt)(WaitFor|Delay|RemoveIoCompletion|UserMsgWait|UserGetMessage|SignalAndWait|'
                        r'ReplyWaitReceive|AlpcSendWaitReceive)|WaitForAlertByThreadId|GetQueuedCompletionStatus')


class THREADENTRY32(ctypes.Structure):
    _fields_ = [('dwSize', wintypes.DWORD), ('cntUsage', wintypes.DWORD), ('th32ThreadID', wintypes.DWORD),
                ('th32OwnerProcessID', wintypes.DWORD), ('tpBasePri', wintypes.LONG), ('tpDeltaPri', wintypes.LONG),
                ('dwFlags', wintypes.DWORD)]


class MODULEINFO(ctypes.Structure):
    _fields_ = [('lpBaseOfDll', ctypes.c_void_p), ('SizeOfImage', wintypes.DWORD), ('EntryPoint', ctypes.c_void_p)]


class SYMBOL_INFOW(ctypes.Structure):
    _fields_ = [('SizeOfStruct', wintypes.ULONG), ('TypeIndex', wintypes.ULONG), ('Reserved', ctypes.c_uint64 * 2),
                ('Index', wintypes.ULONG), ('Size', wintypes.ULONG), ('ModBase', ctypes.c_uint64),
                ('Flags', wintypes.ULONG), ('Value', ctypes.c_uint64), ('Address', ctypes.c_uint64),
                ('Register', wintypes.ULONG), ('Scope', wintypes.ULONG), ('Tag', wintypes.ULONG),
                ('NameLen', wintypes.ULONG), ('MaxNameLen', wintypes.ULONG), ('Name', wintypes.WCHAR * 512)]


k32.OpenThread.restype = wintypes.HANDLE
k32.OpenProcess.restype = wintypes.HANDLE
k32.CloseHandle.argtypes = [wintypes.HANDLE]
k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
k32.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
k32.GetThreadContext.argtypes = [wintypes.HANDLE, ctypes.c_void_p]
k32.SuspendThread.argtypes = [wintypes.HANDLE]
k32.ResumeThread.argtypes = [wintypes.HANDLE]
k32.K32EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.HMODULE), wintypes.DWORD,
                                        ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
k32.K32GetModuleInformation.argtypes = [wintypes.HANDLE, wintypes.HMODULE, ctypes.POINTER(MODULEINFO), wintypes.DWORD]
k32.K32GetModuleFileNameExW.argtypes = [wintypes.HANDLE, wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]
k32.GetThreadTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4


def pe_timestamp(path):
    data = Path(path).read_bytes()[:4096]
    return struct.unpack_from('<I', data, struct.unpack_from('<I', data, 0x3C)[0] + 8)[0]


class Symbols:
    """dbghelp over the target's modules, loaded at their real bases (no attaching)."""

    def __init__(self, process, exe_override):
        self.dbg = ctypes.WinDLL('dbghelp.dll')
        self.handle = wintypes.HANDLE(0x0BADD)
        self.process = process
        self.exe_override = exe_override
        self.dbg.SymSetOptions(0x2)  # undecorated names; no deferred loads (they never load here)
        self.dbg.SymInitializeW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.BOOL]
        self.dbg.SymInitializeW(self.handle, str(exe_override.parent) if exe_override else None, False)
        self.dbg.SymLoadModuleExW.restype = ctypes.c_uint64
        self.dbg.SymLoadModuleExW.argtypes = [wintypes.HANDLE, wintypes.HANDLE, wintypes.LPCWSTR, wintypes.LPCWSTR,
                                              ctypes.c_uint64, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
        self.dbg.SymFromAddrW.argtypes = [wintypes.HANDLE, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64),
                                          ctypes.POINTER(SYMBOL_INFOW)]
        self.modules = []  # (base, end, name)
        self.cache = {}

    def refresh_modules(self):
        handles = (wintypes.HMODULE * 1024)()
        needed = wintypes.DWORD()
        if not k32.K32EnumProcessModulesEx(self.process, handles, ctypes.sizeof(handles), ctypes.byref(needed), 3):
            return
        known = {base for base, _, _ in self.modules}
        for module in handles[:needed.value // ctypes.sizeof(wintypes.HMODULE)]:
            info = MODULEINFO()
            if not module or not k32.K32GetModuleInformation(self.process, module, ctypes.byref(info), ctypes.sizeof(info)):
                continue
            base = info.lpBaseOfDll
            if base in known:
                continue
            path = ctypes.create_unicode_buffer(1024)
            k32.K32GetModuleFileNameExW(self.process, module, path, 1024)
            name = Path(path.value).name
            load = path.value
            if self.exe_override and name.lower() == 'warriorsorochi.exe':
                load = str(self.exe_override)
            self.dbg.SymLoadModuleExW(self.handle, None, load, None, base, info.SizeOfImage, None, 0)
            self.modules.append((base, base + info.SizeOfImage, name))
            self.cache.clear()

    def name(self, address):
        cached = self.cache.get(address)
        if cached:
            return cached
        module = next((m for b, e, m in self.modules if b <= address < e), None)
        symbol = SYMBOL_INFOW(SizeOfStruct=88, MaxNameLen=512)
        displacement = ctypes.c_uint64()
        if self.dbg.SymFromAddrW(self.handle, address, ctypes.byref(displacement), ctypes.byref(symbol)):
            result = f'{Path(module).stem if module else "?"}!{symbol.Name}'
        else:
            result = f'{module or "?"}+?'
        self.cache[address] = result
        return result


def find_process(name='WarriorsOrochi.exe'):
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {name}', '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True).stdout
    match = re.search(r'"[^"]+","(\d+)"', out)
    return int(match.group(1)) if match else None


def thread_ids(pid):
    snapshot = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    entry = THREADENTRY32(dwSize=ctypes.sizeof(THREADENTRY32))
    ids = []
    if k32.Thread32First(snapshot, ctypes.byref(entry)):
        while True:
            if entry.th32OwnerProcessID == pid:
                ids.append(entry.th32ThreadID)
            if not k32.Thread32Next(snapshot, ctypes.byref(entry)):
                break
    k32.CloseHandle(snapshot)
    return ids


def thread_cpu_seconds(handle, query=k32.GetThreadTimes):
    times = [wintypes.FILETIME() for _ in range(4)]
    if not query(handle, *[ctypes.byref(t) for t in times]):
        return 0.0
    kernel = (times[2].dwHighDateTime << 32) | times[2].dwLowDateTime
    user = (times[3].dwHighDateTime << 32) | times[3].dwLowDateTime
    return (kernel + user) / 1e7


def process_cpu():
    """{pid: (cpu seconds, name)} of every process this user can look at."""
    pids, needed, out = (wintypes.DWORD * 4096)(), wintypes.DWORD(), {}
    k32.K32EnumProcesses(pids, ctypes.sizeof(pids), ctypes.byref(needed))
    for pid in pids[:needed.value // 4]:
        handle = k32.OpenProcess(0x1000, False, pid) if pid else None
        if not handle:
            continue
        times, path, size = [wintypes.FILETIME() for _ in range(4)], ctypes.create_unicode_buffer(1024), wintypes.DWORD(1024)
        if (k32.GetProcessTimes(handle, *[ctypes.byref(t) for t in times])
                and k32.QueryFullProcessImageNameW(handle, 0, path, ctypes.byref(size))):
            out[pid] = (sum((t.dwHighDateTime << 32) | t.dwLowDateTime for t in times[2:]) / 1e7, Path(path.value).name)
        k32.CloseHandle(handle)
    return out


def system_busy_seconds():
    """CPU seconds spent by everything since Windows started, idle time left out."""
    idle, kernel, user = (wintypes.FILETIME() for _ in range(3))
    k32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user))
    idle, kernel, user = (((t.dwHighDateTime << 32) | t.dwLowDateTime) / 1e7 for t in (idle, kernel, user))
    return kernel + user - idle  # Windows counts idle inside kernel


def others_load(before, after, seconds, game):
    """(share of the whole processor used by programs other than the game, "name 40%, ..." of the busiest)."""
    use = collections.Counter()
    for pid, (cpu, name) in after.items():
        if pid not in (game, os.getpid()):
            use[name] += max(0.0, cpu - before.get(pid, (0.0,))[0])
    whole = seconds * (os.cpu_count() or 1) / 100
    return (sum(use.values()) / whole,
            ', '.join(f'{name} {cpu / whole:.0f}%' for name, cpu in use.most_common(3) if cpu / whole >= 2))


# Measured on 23/12/2026: a video render in the background makes the game's main thread
# 3 to 4 times slower (memory and cache; no priority helps), so such a test says nothing.
BUSY_PERCENT = 15


def thread_description(handle):
    try:
        text = ctypes.c_wchar_p()
        if k32.GetThreadDescription(handle, ctypes.byref(text)) >= 0 and text.value:
            value = text.value
            k32.LocalFree(text)
            return value
    except AttributeError:
        pass
    return ''


def category(name):
    """What a function of the port is for: the flat lists of names hide the totals."""
    module, _, function = name.partition('!')
    if module != 'WarriorsOrochi':
        return 'Windows, driver e bibliotecas'
    if 'Spu2' in function:
        return 'som (SPU2)'
    if 'iop::' in function:
        return 'processador de som (IOP)'
    if re.search(r'FUN_|orochi_block|_0x[0-9a-f]+$', function):
        return 'codigo do jogo'
    if re.search(r'VU1|vu[A-Z]|fmac', function):
        return 'VU0/VU1'
    if re.search(r'^GS|isa_native|^GSState|Pcsx2', function):
        return 'desenho (GS)'
    if re.search(r'PS2Memory|Load\d|Store\d|inRange|Ps2Fast', function):
        return 'acesso a memoria'
    return 'resto do port'


def slow_windows(log):
    """[(start, end)] in perf_counter milliseconds, from the port's slow-second lines."""
    windows = []
    if log.exists():
        for line in log.read_text(encoding='utf8', errors='replace').splitlines():
            match = re.search(r'\[Orochi:speed\] vsyncs=(\d+) vsync=\d+ at=([\d.]+(?:[eE][+-]?\d+)?)(?: frames=(\d+))?', line)
            if match:
                end = float(match.group(2))
                windows.append((end - 1000.0, end, int(match.group(1)), int(match.group(3) or -1)))
    return windows


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--attach', action='store_true', help='profile a WarriorsOrochi.exe already running')
    parser.add_argument('--seconds', type=float, default=0, help='stop after this long (default: when the game closes)')
    parser.add_argument('--rate', type=float, default=200, help='samples per second (default 200)')
    parser.add_argument('--exe', type=Path, default=BUILD_EXE, help='WarriorsOrochi.exe whose .pdb names the functions')
    parser.add_argument('--log', type=Path, default=GAME / 'data/port.log',
                        help='log with the [Orochi:speed] lines (default: the game folder\'s data/port.log)')
    args = parser.parse_args()

    first = process_cpu()
    time.sleep(1.0)
    load, names_busy = others_load(first, process_cpu(), 1.0, None)
    if load >= BUSY_PERCENT and not args.attach:
        print(f'\nATENCAO: outros programas estao usando {load:.0f}% do processador ({names_busy}).\n'
              'O jogo vai ficar lento por causa deles e a medicao nao vai valer.\n'
              'Espere terminarem e abra este atalho de novo.\n')
        if input('Quer jogar mesmo assim? (s/N) ').strip().lower() not in ('s', 'sim'):
            return
    game = None
    if args.attach:
        pid = find_process()
        if not pid:
            sys.exit('WarriorsOrochi.exe is not running')
    else:
        game = subprocess.Popen([str(GAME / 'WarriorsOrochi.exe')], cwd=str(GAME))
        pid = game.pid
        time.sleep(2.0)
    process = k32.OpenProcess(PROCESS_ACCESS, False, pid)
    if not process:
        sys.exit(f'could not open process {pid}')
    image = ctypes.create_unicode_buffer(1024)
    size = wintypes.DWORD(1024)
    k32.QueryFullProcessImageNameW(process, 0, image, ctypes.byref(size))
    running_exe = Path(image.value) if image.value else GAME / 'WarriorsOrochi.exe'
    exe = args.exe if args.exe.exists() and args.exe.with_suffix('.pdb').exists() else None
    warning = ''
    if exe and running_exe.exists() and pe_timestamp(running_exe) != pe_timestamp(exe):
        warning = 'AVISO: o WarriorsOrochi.exe em uso nao e o mesmo build do PDB; os nomes podem estar errados.'
        print(warning)
    symbols = Symbols(process, exe)

    print(f'[perfil] medindo o processo {pid} a {args.rate:.0f} amostras/s; feche o jogo para gerar o relatorio')
    handles, descriptions, cpu_start = {}, {}, {}
    samples = collections.Counter()       # (tid, rip) -> count, every sample
    timeline = []                          # (t_ms, tid, rip) of busy-looking samples, for the slow seconds
    context = ctypes.create_string_buffer(1232 + 16)
    aligned = (ctypes.addressof(context) + 15) & ~15
    ctypes.c_uint32.from_address(aligned + 0x30).value = CONTEXT_CONTROL
    interval = 1.0 / args.rate
    cpu_before, busy_before = process_cpu(), system_busy_seconds()
    started = time.perf_counter()
    next_refresh = 0.0
    total_ticks = 0
    try:
        while True:
            now = time.perf_counter()
            if args.seconds and now - started > args.seconds:
                break
            if game and game.poll() is not None:
                break
            if not game and k32.WaitForSingleObject(process, 0) == 0:
                break
            if now >= next_refresh:
                next_refresh = now + 1.0
                symbols.refresh_modules()
                for tid in thread_ids(pid):
                    if tid not in handles:
                        handle = k32.OpenThread(THREAD_ACCESS, False, tid)
                        if handle:
                            handles[tid] = handle
                            descriptions[tid] = thread_description(handle)
                            cpu_start[tid] = thread_cpu_seconds(handle)
            t_ms = now * 1000.0
            for tid, handle in handles.items():
                if k32.SuspendThread(handle) == 0xFFFFFFFF:
                    continue
                ctypes.c_uint32.from_address(aligned + 0x30).value = CONTEXT_CONTROL
                ok = k32.GetThreadContext(handle, aligned)
                k32.ResumeThread(handle)
                if ok:
                    rip = ctypes.c_uint64.from_address(aligned + 0xF8).value
                    samples[(tid, rip)] += 1
                    timeline.append((t_ms, tid, rip))
            total_ticks += 1
            # Keep about the last 20 minutes of the timeline.
            if len(timeline) > 20_000_000:
                del timeline[:5_000_000]
            sleep = interval - (time.perf_counter() - now)
            if sleep > 0:
                time.sleep(sleep)
    except KeyboardInterrupt:
        pass
    elapsed = time.perf_counter() - started
    _, names_busy = others_load(cpu_before, process_cpu(), max(elapsed, 1), pid)
    # From the whole machine: a program that closed during the test still counts.
    game_cpu = thread_cpu_seconds(process, k32.GetProcessTimes) - cpu_before.get(pid, (0.0,))[0]
    load = max(0.0, system_busy_seconds() - busy_before - game_cpu - time.process_time()) / (
        max(elapsed, 1) * (os.cpu_count() or 1)) * 100
    cpu = {tid: thread_cpu_seconds(h) - cpu_start.get(tid, 0.0) for tid, h in handles.items()}

    # Name every distinct instruction pointer once.
    names = {}
    for (_, rip) in samples:
        if rip not in names:
            names[rip] = symbols.name(rip)
    waiting = {rip for rip, name in names.items() if WAIT_NAMES.search(name)}

    per_thread = collections.defaultdict(collections.Counter)
    for (tid, rip), count in samples.items():
        per_thread[tid][names[rip]] += count

    slow = slow_windows(args.log)
    slow_counts = collections.defaultdict(collections.Counter)
    if slow:
        slow.sort()
        index = 0
        for t_ms, tid, rip in timeline:
            while index < len(slow) and slow[index][1] < t_ms:
                index += 1
            if index < len(slow) and slow[index][0] <= t_ms <= slow[index][1]:
                slow_counts[tid][names[rip]] += 1

    def thread_label(tid):
        top = [n for n, _ in per_thread[tid].most_common(6) if not WAIT_NAMES.search(n)]
        return descriptions.get(tid) or (top[0] if top else 'espera')

    lines = [f'Perfil do port: {datetime.datetime.now():%d/%m/%Y %H:%M}, {elapsed:.0f} s, '
             f'{total_ticks} rodadas de amostras ({total_ticks / max(elapsed, 1):.0f}/s)']
    if warning:
        lines.append(warning)
    lines.append(f'Outros programas: {load:.0f}% do processador' + (f' ({names_busy})' if names_busy else '')
                 + ('  <- PC ocupado: a lentidao pode ser deles' if load >= BUSY_PERCENT else ''))
    lines.append(f'Segundos lentos no port.log (<57 VBlanks ou quadros do jogo): {len(slow)}'
                 + (f', media {sum(w[2] for w in slow) / len(slow):.1f} VBlanks/s e '
                    f'{sum(w[3] for w in slow) / len(slow):.1f} quadros/s' if slow else ''))
    lines.append('')
    lines.append('== Threads por tempo de CPU (todas as amostras) ==')
    order = sorted(handles, key=lambda t: -cpu.get(t, 0.0))
    for tid in order[:16]:
        total = sum(per_thread[tid].values()) or 1
        busy = sum(c for n, c in per_thread[tid].items() if not WAIT_NAMES.search(n))
        lines.append(f'thread {tid:>6}  CPU {100 * cpu.get(tid, 0) / max(elapsed, 1):5.1f}%  '
                     f'ocupada em {100 * busy / total:5.1f}% das amostras  [{thread_label(tid)}]')
    for title, table in (('todas as amostras', per_thread), ('so nos segundos lentos', slow_counts)):
        if not table:
            continue
        lines.append('')
        lines.append(f'== Funcoes mais frequentes por thread ({title}) ==')
        for tid in order[:8]:
            counter = table.get(tid)
            if not counter:
                continue
            total = sum(counter.values())
            busy = [(n, c) for n, c in counter.most_common() if not WAIT_NAMES.search(n)]
            if not busy:
                continue
            lines.append(f'-- thread {tid} [{thread_label(tid)}] ({total} amostras)')
            kinds = collections.Counter()
            for name, count in busy:
                kinds[category(name)] += count
            lines.append('   por tipo: ' + ', '.join(f'{kind} {100 * count / total:.1f}%' for kind, count in kinds.most_common()))
            for name, count in busy[:20]:
                lines.append(f'   {100 * count / total:5.1f}%  {name}')
        lines.append('')
        lines.append(f'== Funcoes do jogo (FUN_/orochi_*) em todas as threads ({title}) ==')
        guest = collections.Counter()
        for counter in table.values():
            for name, count in counter.items():
                if re.search(r'!(FUN|orochi_block|orochi_ref|orochi_traced|zzz_)', name):
                    guest[re.sub(r'::.*', '', name)] += count
        total = sum(guest.values()) or 1
        for name, count in guest.most_common(25):
            lines.append(f'   {100 * count / total:5.1f}%  {name}')

    # Each slow second: how busy each main thread was (share of that second's
    # samples outside a wait). A thread near 100% there is the bottleneck.
    if slow:
        main = order[:6]
        busy_by_window = []
        index = 0
        window_busy = [collections.Counter() for _ in slow]
        window_total = [collections.Counter() for _ in slow]
        for t_ms, tid, rip in timeline:
            while index < len(slow) and slow[index][1] < t_ms:
                index += 1
            if index < len(slow) and slow[index][0] <= t_ms <= slow[index][1]:
                window_total[index][tid] += 1
                if rip not in waiting:
                    window_busy[index][tid] += 1
        lines.append('')
        lines.append('== Cada segundo lento: % de amostras ocupadas por thread ==')
        lines.append('VBl/s  quadros  ' + '  '.join(f'{tid:>7}' for tid in main))
        lines.append('                ' + '  '.join(f'{thread_label(tid)[-7:]:>7}' for tid in main))
        for (start, end, vsyncs, frames), busy, total in zip(slow, window_busy, window_total):
            if not total:
                continue
            cells = [f'{100 * busy[tid] / total[tid]:6.0f}%' if total[tid] else '      -' for tid in main]
            lines.append(f'{vsyncs:5d}  {frames:7d}  ' + '  '.join(cells))

    report = PORT / 'relatorios' / f'perfil-{datetime.datetime.now():%Y%m%d-%H%M%S}.txt'
    report.parent.mkdir(exist_ok=True)
    report.write_text('\n'.join(lines) + '\n', encoding='utf8')
    print('\n'.join(lines[:30]))
    print(f'[perfil] relatorio: {report}')


if __name__ == '__main__':
    main()
