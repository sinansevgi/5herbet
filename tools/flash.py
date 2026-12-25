#!/usr/bin/env python3
"""Flash the Tab5 over its USB-Serial-JTAG port (/dev/ttyACM0).

Stops tools/tab5d.py (it holds the port), writes build/flash_args with
esptool's own resets — `--before default_reset` into the ROM loader,
`--after hard_reset` (RTS) out of it, as `idf.py flash` does — and starts
tab5d again, so the boot log is captured.

The Tab5 is on this machine's USB directly (DECISIONS 2026-12-10, LESSONS
65). The old VM-passthrough and USB-UART-adapter paths are gone: no VM, no
adapter, and the M5-Bus carries the GPS module.

Usage (IDF environment active, after `idf.py build`):
    python3 tools/flash.py [--port /dev/ttyACM0] [--no-daemon]
"""
import argparse
import os
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
TAB5D = [sys.executable, str(ROOT / "tools" / "tab5d.py")]


def daemon(*args, timeout=10):
    try:
        r = subprocess.run(TAB5D + list(args), capture_output=True, text=True, timeout=timeout)
        return r.returncode == 0 and "error" not in r.stdout and "not running" not in r.stdout
    except subprocess.TimeoutExpired:
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--no-daemon", action="store_true", help="do not start tools/tab5d.py afterwards")
    args = ap.parse_args()
    if not (BUILD / "flash_args").exists():
        print("flash: build/flash_args missing; run `idf.py build` first")
        return 2
    if not os.path.exists(args.port):
        print(f"flash: {args.port} not found — is the Tab5 plugged in?")
        return 1

    import esptool

    if daemon("stop"):
        print("flash: tab5d stopped")
        time.sleep(0.5)
    os.chdir(BUILD)
    try:
        esptool.main(["--chip", "esp32p4", "-p", args.port, "-b", "460800", "--before", "default_reset",
                      "--after", "hard_reset", "write_flash", "@flash_args"])
    except (Exception, SystemExit) as e:  # noqa: BLE001 — esptool raises FatalError; exits on bad args
        if not (isinstance(e, SystemExit) and e.code in (0, None)):
            print(f"flash: write failed ({e})")
            return 1

    # The hard reset re-enumerates the port; tab5d reopens it once it is back.
    deadline = time.time() + 10
    while time.time() < deadline and not os.path.exists(args.port):
        time.sleep(0.1)
    if args.no_daemon:
        print("flash: done")
        return 0
    (ROOT / ".tab5d").mkdir(exist_ok=True)
    out = open(ROOT / ".tab5d" / "tab5d.out", "ab")
    subprocess.Popen(TAB5D + ["serve", "--port", args.port], stdout=out, stderr=out,
                     stdin=subprocess.DEVNULL, start_new_session=True)
    print("flash: done; tab5d serving (python3 tools/tab5d.py log)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
