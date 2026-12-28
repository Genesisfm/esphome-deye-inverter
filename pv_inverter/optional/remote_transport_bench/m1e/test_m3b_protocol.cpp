#include "m3b_protocol.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace ems_m3b;
static void ack(Sequence &s,uint16_t reg,uint16_t value,bool write,bool countdown=false) {
  const Op *op=s.next();
  assert(op && op->reg==reg && op->value==value && op->write==write && op->countdown==countdown);
  const auto p=op->pdu();
  std::array<uint8_t,5> w{16,p[1],p[2],0,1};
  const uint16_t raw=countdown?uint16_t(value-1):value;
  std::array<uint8_t,4> r{3,2,uint8_t(raw>>8),uint8_t(raw)};
  assert(s.response({p.data(),op->size()},write?std::span<const uint8_t>(w):std::span<const uint8_t>(r)));
}
static void pair(Sequence &s,uint16_t reg,uint16_t value){ack(s,reg,value,true);ack(s,reg,value,false);}
int main() {
  assert(!physical_arm_open(999,1000));
  assert(physical_arm_open(1000,1000));
  assert(physical_arm_open(30999,1000));
  assert(!physical_arm_open(31000,1000));
  // Real P2a: 240 s passive window, 60 s candidate watchdog and 3 s
  // configured per-frame reserve -> 105 s entry window from ARM. No
  // dependency on packet age, no grace at the fixed endpoint.
  assert(physical_entry_until(1240000,60,3000)==1105000);
  assert(physical_entry_until(1240000,60,5000)==1103000);
  assert(!physical_entry_until(135000,60,3000));
  assert(!physical_entry_until(1240000,0,3000));
  assert(!physical_entry_until(1240000,60,0));
  assert(!physical_entry_until(1240000,60,UINT64_MAX));
  // A completing P2 frame is not required to reserve another transaction.
  // Same immutable deadline, no grace at/after expiry, no missing bound.
  assert(zero_entry_completion_window(990,1000,1200));
  assert(!zero_entry_completion_window(1000,1000,1200));
  assert(!zero_entry_completion_window(1001,1000,1200));
  assert(!zero_entry_completion_window(990,1000,0));
  assert(!encode(14.99,1000,30,50,90,10));
  assert(!encode(1000,1000,30,0,90,10));
  assert(!encode(1000,1000,30,50,101,10));
  assert(!encode(1000,1000,30,50,90,65535));
  assert(!encode(NAN,1000,30,50,90,10));
  auto p=encode(1000,902,18,50,89.99,10);
  assert(p && p->magnitude==60 && p->soc==899 && p->charge_word()==65476);
  auto q=encode(939,900,15,50,90,10); assert(q && q->magnitude==50);
  Sequence s;assert(!s.next());assert(!s.renew(*p));assert(!s.exit());assert(s.begin(*p));
  assert(!s.zero_observed() && !s.effect_observed());
  pair(s,1101,10);pair(s,1104,1);pair(s,1105,5);pair(s,1110,899);pair(s,1109,0);
  pair(s,1100,1);ack(s,1101,10,false,true);
  assert(s.phase()==Phase::ZeroObservation && !s.next() && !s.renew(*p));
  assert(s.zero_observed());pair(s,1109,65476);
  assert(s.phase()==Phase::EffectObservation && !s.next() && s.effect_observed());
  assert(s.renew(*p));ack(s,1101,10,true);ack(s,1101,10,false,true);
  assert(s.effect_observed());assert(s.renew(*q));
  pair(s,1110,900);pair(s,1109,65486);ack(s,1101,10,true);ack(s,1101,10,false,true);
  assert(s.effect_observed() && s.exit());pair(s,1100,0);
  assert(s.phase()==Phase::NativeObservation && !s.next() && !s.begin(*p));
  assert(s.native_observed() && !s.next());
  Sequence f;assert(f.begin(*p));auto op=*f.next();auto request=op.pdu();
  const std::array<uint8_t,5> wrong{16,4,0,0,1};
  assert(!f.response({request.data(),op.size()},wrong));assert(f.phase()==Phase::Fault && !f.next() && !f.begin(*p));
  Sequence g;assert(g.begin(*p));ack(g,1101,10,true);
  op=*g.next();request=op.pdu();const std::array<uint8_t,4> sentinel{3,2,255,255};
  assert(!g.response({request.data(),op.size()},sentinel));assert(!g.next());
  Sequence h;assert(h.begin(*p));h.fault();assert(!h.next() && !h.renew(*p) && !h.exit());
  // Actual existing protocol sequencer: zero-only trial never queues nonzero 1109.
  auto zero_entry=[](Sequence &z){
    assert(z.begin_zero(10,800)); // isolated test parameters, not hardware settings
    pair(z,1101,10);pair(z,1104,1);pair(z,1105,5);pair(z,1110,800);
    pair(z,1109,0);pair(z,1100,1);ack(z,1101,10,false,true);
    assert(z.phase()==Phase::ZeroObservation && !z.next());
    assert(!z.refresh_zero_once() && !z.expiry_native_observed());
    assert(z.zero_observed() && z.phase()==Phase::ZeroHold && !z.next());
    assert(!z.effect_observed() && !z.renew(Plan{10,800,1}));
    assert(!z.begin(Plan{10,800,1}) && !z.begin_zero(10,800));
  };
  Sequence z;assert(!z.begin_zero(65535,800) && !z.begin_zero(10,0));
  zero_entry(z);
  assert(z.refresh_zero_once());
  assert(!z.refresh_zero_once() && !z.expiry_native_observed());
  ack(z,1101,10,true);ack(z,1101,10,false,true);
  assert(z.phase()==Phase::ZeroHold && !z.next() && !z.refresh_zero_once());
  assert(z.exit());pair(z,1100,0);
  assert(z.phase()==Phase::NativeObservation && !z.next() && z.native_observed());
  Sequence expiry;zero_entry(expiry);
  assert(!expiry.expiry_native_observed());
  assert(expiry.observe_expiry() && expiry.phase()==Phase::ExpiryObservation && !expiry.next());
  assert(!expiry.refresh_zero_once() && !expiry.exit());
  assert(expiry.expiry_native_observed() && expiry.phase()==Phase::ExpiryObserved && !expiry.next());
  assert(!expiry.begin_zero(10,800) && !expiry.begin(*p) && !expiry.exit());
  // Physical trial: leave the current mode-2 and SOC setting intact.
  Sequence physical;assert(physical.begin_zero(60,800,true));
  pair(physical,1101,60);pair(physical,1104,1);ack(physical,1105,2,false);
  ack(physical,1110,800,false);pair(physical,1109,0);ack(physical,1100,1,true);
  // Final FC16 ACK ends the sequence's write route; the driver's two
  // passive readbacks are not part of this write ticket.
  assert(physical.phase()==Phase::ZeroObservation && !physical.next());
  assert(physical.observe_expiry() && !physical.next() && !physical.refresh_zero_once());
  assert(!physical.exit() && !physical.renew(*p));
  assert(physical.expiry_native_observed());
  Sequence unknown;zero_entry(unknown);unknown.fault();
  assert(!unknown.expiry_native_observed() && !unknown.refresh_zero_once() && !unknown.next());
  std::puts("P2 ZERO-ONLY SEQUENCE PASS: no nonzero command; one refresh at most; explicit exit or independently observed expiry required");
  std::puts("M3B PROTOCOL PASS: DC floor, SOC, activation-last, zero/effect separated, refresh delta, exit verification, fault locked");
}
