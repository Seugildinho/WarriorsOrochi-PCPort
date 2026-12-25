"""The programs' libraries in their own folder, so the player sees only what matters.

usage: python tools/program_libraries.py <folder with WarriorsOrochi.exe>

Fills <folder>/programa with the libraries the programs really load (their imports, and the
imports of those), including the Visual C++ runtime, and with programa.manifest. Windows looks
there because the programs declare that assembly (src/setup_win32.cpp): it is a "private
assembly", a folder and a manifest with the assembly's name next to the program.
"""
from pathlib import Path
import shutil, struct, sys

NAME = 'programa'
PROGRAMS = ('WarriorsOrochi.exe', 'WarriorsOrochi-Setup.exe')


def imports(path):
    """Names in the import and delay-import tables of a 64-bit program or library."""
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    count, optional = struct.unpack_from('<H', data, pe + 6)[0], pe + 24
    table = optional + struct.unpack_from('<H', data, pe + 20)[0]
    sections = [struct.unpack_from('<8sIIII', data, table + 40 * i) for i in range(count)]

    def at(rva):
        return next(rva - s[2] + s[4] for s in sections if s[2] <= rva < s[2] + max(s[1], s[3]))
    names = []
    for directory, field, size in ((1, 12, 20), (13, 4, 32)):
        rva = struct.unpack_from('<I', data, optional + 112 + 8 * directory)[0]
        entry = at(rva) if rva else 0
        while entry and struct.unpack_from('<I', data, entry + field)[0]:
            name = at(struct.unpack_from('<I', data, entry + field)[0])
            names.append(data[name:data.index(b'\0', name)].decode('ascii'))
            entry += size
    return names


def needed(programs, folders):
    """{file name: where it is} of every library found in `folders` that the programs load."""
    available = {}
    for folder in folders:
        for library in folder.glob('*.dll'):
            available.setdefault(library.name.lower(), library)
    found, queue = {}, list(programs)
    while queue:
        for name in imports(queue.pop()):
            library = available.get(name.lower())
            if library and library.name not in found:
                found[library.name] = library
                queue.append(library)
    return dict(sorted(found.items(), key=lambda item: item[0].lower()))


def manifest(names):
    files = ''.join(f'  <file name="{name}"/>\n' for name in names)
    return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
            '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">\n'
            f'  <assemblyIdentity type="win32" name="{NAME}" version="1.0.0.0" processorArchitecture="amd64"/>\n'
            f'{files}</assembly>\n')


def write(release, runtime_folders):
    target = release / NAME
    target.mkdir(exist_ok=True)
    programs = [release / name for name in PROGRAMS if (release / name).exists()]
    libraries = needed(programs, [release, *runtime_folders])
    for old in target.glob('*.dll'):
        if old.name not in libraries:
            old.unlink()
    for name, source in libraries.items():
        copy = target / name
        if not copy.exists() or copy.stat().st_size != source.stat().st_size or copy.stat().st_mtime < source.stat().st_mtime:
            shutil.copy2(source, copy)
    text = manifest(libraries)
    file = target / f'{NAME}.manifest'
    if not file.exists() or file.read_text(encoding='utf8') != text:
        file.write_text(text, encoding='utf8', newline='\n')
    return libraries


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import make_helper
    libraries = write(Path(sys.argv[1]), make_helper.runtime_folders())
    print(f'{len(libraries)} libraries in {NAME}: {", ".join(libraries)}')
