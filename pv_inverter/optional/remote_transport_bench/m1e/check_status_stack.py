"""Verify the linked ESP32-S3 status frames, not a host ABI approximation."""
from pathlib import Path
import re
import subprocess


def check() -> None:
    project = Path(".github/fixtures/.esphome/build/deye-remote-candidate-ci")
    elf = project / "build/firmware.elf"
    headers = project.rglob("esphome/core/defines.h")
    if not any(re.search(r"^#define ESPHOME_LOOP_TASK_STACK_SIZE\s+12288\b",
                         path.read_text(), re.M) for path in headers):
        raise SystemExit("Expected the supervised loop task to reserve 12288 bytes")
    # Use the same IDF tools as the compile. Do not execute files from the checkout.
    tools = Path.home() / ".cache/esphome/idf/tools/xtensa-esp-elf"
    objdump = next((p for p in tools.glob("*/xtensa-esp-elf/bin/xtensa-*-objdump")
                    if p.name in ("xtensa-esp-elf-objdump", "xtensa-esp32s3-elf-objdump")), None)
    if not objdump:
        raise SystemExit("ESP32-S3 objdump not found")
    frames = {"reply": [], "append_discharge_status": []}
    target = None
    with subprocess.Popen([str(objdump), "-d", "-C", str(elf)], text=True,
                          errors="replace", stdout=subprocess.PIPE) as proc:
        for line in proc.stdout:
            if line.rstrip().endswith(">:"):
                target = next((name for name in frames
                               if f"<ems_m1e::Runtime::{name}(" in line), None)
            elif target:
                entry = re.search(r"\bentry\s+a1,\s*(0x[\da-fA-F]+|\d+)\b", line)
                if entry:
                    frames[target].append(int(entry[1], 0))
                    target = None
        if proc.wait():
            raise SystemExit("Cannot disassemble ESP32-S3 receiver")
    # These routines run sequentially. This guards each local frame only.
    # It does not account for callees, interrupts or the native API caller.
    for name, sizes in frames.items():
        print(f"{name} frame(s) in bytes: {sizes}, loop task: 12288")
        if not sizes or max(sizes) > 2048:
            raise SystemExit(f"Missing or oversized ESP32-S3 status frame: {name}")


if __name__ == "__main__":
    check()
