#!/usr/bin/env python3
"""Real ESPHome host process, isolated pseudo-terminal RTU peer (not hardware)."""
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import time

LINK = Path("/tmp/ems-m1b-rtu")

def frame(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    return bytes(data) + crc.to_bytes(2, "little")

def read_exact(fd, length, deadline):
    out = bytearray()
    while len(out) < length:
        wait = deadline - time.monotonic()
        if wait <= 0 or not select.select([fd], [], [], wait)[0]:
            raise TimeoutError(f"received only {out.hex()}, expected {length} bytes")
        data = os.read(fd, length - len(out))
        if not data:
            raise RuntimeError("PTY closed")
        out.extend(data)
    return bytes(out)

def expect(fd, pdu):
    sent = read_exact(fd, len(pdu) + 2, time.monotonic() + 5)
    assert sent == frame(pdu), f"unexpected RTU request {sent.hex()} vs {frame(pdu).hex()}"
    print("wire TX", sent.hex(), flush=True)

program = Path(sys.argv[1]).resolve(strict=True)
if not program.is_file() or not os.access(program, os.X_OK):
    raise RuntimeError(f"Host build executable not found or not executable: {program}")

if os.path.lexists(LINK):
    raise RuntimeError("refusing to replace existing PTY path")
master, slave = pty.openpty()
os.symlink(os.ttyname(slave), LINK)
try:
    with tempfile.NamedTemporaryFile() as logs:
        # stdbuf ensures ESPHome host logs reach the file before exit.
        process = subprocess.Popen(["stdbuf", "-oL", "-eL", str(program)],
                                   stdout=logs, stderr=subprocess.STDOUT)
        try:
            expect(master, [126,3,0,10,0,1]) # denied remote FC06 never transmitted
            os.write(master,frame([126,3,2,0x12,0x34]))
            expect(master,[126,3,0,12,0,1]) # deliberately omit reply; no retry
            expect(master,[126,3,0,13,0,1])
            # send old reply only after the new request (same slave/FC/count).
            os.write(master,frame([126,3,2,0x11,0x11]))
            expect(master,[126,16,0,14,0,1,2,0,1])
            expect(master,[126,16,0,14,0,1,2,0,2])
            # old FC16 ACK does not contain requested value
            os.write(master,frame([126,16,0,14,0,1]))
            deadline=time.monotonic()+5
            text=""
            while time.monotonic()<deadline:
                text=Path(logs.name).read_text(errors="replace")
                if "M1B PTY FAIL" in text or "M1B PTY PASS" in text:
                    break
                time.sleep(.05)
            assert "M1B PTY PASS" in text and "M1B PTY FAIL" not in text, text
            for marker in ("EXPECTED AMBIGUITY FC03","EXPECTED AMBIGUITY FC16"):
                assert marker in text, text
            assert not select.select([master],[],[],.3)[0], "unexpected additional frame"
        finally:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
            print(Path(logs.name).read_text(errors="replace"))
finally:
    LINK.unlink()
    os.close(master)
    os.close(slave)
