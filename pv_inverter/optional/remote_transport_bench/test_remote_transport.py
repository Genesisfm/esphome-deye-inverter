#!/usr/bin/env python3
"""Exercise actual pinned send functions in a deterministic C++ dummy UART/queue.
Not the full ESPHome driver, real RTU parser, electrical timing or firmware build.
"""
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

directory = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("patch", directory / "patch_esphome_2026_12_2.py")
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
source = Path(sys.argv[1]) / "esphome/components/modbus"

def function(text, start):
    i = text.index(start)
    # All selected functions have a top-level closing brace in column one.
    j = text.index("\n}", i) + 2
    return text[i:j]

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    target = root / "esphome/components/modbus"
    target.mkdir(parents=True)
    for name in module.EXPECTED:
        shutil.copyfile(source / name, target / name)
    module.patch(root)
    patched = (target / "modbus.cpp").read_text()
    try:
        module.patch(root)
    except ValueError:
        pass
    else:
        raise AssertionError("patch reapplied to modified source")
    header = (target / "modbus.h").read_text()
    assert "virtual bool authorize_before_wire" in header
    functions = ["bool Modbus::send_frame_", "void ModbusClientHub::send_next_frame_",
                 "void ModbusClientHub::clear_tx_queue_for_device"]
    (root / "send.cpp").write_text(
        '#include "esphome/components/modbus/modbus.h"\nnamespace esphome::modbus {\n'
        + "\n".join(function(patched, name) for name in functions) + "\n}\n"
    )
    shutil.copyfile(directory / "bench_modbus_shim.h", target / "modbus.h")
    binary = root / "test"
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), "-I", str(directory.parent),
                    str(directory / "test_remote_transport.cpp"), str(root / "send.cpp"),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
