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
  using Step=ReturnCheck::Step;
  // Replay the 28 Dec field boundary. First read still 1 and unchanged
  // 1101. A later 0 outside the agreed endpoint can never pass the trial.
  ReturnCheck field;
  auto poll=[&](uint64_t t) {return field.next(t,366181,60,581338,3000,true);};
  assert(poll(426180)==Step::Wait && poll(426260)==Step::Read);
  assert(field.record(426260,2992,1,60));
  assert(poll(426261)==Step::Wait && poll(431260)==Step::Read);
  assert(!field.record(431260,2992,0,60));
  assert(poll(581338)==Step::Expired && poll(711275)==Step::Expired);
  assert(field.record(711275,4993,0,60) && poll(711276)==Step::Expired);
  ReturnCheck delayed;
  assert(delayed.record(426260,2992,1,60) && delayed.record(431300,3041,0,60));
  assert(delayed.next(431301,366181,60,581338,3000,true)==Step::Confirm);
  assert(delayed.next(451300,366181,60,581338,3000,true)==Step::Read);
  assert(!delayed.record(451320,3101,1,60)); // no relapse after 0
  assert(!delayed.record(451330,3102,2,60)); // wrong remote mode
  ReturnCheck off;off.explicit_exit=true;
  assert(off.next(396180,366181,60,581338,3000,false)==Step::Wait);
  assert(off.next(396181,366181,60,581338,3000,false)==Step::Read);
  assert(physical_disable_until(546365,60)==486365);
  assert(physical_disable_until(546365,60)>411365); // actual entry ticket
  ReturnCheck nozero;nozero.explicit_exit=true;
  assert(nozero.next(408368,341289,60,546365,3000,false)==Step::Read);
  assert(nozero.record(408369,2992,1,60));
  assert(nozero.next(411366,341289,60,546365,3000,false)==Step::Disable);
  assert(off.next(406664,366181,60,581338,3000,true)==Step::Read);
  assert(off.record(407000,2880,1,60));
  assert(off.next(407001,366181,60,581338,3000,true)==Step::Disable);
  off.sent=true;off.reads_before_off=off.reads;
  assert(off.next(407002,366181,60,581338,3000,true)==Step::Wait);
  assert(!off.record(407003,2881,0,60)); // response without ACK
  off.acknowledged=true;
  assert(off.next(407004,366181,60,581338,3000,true)==Step::Read);
  assert(off.record(407005,2882,1,60));
  assert(off.next(407006,366181,60,581338,3000,true)==Step::Wait);
  assert(off.next(412005,366181,60,581338,3000,true)==Step::Read);
  assert(off.record(412100,2890,0,60));
  assert(off.next(412101,366181,60,581338,3000,true)==Step::Confirm);
  assert(!off.already_native);
  std::puts("P2 FIELD REPLAY, delayed native, immutable cutoff, explicit exit PASS");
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
  // Pure candidate arithmetic with a synthetic 50 V floor. No activation.
  {
    const auto target=encode(500,500,120,50,80,60);
    assert(target && target->magnitude*15==495 && target->soc==800 && target->watchdog==60);
    const auto grid=encode(500,400,120,50,80,60);
    const auto current=encode(500,500,7,50,80,60);
    assert(grid && grid->magnitude*15==390);
    assert(current && current->magnitude*15==345);
    assert(!encode(0,500,120,50,80,60) && !encode(-500,500,120,50,80,60));
  }
  // P3 typed identity and immutable three receiver deadlines. Same
  // provider must qualify both packs and the DC sink before every frame.
  {
    using namespace ems_remote_fixture;
    DischargeRequest q{{{111,1,{111,1,123,{1,2,3,4,5}},90000},1},
                       500000,80000,1000,180000,301000};
    assert(q.valid() && q.entry_fits(1000,3000) && !q.entry_fits(87000,3000));
    assert(q.stop_fits(176999,3000) && !q.stop_fits(177000,3000));
    assert(q.confirmation_fits(300999) && !q.confirmation_fits(301000));
    auto bad=q;bad.finish_by_ms=301001;assert(!bad.valid());
    bad=q;bad.identity.sequence=2;assert(!bad.valid());
    bad=q;bad.requested_discharge_mw=500001;assert(!bad.valid());
    DischargeEvidence e{};
    e.bound=q;e.context.scope=q.identity.ticket.scope;
    e.context.authorized=e.context.checks_ok=e.context.local_ok=e.context.owner_clear=true;
    e.context.native_baseline=e.context.transport_drained=true;e.context.mode=Mode::Native;
    e.context.policy_until=90000;e.context.observations_until=13000;
    e.sink_dc_w=600;e.dcl_a=120;e.native_discharge_cap_a=120;e.voltage_floor_v=50;
    e.pack1_soc=45;e.pack2_soc=44;e.reserve_soc=30;e.watchdog=60;e.unchanged_soc_raw=800;
    Sequence s;assert(!s.begin_discharge_trial(q,e,1000,3000));
    e.approved=e.correlated=e.current=true;
    assert(s.begin_discharge_trial(q,e,1000,3000));
    assert(s.discharge_entry_allowed(e,1000,3000));
    assert(!s.begin_discharge_trial(q,e,1000,3000));
    auto invalid=e;invalid.pack2_soc=30;assert(!s.discharge_entry_allowed(invalid,1000,3000));
    invalid=e;invalid.current=false;assert(!s.discharge_entry_allowed(invalid,1000,3000));
    invalid=e;invalid.sink_dc_w=400;assert(!s.discharge_entry_allowed(invalid,1000,3000));
    invalid=e;invalid.bound.stop_by_ms=180001;assert(!s.discharge_entry_allowed(invalid,1000,3000));
    invalid=e;invalid.bound.identity.ticket.boot=112;assert(!s.discharge_entry_allowed(invalid,1000,3000));
    assert(!s.discharge_entry_allowed(e,10000,3000));
    // Native TOU can cover the load. Only a fresh post-zero watt budget
    // may select the positive word, and only downwards.
    Sequence physical;e.defer_sink_until_zero=true;e.sink_dc_w=0;
    Sequence abandoned;assert(abandoned.begin_discharge_trial(q,e,1000,3000));
    pair(abandoned,1101,60);pair(abandoned,1104,1);
    assert(abandoned.abort_discharge_before_activation());
    ack(abandoned,1100,0,false);
    assert(abandoned.phase()==Phase::NativeObservation && !abandoned.next());
    assert(!abandoned.abort_discharge_before_activation());
    assert(abandoned.native_observed());
    assert(!abandoned.begin_discharge_trial(q,e,1000,3000));
    assert(physical.begin_discharge_trial(q,e,1000,3000));
    pair(physical,1101,60);pair(physical,1104,1);
    ack(physical,1105,2,false);ack(physical,1110,800,false);
    pair(physical,1109,0);ack(physical,1100,1,true);
    assert(!physical.abort_discharge_before_activation());
    assert(!physical.discharge_watchdog_read());
    ack(physical,1100,1,false);
    assert(physical.discharge_watchdog_read());
    // Replay the short tail seen between 1109=0 and the exit read. At
    // +30.096 s a horizon of +31.047 s cannot cover a 3 s write.
    auto tail=e;tail.context.observations_until=q.started_ms+31047;
    const auto at=q.started_ms+30096;
    assert(!physical.discharge_entry_allowed(tail,at,3000)); // still native
    tail.context.mode=Mode::Remote;
    assert(!tail.admission(q,at,3000) && !tail.candidate(q,at,3000));
    assert(physical.discharge_entry_allowed(tail,at,3000));
    assert(physical.discharge_entry_allowed(tail,tail.context.observations_until-1,3000));
    assert(!physical.discharge_entry_allowed(tail,tail.context.observations_until,3000));
    auto denied=tail;denied.context.observations_until=90000;
    assert(!physical.discharge_entry_allowed(denied,87000,3000)); // ticket
    denied=tail;denied.context.policy_until=at+3000;
    assert(!physical.discharge_entry_allowed(denied,at,3000));
    denied=tail;denied.pack1_soc=30;assert(!physical.discharge_entry_allowed(denied,at,3000));
    denied=tail;denied.dcl_a=7;assert(!physical.discharge_entry_allowed(denied,at,3000));
    denied=tail;denied.approved=false;assert(!physical.discharge_entry_allowed(denied,at,3000));
    denied=tail;denied.correlated=false;assert(!physical.discharge_entry_allowed(denied,at,3000));
    denied=tail;denied.bound.identity.ticket.boot++;
    assert(!physical.discharge_entry_allowed(denied,at,3000));
    ack(physical,1101,60,false,true);
    assert(!physical.discharge_watchdog_read());
    tail.sink_dc_w=1400;
    assert(!physical.discharge_entry_allowed(tail,at,3000));
    assert(!physical.select_discharge(tail,at,3000)); // no carry-over to power
    e.context.mode=Mode::Remote;
    assert(!physical.select_discharge(e,2100,3000));
    assert(!physical.next());
    e.sink_dc_w=221;
    assert(physical.select_discharge(e,2200,3000));
    assert(physical.discharge_watts()==210);
    assert(!physical.discharge_entry_allowed(tail,at,3000));
    e.sink_dc_w=205;
    assert(!physical.discharge_entry_allowed(e,2300,3000));
    assert(physical.exit());pair(physical,1100,0);
    assert(physical.native_observed());
  }
  // P3 discharge-first: no charge Plan conversion, no hardware execution.
  {
    auto discharge=[](double goal,double sink,double dcl,double cap,double v,double soc,double reserve) {
      return encode_discharge_candidate(goal,sink,dcl,cap,v,soc,reserve);
    };
    const auto full=discharge(500,500,255,120,50,67,30);
    assert(full && full->candidate_word()==33 && full->requested_dc_w()==495);
    assert(discharge(900,2000,255,120,50,67,30)->requested_dc_w()==495);
    assert(discharge(500,400,255,120,50,67,30)->requested_dc_w()==390);
    assert(discharge(500,500,7,120,50,67,30)->requested_dc_w()==345);
    assert(discharge(500,500,255,7,50,67,30)->requested_dc_w()==345);
    assert(!discharge(500,0,255,120,50,67,30));
    assert(!discharge(500,500,0,120,50,67,30));
    assert(!discharge(500,500,255,0,50,67,30));
    assert(!discharge(500,500,255,120,0,67,30));
    assert(!discharge(500,500,255,120,50,30,30));
    assert(!discharge(500,500,255,120,50,29,30));
    assert(!discharge(500,500,255,120,50,NAN,30));
    assert(!discharge(NAN,500,255,120,50,67,30));
    assert(!discharge(-500,500,255,120,50,67,30));
    assert(!discharge(500,14.99,255,120,50,67,30));
    // Same sequence and typed RTU framing, without live admission.
    Sequence candidate;
    assert(!candidate.begin_discharge_candidate(DischargeCandidate{34},60,800));
    assert(candidate.begin_discharge_candidate(*full,60,800));
    pair(candidate,1101,60);pair(candidate,1104,1);
    ack(candidate,1105,2,false);ack(candidate,1110,800,false);
    pair(candidate,1109,0);pair(candidate,1100,1);ack(candidate,1101,60,false,true);
    assert(candidate.phase()==Phase::ZeroObservation && !candidate.next());
    assert(!candidate.renew(Plan{60,800,33}) && !candidate.refresh_zero_once());
    assert(candidate.zero_observed());pair(candidate,1109,33);
    assert(candidate.phase()==Phase::EffectObservation && !candidate.next());
    assert(candidate.effect_observed() && !candidate.renew(Plan{60,800,33}));
    assert(candidate.exit());pair(candidate,1100,0);
    assert(candidate.phase()==Phase::NativeObservation && !candidate.next());
    assert(candidate.native_observed());
    assert(!candidate.begin_discharge_candidate(*full,60,800));
    assert(!candidate.begin_zero(60,800));
    assert(!candidate.begin(Plan{60,800,33}));
    Sequence ambiguous;
    assert(ambiguous.begin_discharge_candidate(*full,60,800));
    ambiguous.fault();
    assert(!ambiguous.next() && !ambiguous.begin_discharge_candidate(*full,60,800));
    std::puts("P3 DISCHARGE CANDIDATE PASS: fixed cap, sink, current ceilings and reserve; no physical admission");
  }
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
