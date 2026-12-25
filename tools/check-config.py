#!/usr/bin/env python3
"""Assert that every setting in sdkconfig.defaults landed in sdkconfig.

Kconfig silently ignores a symbol that does not exist — a typo, a symbol from
a component that is not in the build, or a *derived* symbol that cannot be set
directly (docs/LESSONS.md A3). This script is the only thing that notices.

Usage:  python3 tools/check-config.py [defaults] [sdkconfig]
Run after `idf.py reconfigure` or a build, and after any edit to the defaults.
Exit status: 0 all landed, 1 some did not, 2 a file is missing.
"""
import pathlib
import sys


def load(path):
    """Return {symbol: value}, reading a disabled bool as "n".

    Kconfig writes a disabled bool as `# CONFIG_X is not set`, never `=n`, so
    both spellings mean off. A symbol that is in neither form is absent —
    which is the typo this script exists to catch.
    """
    out = {}
    for line in pathlib.Path(path).read_text().splitlines():
        line = line.strip()
        if line.startswith("CONFIG_") and "=" in line:
            key, value = line.split("=", 1)
            out[key.strip()] = value.strip()
        elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
            out[line[2:-len(" is not set")].strip()] = "n"
    return out


def main(argv):
    root = pathlib.Path(__file__).resolve().parent.parent
    defaults = pathlib.Path(argv[1]) if len(argv) > 1 else root / "sdkconfig.defaults"
    sdkconfig = pathlib.Path(argv[2]) if len(argv) > 2 else root / "sdkconfig"
    for path in (defaults, sdkconfig):
        if not path.exists():
            print(f"check-config: {path} not found (run `idf.py reconfigure` first)")
            return 2

    want = load(defaults)
    have = load(sdkconfig)
    bad = [(k, v, have.get(k, "<absent>")) for k, v in want.items() if have.get(k) != v]

    if not bad:
        print(f"check-config: all {len(want)} settings in {defaults.name} took effect")
        return 0
    print(f"check-config: {len(bad)} of {len(want)} settings did NOT take effect:")
    for key, wanted, got in bad:
        print(f"  {key}: wanted {wanted}, got {got}")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
