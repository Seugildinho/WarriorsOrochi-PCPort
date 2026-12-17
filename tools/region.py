"""Which game version (region) the tools work on, and where its files live.

config/regions.json lists the versions; its 'active' entry is the default and the
OROCHI_REGION environment variable overrides it (usa / europe). The USA paths are the
historical ones (config/, local/), so existing USA work keeps its layout.
"""
from pathlib import Path
import json, os

PORT = Path(__file__).resolve().parents[1]
ROOT = PORT.parent
_SPEC = json.loads((PORT / 'config/regions.json').read_text(encoding='utf8'))


def name():
    value = os.environ.get('OROCHI_REGION', _SPEC['active']).strip().lower()
    if value not in _SPEC['regions']:
        raise SystemExit(f'Unknown OROCHI_REGION {value!r}; choose one of {sorted(_SPEC["regions"])}')
    return value


def info(region=None):
    return _SPEC['regions'][region or name()]


def config(file, region=None):
    """A region-specific configuration file (analysis.json, orochi.ranges.csv, ...)."""
    return PORT / info(region)['config'] / file


def local(path='', region=None):
    """Private, region-specific working folder (extracted ELF, analysis, overlays)."""
    return PORT / info(region)['local'] / path


def elf(region=None):
    """The original executable extracted from the disc."""
    return local(info(region)['elf'], region)


def iso(region=None):
    """The region's disc image: at the path in regions.json (relative to the folder that holds
    port_pc) or, failing that, with the same file name right next to port_pc. When neither
    exists, the second one is returned, so messages ask for the simplest place."""
    configured = ROOT / info(region)['iso']
    beside = ROOT / configured.name
    if configured.exists() or not beside.exists() and configured == beside:
        return configured
    return beside


def serial(region=None):
    return info(region)['serial']


def elf_sha256(region=None):
    return info(region)['elf_sha256']


def disc_sha256(region=None):
    return info(region)['disc_sha256']


def ghidra_project(region=None):
    return info(region)['ghidra_project']


def overlay_elf(index, region=None):
    """Private code-generation ELF: the original executable plus one disc overlay."""
    return local(f"overlays/{info(region)['overlay_prefix']}-with-overlay-{index:02}.elf", region)


def is_usa(region=None):
    return (region or name()) == 'usa'
