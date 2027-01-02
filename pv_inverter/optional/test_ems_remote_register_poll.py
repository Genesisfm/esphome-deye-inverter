#!/usr/bin/env python3
"""Exercise real diagnostic selection and parser-monitor lambdas offline."""
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap

base = Path(__file__).resolve().parent
poll = (base / 'ems_remote_register_poll.yaml').read_text()
monitor = (base / 'ems_modbus_timing_monitor.yaml').read_text()
snapshot = (base / 'ems_remote_commissioning_snapshot.yaml').read_text()
profile = (base.parent / 'deye_hybrid_3p_lv_ems.yaml').read_text()
remote = (base / 'ems_remote_power.yaml').read_text()
assert '!include optional/ems_remote_register_poll.yaml' in profile
assert 'return !id(ems_power_driver).busy()' in remote
assert poll.count('modbus_client.') == 1
assert 'modbus_client.read_holding_registers:' in poll
assert poll.count('id(ems_remote_diag_pending) = false;') == 5
for forbidden in ('write_register', 'write_multiple', 'number.set:', 'switch.turn_', 'safe_reboot', 'ems_power_driver', 'ems_watchdog_token_seen', 'ems_fb_mask'):
    assert forbidden not in poll, forbidden
assert 'std::array<uint64_t, 66>' in monitor
assert 'remote_registers_missing' in snapshot
assert 'age_ms < 30000U ? "FRESH" : "STALE"' in snapshot
assert 'reg == 1102 || reg == 1103 || reg == 1116' in snapshot

def lambdas(text):
    return [textwrap.dedent(m.group(2)).replace('${ems_monitor_hub}', 'hub').replace('${ems_monitor_slave}', '1')
            for m in re.finditer(r'^( +)(?:- )?lambda: \|-\n((?:\1  .*\n)+)', text, re.M)]

select, = lambdas(poll)
request, response, *_ = lambdas(monitor)
cpp = r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>
#define id(x) x
using std::size_t;
uint64_t clock_ms=100;
uint64_t millis_64(){return clock_ms;}
struct Hub {bool queued=false,blocked=false;
  bool tx_buffer_empty(){return !queued;}
  bool tx_blocked(){return blocked;}
} hub;
std::array<uint64_t,24> ems_modbus_timing_stats{};
std::array<uint64_t,66> ems_modbus_remote_words{};
std::string ems_native_result="NOT_REQUESTED";
'''
for name, type_ in re.findall(r"  - id: (\w+)\n    type: ([^\n]+)", poll):
    cpp += f"{type_.strip(chr(39))} {name}{{}};\n"
cpp += 'bool select_poll(){\n' + select + '}\n'
cpp += 'void tx(int address, const std::vector<uint8_t>& request){\n' + request + '}\n'
cpp += 'void rx(int address, const std::vector<uint8_t>& request, const std::vector<uint8_t>& response){\n' + response + '}\n'
cpp += r'''
void reply(uint16_t start,uint16_t count,bool ok=true) {
  std::vector<uint8_t> req{3,uint8_t(start>>8),uint8_t(start),uint8_t(count>>8),uint8_t(count)};
  std::vector<uint8_t> res{3,uint8_t(count*2)};
  for(uint16_t i=0;i<count;++i) {
    auto raw=uint16_t(start+i);
    res.push_back(uint8_t(raw>>8)); res.push_back(uint8_t(raw));
  }
  tx(1,req);
  if (!ok) res={0x83,2};
  rx(1,req,res);
}
void served(uint16_t start,uint16_t count,bool ok=true){
  assert(ems_remote_diag_start==start && ems_remote_diag_count==count);
  assert(ems_remote_diag_pending && !select_poll());
  reply(start,count,ok);
  ems_remote_diag_pending=false;
}
int main(){
  auto &raw=ems_modbus_remote_words;
  auto &bus=ems_modbus_timing_stats;
  // No read may interrupt active control, ongoing maintenance, or bus activity.
  bool control_idle=false;
  ems_remote_diag_control_idle=[&](){return control_idle;};
  assert(!select_poll()); control_idle=true;
  ems_native_result="READING_1100"; assert(!select_poll());
  ems_native_result="NOT_REQUESTED";
  hub.queued=true; assert(!select_poll()); hub.queued=false;
  hub.blocked=true; assert(!select_poll()); hub.blocked=false;
  bus[5]=1; assert(!select_poll()); bus[5]=0;
  // Cold native profile (unset optional control guard) and all four ranges.
  ems_remote_diag_control_idle={};
  assert(select_poll()); served(1100,2);
  assert(select_poll()); served(1104,6);
  assert(select_poll()); served(1110,6,false);  // unsupported group: isolate error
  assert(select_poll()); served(1117,5);
  assert(!select_poll());
  assert(raw[3*(1100-1100)]==1100 && raw[1]==101);
  assert(raw[3*(1109-1100)]==1109);
  assert(raw[3*(1110-1100)+1]==0);  // error never refreshes
  assert(raw[3*(1121-1100)]==1121);
  assert(raw[3*(1102-1100)+1]==0 && raw[3*(1103-1100)+1]==0 && raw[3*(1116-1100)+1]==0);
  assert(bus[3]==1);
  // No immediate retry; an ordinary active 1100–1109 FC03 suppresses both core polls.
  clock_ms=10099; assert(!select_poll()); reply(1100,10);
  clock_ms=10100;
  assert(select_poll()); served(1110,6);
  assert(select_poll()); served(1117,5);
  assert(!select_poll());
  for(uint16_t reg=1100;reg<=1121;++reg) {
    if(reg==1102 || reg==1103 || reg==1116) continue;
    assert(raw[3*(reg-1100)]==reg && raw[3*(reg-1100)+1]>0);
  }
  // With the control driver in alarm/idle and no more controller reads,
  // core diagnostics resume after their real data ages out.
  ems_remote_diag_control_idle=[](){return true;};
  clock_ms=20099;
  assert(select_poll()); served(1100,2);
  assert(select_poll()); served(1104,6);
  assert(!select_poll());
  clock_ms=20100;
  assert(select_poll()); served(1110,6);
  assert(select_poll()); served(1117,5);
  assert(!select_poll());
}
'''
with tempfile.TemporaryDirectory() as work:
    src = Path(work)/'poll.cpp'
    exe = Path(work)/'poll'
    src.write_text(cpp)
    subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(src),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('Remote diagnostics: freshness, 19 registers, no writes, priority and error isolation OK')
