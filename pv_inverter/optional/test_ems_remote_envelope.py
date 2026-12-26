#!/usr/bin/env python3
"""F8 host envelope test using the real F7A fixture header; no hardware."""
from pathlib import Path
import subprocess
import tempfile

directory = Path(__file__).resolve().parent
cpp = r"""
#include "ems_remote_envelope_fixture.h"
#include <cassert>
#include <iostream>
#include <limits>
using namespace ems_remote_fixture;
static_assert(!EnvelopeFixture::has_hardware_route);

Context context(Time now, Id generation=1, Mode mode=Mode::Native) {
  Context c;
  c.scope={9,generation,41,{1,2,3,4,5}};
  c.authorized=c.checks_ok=c.local_ok=c.owner_clear=true;
  c.native_baseline=c.transport_drained=true;
  c.mode=mode; c.policy_until=now+100; c.observations_until=now+80;
  return c;
}
// Same synthetic values as EMS test_remote_net_charge_fixture (not a mapping).
const Limits limits{900,20,90};
const Intent intent{1000,800,300,15,20,85};
Envelope admitted(EnvelopeFixture &g, Context &c) {
  assert(g.confirm_native(100,c,true));
  auto t=g.issue(100,c,limits);
  assert(t.valid() && t.boot==42 && t.challenge==1 && t.deadline==180);
  Envelope e{{t,1},intent};
  assert(g.accept(101,c,limits,e));
  return e;
}
void finish(EnvelopeFixture &g, Context &c, Envelope e, Time now) {
  assert(g.before_send(now,c,limits,e));
  assert(g.event(now+1,c,limits,e.request.ticket,e.request.sequence,Event::Sent));
  assert(g.event(now+2,c,limits,e.request.ticket,e.request.sequence,Event::Ack));
  c.mode=Mode::Remote;
  assert(g.event(now+3,c,limits,e.request.ticket,e.request.sequence,Event::RawMatch));
  assert(g.event(now+4,c,limits,e.request.ticket,e.request.sequence,Event::EffectMatch));
  assert(g.state()==State::Active);
}
int main() {
  assert(intent.valid(limits));
  for (int i=0;i<8;i++) {
    auto x=intent;
    switch(i) {
      case 0:x.requested_grid_w=0;break;
      case 1:x.grid_start_budget_w=901;break;
      case 2:x.charge_current_a=21;break;
      case 3:x.total_charge_ceiling_a=21;break;
      case 4:x.target_soc=91;break;
      case 5:x.requested_solar_charge_w=-1;break;
      case 6:x.charge_current_a=std::numeric_limits<double>::quiet_NaN();break;
      case 7:x.grid_start_budget_w=std::numeric_limits<double>::infinity();break;
    }
    assert(!x.valid(limits));
  }
  {
    EnvelopeFixture g(42);
    auto c=context(100);
    assert(!g.confirm_native(100,c,true) && !g.issue(100,c,limits).valid());
    assert(g.state()==State::Disabled);
  }
  {
    EnvelopeFixture g(42,true); auto c=context(100);
    assert(g.confirm_native(100,c,true));
    auto t=g.issue(100,c,limits);
    auto bad=intent; bad.grid_start_budget_w=901;
    assert(!g.accept(101,c,limits,{{t,1},bad}));
    Envelope e{{t,1},intent};
    assert(g.accept(101,c,limits,e));
    assert(!g.accept(101,c,limits,e)); // one pending
    auto changed=e; changed.intent.charge_current_a=14;
    assert(!g.before_send(102,c,limits,changed)); // no post-accept mutation
    assert(g.state()==State::FaultLocked);
  }
  {
    EnvelopeFixture g(42,true); auto c=context(100);
    auto e=admitted(g,c);
    auto lowered=limits; lowered.total_charge_a=19;
    assert(!g.before_send(102,c,lowered,e));
    assert(g.state()==State::FaultLocked);
  }
  {
    EnvelopeFixture g(42,true); auto c=context(100);
    auto e=admitted(g,c);
    finish(g,c,e,102);
    c=context(110,1,Mode::Remote);
    assert(g.tick(110,c,limits));
    auto t=g.issue(111,c,limits);
    Envelope r{{t,2},intent};
    assert(g.accept(112,c,limits,r));
    assert(!g.event(112,c,limits,e.request.ticket,1,Event::Ack));
    finish(g,c,r,113);
    c=context(120,1,Mode::Remote);
    auto reduced=limits; reduced.grid_budget_w=799;
    assert(!g.tick(120,c,reduced)); // old envelope no longer admitted
    assert(g.state()==State::FaultLocked && g.needs_native_review());
  }
  {
    EnvelopeFixture g(42,true); auto c=context(100);
    auto e=admitted(g,c);
    assert(g.before_send(102,c,limits,e));
    assert(!g.event(103,c,limits,e.request.ticket,2,Event::Sent));
    assert(g.state()==State::ReadyToSend);
    assert(g.event(103,c,limits,e.request.ticket,1,Event::Sent));
    assert(g.event(104,c,limits,e.request.ticket,1,Event::Ack));
    g.stop();
    c.mode=Mode::Remote;
    assert(!g.event(105,c,limits,e.request.ticket,1,Event::RawMatch));
    assert(g.state()==State::FaultLocked);
  }
  std::cout << "Remote F8 offline envelope scenarios passed\n";
}
"""
with tempfile.TemporaryDirectory() as tmp:
    source=Path(tmp)/"test.cpp"
    binary=Path(tmp)/"test"
    source.write_text(cpp)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",
                    "-I",str(directory),str(source),"-o",str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
