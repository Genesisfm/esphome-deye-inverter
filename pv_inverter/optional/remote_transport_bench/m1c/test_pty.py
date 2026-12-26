#!/usr/bin/env python3
"""M1c bounded synthetic response/negative proof on real ESPHome host RTU."""
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import time

LINK = Path("/tmp/ems-m1c-rtu")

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

def quiet(fd, seconds):
    assert not select.select([fd], [], [], seconds)[0], "transmission during synthetic drain"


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
            expect(master,[126,3,0,10,0,1])
            os.write(master,frame([126,3,2,0x12,0x34]))
            expect(master,[126,3,0,12,0,1])
            # 300ms first-byte timeout, 1200ms SYNTHETIC complete horizon.
            # Inject valid late frame only after timeout, still in declared bound.
            quiet(master,.5)
            os.write(master,frame([126,3,2,0x11,0x11]))
            quiet(master,.3) # receiving late frame must not release fence early
            expect(master,[126,3,0,13,0,1])
            os.write(master,frame([126,3,2,0x22,0x22]))
            expect(master,[126,16,0,14,0,1,2,0,1])
            quiet(master,.5)
            os.write(master,frame([126,16,0,14,0,1]))
            quiet(master,.3)
            expect(master,[126,16,0,14,0,1,2,0,2])
            os.write(master,frame([126,16,0,14,0,1]))
            expect(master,[126,6,0,15,0,3])
            # Same slave/FC, wrong echoed value: reject, not ACK.
            os.write(master,frame([126,6,0,15,0,4]))
            quiet(master,.8)
            expect(master,[126,3,0,16,0,1])
            os.write(master,frame([126,3,2,0x33,0x33]))
            # Cancellation after actual transmission: response is a waiting
            # shell, not a drain-release or callback. Arrives before first-byte timeout.
            expect(master,[126,3,0,19,0,1])
            quiet(master,.1)
            os.write(master,frame([126,3,2,0x55,0x55]))
            quiet(master,.7)
            expect(master,[126,3,0,20,0,1])
            os.write(master,frame([126,3,2,0x44,0x44]))
            # NEGATIVE proof: violate the declared bound on purpose.
            expect(master,[126,3,0,17,0,1])
            quiet(master,.8)
            expect(master,[126,3,0,18,0,1])
            os.write(master,frame([126,3,2,0x77,0x77]))
            deadline=time.monotonic()+5
            text=""
            while time.monotonic()<deadline:
                text=Path(logs.name).read_text(errors="replace")
                if "M1C PTY FAIL" in text or "M1C PTY PASS" in text:
                    break
                time.sleep(.05)
            assert "M1C PTY PASS" in text and "M1C PTY FAIL" not in text, text
            for marker in ("WITHIN BOUND FC03","WITHIN BOUND FC16","WRONG FC06 ECHO","IN-FLIGHT CANCEL","OUT OF BOUND FC03"):
                assert marker in text, text
            assert not select.select([master],[],[],.3)[0], "unexpected additional frame"
            if "--monitor" in sys.argv[2:]:
                # Test-only publication at 1s. The monitor must not transmit.
                quiet(master, 1.5)
                import re
                text = Path(logs.name).read_text(errors="replace")
                lines = [line for line in text.splitlines() if "MONITOR tx=11 " in line]
                assert lines, text
                values = {key: int(val) for key, val in re.findall(
                    r"(tx|pair|unpaired|exc|mismatch|samples|max|open)=([0-9]+)", lines[-1])}
                assert values["tx"] == 11 and values["open"] == 0, values
                assert values["pair"] in (6, 7) and values["unpaired"] in (4, 5), values
                assert values["pair"] + values["unpaired"] == 11, values
                assert values["samples"] == values["pair"] and values["exc"] == 0, values
                print("M1D passive monitor counts verified; zero extra wire frames", values)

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
