#!/usr/bin/env python3
"""Host C++ harness for the exact YAML interval/raw callbacks (not ESP firmware build)."""
from pathlib import Path
import re
import subprocess
import tempfile

path = Path(__file__).with_name("ems_local_fallback_shadow.yaml")
source = path.read_text()
# Extract literal blocks from the actual package, not a reimplementation.
def block_after(marker, indent):
    start = source.index(marker) + len(marker)
    lines = []
    for line in source[start:].splitlines():
        if line.strip() and not line.startswith(" " * indent):
            break
        lines.append(line[indent:])
    return "\n".join(lines)

logic = block_after("interval:\n  - interval: 1s\n    then:\n      - lambda: |-\n", 10)
callbacks = {}
for register in (108,109,128,552):
    marker = f"  - id: !extend ems_readback_reg{register}\n    on_raw_value:\n      then:\n        - lambda: |-\n"
    callbacks[register] = block_after(marker, 12)

# Ensure the package contains no actuator surface.
for forbidden in ("number.set:", "switch.turn_", "script.execute:", "select.set:", "button:", "queue_command", "write_register"):
    assert forbidden not in source, forbidden

globals_code = """
#include <cassert>
#include <cmath>
#include <cstdint>
#include <string>
#include <iostream>
#define id(x) x
#define ESP_LOGI(...) ((void)0)
uint32_t clock_ms=0;
uint32_t millis(){return clock_ms;}
bool ems_watchdog_token_seen=false, ems_watchdog_ccl_seen=false, ems_watchdog_dcl_seen=false;
uint8_t ems_watchdog_count=0;
uint32_t ems_watchdog_last_ms=0, ems_watchdog_ccl_ms=0, ems_watchdog_dcl_ms=0;
"""
for name, type_, initial in re.findall(r"  - id: (ems_fb_\w+)\n    type: ([^\n]+)\n    restore_value: no\n    initial_value: '([^\n]+)'", source):
    globals_code += f"{type_} {name}={initial};\n"
cpp = globals_code + "\nvoid tick(){\n" + logic + "\n}\n"
for register, callback in callbacks.items():
    cpp += f"void reg{register}(float x){{\n{callback}\n}}\n"
cpp += r"""
void fresh(bool token=true, float relay=5){
  if(token){ems_watchdog_token_seen=true;ems_watchdog_count=2;ems_watchdog_last_ms=clock_ms;}
  ems_watchdog_ccl_seen=true;ems_watchdog_dcl_seen=true;
  ems_watchdog_ccl_ms=clock_ms;ems_watchdog_dcl_ms=clock_ms;
  reg108(120);reg109(120);reg128(11);reg552(relay);
}
int main(){
  assert(ems_fb_state=="BOOT_LOCKED");
  tick();assert(ems_fb_state=="FAULT_LOCKED" && ems_fb_mask==63);
  clock_ms=1000;fresh();tick();
  assert(ems_fb_state=="RECOVERY_LOCKED" && ems_fb_mask==0);
  assert(ems_fb_episodes==1 && ems_fb_last_mask==63);
  // EMS loss with healthy local Modbus; exact threshold.
  clock_ms=15999;fresh(false);tick();assert(ems_fb_mask==0);
  clock_ms=16000;fresh(false);tick();assert(ems_fb_mask==1);
  assert(ems_fb_episodes==2 && ems_fb_last_mask==1);
  clock_ms=17000;fresh();tick();assert(ems_fb_mask==0 && ems_fb_state=="RECOVERY_LOCKED");
  // Modbus limit + all readback observations expire independently of HA.
  clock_ms=46999;ems_watchdog_last_ms=clock_ms;tick();assert(ems_fb_mask==0);
  clock_ms=47000;ems_watchdog_last_ms=clock_ms;tick();assert(ems_fb_mask==62 && ems_fb_seen==0);
  clock_ms=48000;fresh();tick();assert(ems_fb_mask==0);
  reg128(NAN);tick();assert(ems_fb_mask==16);
  reg128(11.5f);tick();assert(ems_fb_mask==16);
  reg128(65536);tick();assert(ems_fb_mask==16);
  reg128(11);reg552(1);tick();assert(ems_fb_mask==64);
  reg552(5);tick();assert(ems_fb_mask==0);
  // Rollover: data just before wrap are still fresh; threshold expires.
  clock_ms=UINT32_MAX-1000;fresh();tick();
  clock_ms=500;tick();assert(ems_fb_mask==0);
  clock_ms=28999;ems_watchdog_last_ms=clock_ms;tick();
  assert(ems_fb_mask==62 && ems_fb_seen==0);
  clock_ms=29000;fresh();tick();assert(ems_fb_mask==0);
  assert(ems_fb_state=="RECOVERY_LOCKED" && ems_fb_latched_mask==127);
  std::cout << "Local fallback C++ scenarios passed\n";
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/"test.cpp"
    binary=Path(tmp)/"test"
    src.write_text(cpp)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(src),"-o",str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
