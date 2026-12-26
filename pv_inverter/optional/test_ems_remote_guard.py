#!/usr/bin/env python3
"""Compile the offline F7A guard, as with the existing #264 host harness.
No ESPHome build, firmware, network or hardware access.
"""
from pathlib import Path
import subprocess
import tempfile

directory = Path(__file__).resolve().parent
cpp = r"""
#include "ems_remote_guard_fixture.h"
#include <cassert>
#include <iostream>
using namespace ems_remote_fixture;

static_assert(!Guard::has_hardware_route);
Context context(Time now, Id generation=1, Mode mode=Mode::Native) {
  Context c;
  c.scope={9,generation,41,{1,2,3,4,5}};
  c.authorized=c.checks_ok=c.local_ok=c.owner_clear=true;
  c.native_baseline=c.transport_drained=true;
  c.mode=mode;
  c.policy_until=now+100;
  c.observations_until=now+80;
  return c;
}
Ticket queued(Guard &g, Time now, Context &c) {
  assert(g.confirm_native(now,c,true));
  auto t=g.issue(now,c);
  assert(t.valid() && t.deadline==now+80);
  assert(g.accept(now+1,c,{t,1}));
  assert(!g.accept(now+1,c,{t,1})); // same request cannot queue again
  return t;
}
void finish(Guard &g, Time now, Context &c, Ticket t) {
  assert(g.before_send(now,c,t));
  assert(g.event(now+1,c,t,Event::Sent));
  assert(g.event(now+2,c,t,Event::Ack));
  assert(g.state()==State::Acked);
  c.mode=Mode::Remote;
  assert(g.event(now+3,c,t,Event::RawMatch));
  assert(g.state()==State::RawVerified);
  assert(g.event(now+4,c,t,Event::EffectMatch));
  assert(g.state()==State::Active);
}

int main() {
  // Disabled leaves native A alone. No fixture activation or boot replay.
  {
    Guard g(42);
    auto c=context(1);
    assert(g.state()==State::Disabled && !g.needs_native_review());
    assert(!g.confirm_native(1,c,true) && !g.issue(1,c).valid());
    g.stop();
    assert(g.state()==State::Disabled);
    Guard missing_boot(0,true);
    assert(missing_boot.state()==State::Disabled);
  }
  {
    Guard g(42,true);
    auto c=context(10);
    assert(g.state()==State::BootLocked && g.needs_native_review());
    assert(!g.issue(10,c).valid());
    assert(!g.confirm_native(10,c,false));
    c.transport_drained=false;
    assert(!g.confirm_native(10,c,true));
    c.transport_drained=true; c.mode=Mode::Unknown;
    assert(!g.confirm_native(10,c,true));
    c.mode=Mode::Native;
    assert(g.confirm_native(10,c,true));
    c.authorized=false;
    assert(!g.issue(10,c).valid());
    assert(g.state()==State::Native && !g.needs_native_review());
  }
  // Capability is receiver scoped and cannot be extended at receipt.
  {
    Guard g(42,true);
    auto c=context(100);
    assert(g.confirm_native(100,c,true));
    auto t=g.issue(100,c);
    auto bad=t; ++bad.boot;
    assert(!g.accept(101,c,{bad,1}));
    bad=t; ++bad.deadline;
    assert(!g.accept(102,c,{bad,1}));
    bad=t; ++bad.scope.session;
    assert(!g.accept(103,c,{bad,1}));
    assert(!g.accept(104,c,{t,0}));
    // Fresh measurements/authorization do not renew this old challenge.
    c=context(179);
    assert(!g.accept(180,c,{t,1}));
    assert(g.state()==State::FaultLocked);
  }
  // Happy path: four different milestones, never merely a HA/Modbus ACK.
  // Refresh uses a new one-shot challenge and strictly increasing sequence.
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    finish(g,102,c,t);
    assert(g.needs_native_review());
    c=context(120,1,Mode::Remote);
    auto refresh=g.issue(120,c);
    assert(refresh.valid() && refresh.challenge!=t.challenge);
    assert(!g.accept(121,c,{t,99}));
    assert(!g.accept(121,c,{refresh,1}));
    assert(g.accept(121,c,{refresh,2}));
    assert(!g.event(121,c,t,Event::Ack)); // stale callback
    finish(g,122,c,refresh);
    c=context(199,1,Mode::Remote);
    assert(g.tick(199,c));
    assert(!g.tick(200,c)); // refresh's receiver-issued expiry, exclusive
    assert(g.state()==State::FaultLocked && g.needs_native_review());
  }
  // Expiry after queue, at actual send eligibility, cannot be rebased.
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    c=context(179);
    assert(!g.before_send(180,c,t));
    assert(!g.event(180,c,t,Event::Sent));
    assert(g.state()==State::FaultLocked && g.needs_native_review());
  }
  // Renewal is not confirmed just because its challenge was accepted.
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c); finish(g,102,c,t);
    c=context(170,1,Mode::Remote);
    auto r=g.issue(170,c);
    assert(g.accept(171,c,{r,2}));
    assert(g.before_send(172,c,r));
    assert(g.event(173,c,r,Event::Sent));
    assert(!g.event(180,c,r,Event::Ack)); // previous lease has expired
    assert(g.state()==State::FaultLocked);
  }
  // Local and remote authorization faults latch before dispatch.
  for (int i=0;i<8;++i) {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    switch(i) {
      case 0: c.authorized=false; break;
      case 1: c.checks_ok=false; break;
      case 2: c.local_ok=false; break;
      case 3: c.owner_clear=false; break;
      case 4: c.policy_until=102; break;
      case 5: c.observations_until=102; break;
      case 6: ++c.scope.revisions[2]; break;
      case 7: c.mode=Mode::Unknown; break;
    }
    assert(!g.before_send(102,c,t));
    assert(g.state()==State::FaultLocked);
  }
  // Different failure classes do not authorize a retry or claim native.
  for (Event error : {Event::NotSent,Event::Timeout,Event::Error,
                      Event::CustomResponse,Event::RawMismatch,Event::EffectMismatch}) {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    assert(g.before_send(102,c,t));
    if (error!=Event::NotSent) assert(g.event(103,c,t,Event::Sent));
    assert(!g.event(104,c,t,error));
    assert(g.state()==State::FaultLocked && g.needs_native_review());
    assert(!g.before_send(105,c,t));
    assert(!g.event(106,c,t,Event::Ack));
  }
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    assert(g.before_send(102,c,t));
    assert(!g.event(103,c,t,Event::Ack)); // missing Sent
    assert(g.state()==State::FaultLocked);
  }
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    assert(g.before_send(102,c,t));
    assert(g.event(103,c,t,Event::Sent));
    assert(g.event(104,c,t,Event::Ack));
    assert(!g.event(105,c,t,Event::RawMatch)); // wrong mode despite mock raw match
    assert(g.state()==State::FaultLocked);
  }
  // Stop wins even if a callback was in flight. No automatic rearm;
  // verified native + drained transport + new generation are required.
  {
    Guard g(42,true);
    auto c=context(100);
    auto t=queued(g,100,c);
    assert(g.before_send(102,c,t));
    g.stop();
    assert(!g.event(103,c,t,Event::Sent));
    c=context(104,1,Mode::Remote);
    assert(!g.confirm_native(104,c,true));
    c.mode=Mode::Native; c.transport_drained=false;
    assert(!g.confirm_native(104,c,true));
    c.transport_drained=true;
    assert(!g.confirm_native(104,c,false));
    assert(g.confirm_native(104,c,true));
    assert(!g.issue(104,c).valid()); // old generation
    c=context(105,2);
    auto n=g.issue(105,c);
    assert(n.valid());
    assert(!g.accept(106,c,{t,100}));
    assert(g.accept(106,c,{n,1}));
    Guard reboot(43,true);
    c=context(107,2);
    assert(reboot.confirm_native(107,c,true));
    auto b=reboot.issue(107,c);
    assert(b.valid());
    assert(!reboot.accept(108,c,{n,1})); // previous receiver boot
  }
  // 64-bit receiver monotonic clock crosses the raw millis() boundary.
  // A raw 32-bit wrap or clock regression is not accepted as a fresh lease.
  {
    const Time start=(Time{1}<<32)-10;
    Guard g(42,true);
    auto c=context(start);
    auto t=queued(g,start,c); finish(g,start+2,c,t);
    c=context(start+20,1,Mode::Remote);
    assert(g.tick(start+20,c));
    assert(!g.tick(10,c)); // unextended/raw millis() would move backward
    assert(g.state()==State::FaultLocked);
  }
  std::cout << "Remote F7A offline guard scenarios passed\n";
}
"""

with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / "test.cpp"
    binary = Path(tmp) / "test"
    source.write_text(cpp)
    subprocess.run(
        ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
         "-I", str(directory), str(source), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
