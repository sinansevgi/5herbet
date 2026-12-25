#!/usr/bin/env python3
"""tab5d — hold the Tab5's USB console open, for logs, commands and captures.

One process holds /dev/ttyACM0 and everything else talks to it, so the log
is never split between two readers (DECISIONS 2026-10-16; the Tab5 is on USB
directly since 2026-12-10 — the VM and USB-UART adapter paths were removed).

    python3 tools/tab5d.py serve [--port /dev/ttyACM0]   # in the background
    python3 tools/tab5d.py log [N]          # print the last N log lines (default 40)
    python3 tools/tab5d.py send "help"      # send one console line
    python3 tools/tab5d.py capture OUT.png  # screen capture (hb_console `capture`)
    python3 tools/tab5d.py get REMOTE LOCAL # a file off the card
    python3 tools/tab5d.py put LOCAL REMOTE # a file onto the card (new files only)
    python3 tools/tab5d.py stop             # release the port (tools/flash.py does)

The log is .tab5d/tab5.log (appended; ANSI colours kept), the socket
.tab5d/tab5d.sock — outside build/, which a clean or a reconfigure may remove
under a running daemon. The daemon reopens the port after every
re-enumeration with DTR/RTS held high, so it never resets the chip
(LESSONS 64).
"""
import argparse
import array
import os
import pathlib
import socket
import struct
import sys
import termios
import threading
import time
import zlib

try:
    import serial  # pyserial: run with the IDF environment's Python
except ImportError:
    raise SystemExit("tab5d: needs pyserial — run it with the IDF Python "
                     "(source ~/.espressif/tools/activate_idf_v5.5.6.sh)")

ROOT = pathlib.Path(__file__).resolve().parent.parent
RUN = ROOT / ".tab5d"
LOG = RUN / "tab5.log"
SOCK = RUN / "tab5d.sock"


# ---------------------------------------------------------------- daemon ----

class Daemon:
    def __init__(self, port, baud):
        self.port = port
        self.baud = baud
        self.ser = None
        self.lock = threading.Lock()
        self.capture_waiter = None  # (event, result dict) while a capture runs
        self.get_waiter = None      # the same for a `get`
        self.stopping = False

    def open_quietly(self):
        # Linux raises DTR+RTS on os.open(); setting them False drops DTR while
        # RTS=1, which is the USB-Serial-JTAG ROM-download reset (0x307,
        # LESSONS 64). Keep both high.
        s = serial.Serial()
        s.port, s.baudrate, s.timeout, s.write_timeout = self.port, self.baud, 0.1, 3
        s.rts = True
        s.dtr = True
        s.open()
        attrs = termios.tcgetattr(s.fd)
        attrs[2] &= ~termios.HUPCL
        termios.tcsetattr(s.fd, termios.TCSANOW, attrs)
        return s

    def reader(self):
        buf = b""
        heard = time.monotonic()
        with open(LOG, "ab", buffering=0) as log:
            while not self.stopping:
                if self.ser is None:
                    if not os.path.exists(self.port):
                        time.sleep(0.1)
                        continue
                    try:
                        self.ser = self.open_quietly()
                        log.write(b"\n<<tab5d open %s>>\n" % time.strftime("%H:%M:%S").encode())
                        heard = time.monotonic()
                    except Exception:
                        time.sleep(0.3)
                        continue
                try:
                    data = self.ser.read(65536)
                except Exception:
                    log.write(b"\n<<tab5d lost %s>>\n" % time.strftime("%H:%M:%S").encode())
                    try:
                        self.ser.close()
                    except Exception:
                        pass
                    self.ser = None
                    continue
                if not data:
                    # The Tab5 says "alive" every 10 s. Silence means the link has
                    # stalled (seen after replugging, 2026-12-24): opening the
                    # port again brings it back, and the Tab5 does not notice.
                    if time.monotonic() - heard > 25:
                        self.ser.close()
                        self.ser = None
                    continue
                heard = time.monotonic()
                buf += data
                buf = self.consume(buf, log)

    def consume(self, buf, log):
        """Splits capture and get frames out of the stream; everything else is log."""
        while True:
            i = buf.find(b"HBCAP1 ")
            g = buf.find(b"HBGET1 ")
            if g >= 0 and (i < 0 or g < i):
                log.write(buf[:g])
                nl = buf.find(b"\n", g)
                if nl < 0:
                    return buf[g:]
                try:
                    _, n, crc = buf[g:nl].decode().split()
                    n, crc = int(n), int(crc, 16)
                except ValueError:
                    log.write(buf[g:nl + 1])
                    buf = buf[nl + 1:]
                    continue
                end = nl + 1 + n
                if len(buf) < end:
                    return buf[g:]
                data = buf[nl + 1:end]
                buf = buf[end:]
                if self.get_waiter is not None:
                    ev, res = self.get_waiter
                    res.update(data=data, crc=crc)
                    ev.set()
                continue
            if self.get_waiter is not None:
                f = buf.find(b"get: failed ")
                if f >= 0 and buf.find(b"\n", f) >= 0:
                    ev, res = self.get_waiter
                    res.update(failed=buf[f:buf.find(b"\n", f)].decode(errors="replace").strip())
                    ev.set()
            if i < 0:
                # Keep a short tail in case a header is split across reads.
                keep = 8
                if len(buf) > keep:
                    log.write(buf[:-keep])
                    buf = buf[-keep:]
                return buf
            log.write(buf[:i])
            nl = buf.find(b"\n", i)
            if nl < 0:
                return buf[i:]
            try:
                _, w, h, n, crc = buf[i:nl].decode().split()
                w, h, n, crc = int(w), int(h), int(n), int(crc, 16)
            except ValueError:
                log.write(buf[i:nl + 1])
                buf = buf[nl + 1:]
                continue
            end = nl + 1 + n
            if len(buf) < end:
                return buf[i:]
            frame = buf[nl + 1:end]
            buf = buf[end:]
            if self.capture_waiter is not None:
                ev, res = self.capture_waiter
                res.update(w=w, h=h, data=frame, crc=crc)
                ev.set()

    def send(self, line):
        with self.lock:
            if self.ser is None:
                return "error: port not open"
            try:
                # Leading newline: ends any junk the tty echoed into the
                # device's input in the instant before raw mode was set.
                self.ser.write(b"\n" + line.encode() + b"\n")
                self.ser.flush()
            except Exception as e:
                return f"error: {e}"
        return "ok"

    def capture(self, timeout=60):
        ev, res = threading.Event(), {}
        self.capture_waiter = (ev, res)
        r = self.send("capture")
        if r != "ok":
            self.capture_waiter = None
            return None, r
        ok = ev.wait(timeout)
        self.capture_waiter = None
        if not ok:
            return None, "error: no capture reply"
        got = zlib.crc32(res["data"]) & 0xFFFFFFFF
        if got != res["crc"]:
            return None, f"error: checksum mismatch ({got:08x} != {res['crc']:08x})"
        return res, "ok"

    def put(self, local, remote):
        """Sends a file to the card (the device's `put`): the command line,
        a pause while the device starts its receiver, then the bytes."""
        data = pathlib.Path(local).read_bytes()
        r = self.send(f"put {len(data)} {zlib.crc32(data) & 0xFFFFFFFF:08x} {remote}")
        if r != "ok":
            return r
        time.sleep(0.4)
        with self.lock:
            if self.ser is None:
                return "error: port lost"
            try:
                for i in range(0, len(data), 4096):
                    self.ser.write(data[i:i + 4096])
                self.ser.flush()
            except Exception as e:
                return f"error: {e}"
        return "ok"

    def get(self, remote, timeout=300):
        ev, res = threading.Event(), {}
        self.get_waiter = (ev, res)
        r = self.send("get " + remote)
        if r != "ok":
            self.get_waiter = None
            return None, r
        ok = ev.wait(timeout)
        self.get_waiter = None
        if not ok:
            return None, "error: no reply (see the log for 'get: failed')"
        if "failed" in res:
            return None, "error: " + res["failed"]
        if zlib.crc32(res["data"]) & 0xFFFFFFFF != res["crc"]:
            return None, "error: checksum mismatch"
        return res["data"], "ok"

    def serve(self):
        LOG.parent.mkdir(parents=True, exist_ok=True)
        if SOCK.exists():
            SOCK.unlink()
        threading.Thread(target=self.reader, daemon=True).start()
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(str(SOCK))
        srv.listen(4)
        print(f"tab5d: serving {self.port}, log {LOG}", flush=True)
        while not self.stopping:
            conn, _ = srv.accept()
            try:
                self.handle(conn)
            except OSError as e:
                print(f"tab5d: client gone ({e})", flush=True)
            finally:
                conn.close()
        srv.close()
        if self.ser is not None:
            self.ser.close()
        SOCK.unlink(missing_ok=True)

    def handle(self, conn):
        """One request on one connection; a client gone mid-reply raises OSError."""
        req = conn.recv(4096).decode().strip()
        cmd, _, arg = req.partition(" ")
        if cmd == "send":
            conn.sendall(self.send(arg).encode())
        elif cmd == "capture":
            res, msg = self.capture()
            if res is None:
                conn.sendall(msg.encode())
            else:
                conn.sendall(b"ok %d %d %d\n" % (res["w"], res["h"], len(res["data"])) + res["data"])
        elif cmd == "get":
            data, msg = self.get(arg)
            conn.sendall(msg.encode() if data is None else b"ok\n" + data)
        elif cmd == "put":
            local, _, remote = arg.partition(" ")
            conn.sendall(self.put(local, remote).encode())
        elif cmd == "stop":
            conn.sendall(b"ok")
            self.stopping = True


# ---------------------------------------------------------------- client ----

def request(req, timeout=90):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    try:
        s.connect(str(SOCK))
    except OSError:
        raise SystemExit("tab5d: not running (start it with `tools/tab5d.py serve &`)")
    s.sendall(req.encode())
    chunks = []
    while True:
        b = s.recv(1 << 20)
        if not b:
            break
        chunks.append(b)
    s.close()
    return b"".join(chunks)


def write_png(path, w, h, data):
    """Native 720x1280 portrait RGB565 -> 1280x720 landscape PNG
    (native x = y, native y = 1279 - x; measured, docs/DECISIONS.md)."""
    px = array.array("H")
    px.frombytes(data)
    if sys.byteorder != "little":
        px.byteswap()
    ow, oh = h, w
    rows = []
    for y in range(oh):
        row = bytearray(1 + ow * 3)
        o = 1
        for x in range(ow):
            v = px[(h - 1 - x) * w + y]
            r, g, b = (v >> 11) & 0x1F, (v >> 5) & 0x3F, v & 0x1F
            row[o] = (r << 3) | (r >> 2)
            row[o + 1] = (g << 2) | (g >> 4)
            row[o + 2] = (b << 3) | (b >> 2)
            o += 3
        rows.append(bytes(row))

    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", ow, oh, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(b"".join(rows), 6)))
        f.write(chunk(b"IEND", b""))
    return ow, oh


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("serve")
    p.add_argument("--port", default="/dev/ttyACM0")
    p = sub.add_parser("log")
    p.add_argument("n", nargs="?", type=int, default=40)
    p = sub.add_parser("send")
    p.add_argument("line")
    p = sub.add_parser("capture")
    p.add_argument("out")
    sub.add_parser("stop")
    p = sub.add_parser("get", help="copy a file from the card")
    p.add_argument("remote")
    p.add_argument("local")
    p = sub.add_parser("put", help="copy a file to the card (new files only)")
    p.add_argument("local")
    p.add_argument("remote", help="full path on the device, e.g. /sd/Home/Pictures/a.jpg")
    a = ap.parse_args()

    if a.cmd == "serve":
        Daemon(a.port, 115200).serve()
    elif a.cmd == "log":
        lines = LOG.read_bytes().decode(errors="replace").splitlines() if LOG.exists() else []
        print("\n".join(lines[-a.n:]))
    elif a.cmd == "send":
        print(request("send " + a.line).decode())
    elif a.cmd == "capture":
        t0 = time.time()
        for attempt in range(3):  # a byte dropped on the USB link fails the CRC
            reply = request("capture")
            if reply.startswith(b"ok "):
                break
            print("tab5d: " + reply.decode(errors="replace") + ("; retrying" if attempt < 2 else ""))
        else:
            raise SystemExit(1)
        head, data = reply.split(b"\n", 1)
        _, w, h, n = head.split()
        ow, oh = write_png(a.out, int(w), int(h), data[: int(n)])
        print(f"capture: {ow}x{oh} -> {a.out} ({int(n) // 1024} KB, {time.time() - t0:.1f} s)")
    elif a.cmd == "get":
        t0 = time.time()
        reply = request("get " + a.remote, timeout=600)
        if not reply.startswith(b"ok\n"):
            raise SystemExit("tab5d: " + reply.decode(errors="replace"))
        pathlib.Path(a.local).write_bytes(reply[3:])
        print(f"get: {a.remote} -> {a.local} ({len(reply) - 3} bytes, {time.time() - t0:.1f} s)")
    elif a.cmd == "put":
        if " " in a.local:
            raise SystemExit("tab5d put: no spaces in the local path")
        start = LOG.stat().st_size if LOG.exists() else 0
        t0 = time.time()
        r = request(f"put {pathlib.Path(a.local).resolve()} {a.remote}", timeout=600).decode()
        if r != "ok":
            raise SystemExit("tab5d: " + r)
        while time.time() - t0 < 600:  # the device's verdict, from the log
            with open(LOG, "rb") as f:
                f.seek(start)
                tail = f.read().decode(errors="replace")
            for line in tail.splitlines():
                if "put: ok" in line or "put: failed" in line:
                    print(line.strip())
                    raise SystemExit(0 if "put: ok" in line else 1)
            time.sleep(0.3)
        raise SystemExit("tab5d put: no verdict from the device")
    elif a.cmd == "stop":
        try:
            print(request("stop", timeout=5).decode())
        except SystemExit:
            print("tab5d: was not running")


if __name__ == "__main__":
    main()
