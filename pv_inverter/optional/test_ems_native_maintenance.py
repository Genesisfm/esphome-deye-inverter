#!/usr/bin/env python3
"""Exercise the actual stock-profile lambdas without an ESP, network or inverter."""
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap

base = Path(__file__).resolve().parent
profile = (base.parent / 'deye_hybrid_3p_lv_ems.yaml').read_text()
package = (base / 'ems_native_maintenance.yaml').read_text()
for path in re.findall(r'!include (\S+)', profile):
    assert (base.parent / path).is_file(), path
assert 'on_client_disconnected: !remove' in profile
assert 'remote_m1e' not in profile and 'external_components:' not in profile
assert not (base / 'remote_transport_bench').exists()
assert not list(base.glob('ems_p[23]*'))
assert re.findall(r'- action: (\w+)', package) == ['ems_native_status', 'ems_native_restart']
assert package.count('modbus_client.') == 1
assert 'modbus_client.read_holding_registers:' in package
assert 'start_address: 1100\n                  count: 1' in package
assert 'state_subscription_only: true' in package
assert 'interval:' not in package and 'button:' not in package
assert package.count('App.safe_reboot()') == 1
for action in ('write_register', 'number.set:', 'switch.turn_', 'queue_command', 'script.execute:'):
    assert action not in package, action

blocks = [
    textwrap.dedent(m.group(2)).replace('$' + '{ems_monitor_hub}', 'modbus_1')
    for m in re.finditer(r'^( +)(?:- )?(?:lambda:|(?:data|on_no_response): !lambda) \|-\n((?:\1  .*\n)+)', package, re.M)
]
boot, status, begin, reserve, response, timeout, done, finish = blocks
cpp = r'''
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <variant>
#include <vector>
#define id(x) x
uint64_t clock_ms = 40;
uint64_t millis_64(){return clock_ms;}
uint32_t millis(){return uint32_t(clock_ms);}
uint32_t random_uint32(){static uint32_t n=1;return ++n;}
struct {bool queued=false, blocked=false;
    bool tx_buffer_empty(){return !queued;}
    bool tx_blocked(){return blocked;}
} modbus_1;
struct {int starts=0;void safe_reboot(){++starts;}} App;
struct Sensor {float state=75;};
Sensor ems_watchdog_bms_reg212, ems_watchdog_bms_reg213;
Sensor ems_readback_reg108, ems_readback_reg109, ems_readback_reg128;
bool ems_watchdog_token_seen=true, ems_watchdog_ccl_seen=true, ems_watchdog_dcl_seen=true;
uint8_t ems_watchdog_count=2, ems_fb_seen=15, ems_fb_mask=0, ems_fb_relay_word=4;
bool ems_fb_started=true;
uint32_t ems_watchdog_last_ms=0, ems_watchdog_ccl_ms=0, ems_watchdog_dcl_ms=0;
uint32_t ems_fb_ms108=0, ems_fb_ms109=0, ems_fb_ms128=0, ems_fb_ms552=0;
std::array<uint64_t,24> ems_modbus_timing_stats{};
std::array<uint64_t,66> ems_modbus_remote_words{};
std::map<std::string,std::variant<std::string,bool,const char*>> root;
'''
for name, type_ in re.findall(r"  - id: (\w+)\n    type: ([^\n]+)", package):
    cpp += f"{type_.strip(chr(39))} {name}{{}};\n"

for signature, body in (
    ('void startup()', boot),
    ('void report()', status),
    ('bool start(std::string expected_boot, std::string expected_session)', begin),
    ('void reserve()', reserve),
    ('void receive(std::vector<uint16_t> values)', response),
    ('bool no_response()', timeout),
    ('bool done()', done),
    ('void finish()', finish),
):
    cpp += signature + '{\n' + body + '}\n'

cpp += r'''
int main(int argc, char **argv){
  assert(argc==2);
  std::string scenario=argv[1];
  auto &bus=ems_modbus_timing_stats;
  auto &raw=ems_modbus_remote_words;
  bus[0]=bus[8]=15;
  assert(!start("0","0"));
  startup();
  report();
  assert(std::get<bool>(root.at("restart_ready")));
  auto boot=std::get<std::string>(root.at("boot"));
  auto session=std::get<std::string>(root.at("session"));
  assert(boot!="0" && session!="0");
  assert(!start("",session) && !start("0"+boot,session) && !start(boot,"0"));
  assert(!start(boot,std::string(21,'1')));
  ems_fb_relay_word=0; assert(!start(boot,session)); ems_fb_relay_word=4;
  ems_watchdog_count=1; assert(!start(boot,session)); ems_watchdog_count=2;
  ems_readback_reg108.state=NAN; assert(!start(boot,session)); ems_readback_reg108.state=75;
  ems_watchdog_bms_reg213.state=0; assert(!start(boot,session)); ems_watchdog_bms_reg213.state=80;
  clock_ms=15000; assert(!start(boot,session)); clock_ms=40;
  bus[5]=1; bus[7]=16; assert(!start(boot,session)); bus[5]=0;
  assert(start(boot,session));
  reserve();
  report();
  assert(!std::get<bool>(root.at("restart_ready")) && !start(boot,session));
  assert(!done());
  clock_ms+=4;
  ++bus[0];bus[5]=1;bus[6]=clock_ms;bus[7]=3;
  if(scenario=="timeout") assert(!no_response());
  else if(scenario=="empty") receive({});
  else if(scenario=="remote") receive({1});
  else receive({0});
  assert(App.starts==0);
  raw[0]=scenario=="conflict";raw[1]=clock_ms+1;raw[2]=bus[0];
  bus[5]=0;
  if(scenario=="late") clock_ms+=10000;
  if(scenario=="stale") --raw[2];
  if(scenario=="error") ++bus[2];
  if(scenario=="loss") ems_watchdog_token_seen=false;
  if(scenario=="write") bus[21]=++bus[0];
  if(scenario=="invalid") ems_fb_seen=14;
  if(scenario=="queue") modbus_1.queued=true;
  if(scenario=="busy") modbus_1.blocked=true;
  if(scenario=="open") bus[5]=1;
  bool waiting=scenario=="queue" || scenario=="busy" || scenario=="open";
  assert(done()!=waiting);
  if(scenario=="between") bus[21]=++bus[0];
  finish();
  assert(App.starts==(scenario=="native"?1:0));
  finish();
  assert(App.starts==(scenario=="native"?1:0));
  assert(!start(boot,session));
}
'''
with tempfile.TemporaryDirectory() as work:
    src = Path(work) / 'native.cpp'
    exe = Path(work) / 'native'
    src.write_text(cpp)
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    for scenario in ('native', 'remote', 'timeout', 'empty', 'error', 'loss', 'late', 'stale',
                     'write', 'invalid', 'queue', 'busy', 'open', 'conflict', 'between'):
        subprocess.run([str(exe), scenario], check=True)
print('Native maintenance and read-only profile guards passed.')
