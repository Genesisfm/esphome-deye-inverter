#include "p2_observation.h"
#include "ems_remote_guard_fixture.h"
#include <cassert>
#include <iostream>
using namespace ems_p2;
int main() {
  assert(near_zero_current(-0.734) && near_zero_current(-0.61));
  assert(near_zero_current(0) && near_zero_current(1.0) && near_zero_current(-1.0));
  assert(!near_zero_current(1.001) && !near_zero_current(-1.001) && !near_zero_current(std::nan("")));
  assert(!baseline_current(0.61)); // admission and protection unchanged
  // A stale/manual observation cannot arm; only this batch's three callbacks
  // plus newer matching monitor entries can finish within the bounded window.
  NativePreflight pre;
  std::array<uint64_t,24> words{};
  assert(pre.begin(1000,100));
  assert(!pre.begin(1001,101));
  for(size_t i=0;i<3;++i) {
    size_t off=i*9;
    uint16_t raw=i==0?0:i==1?2:800;
    pre.receive(i,raw);
    words[off]=raw;words[off+1]=900;words[off+2]=99;
  }
  assert(!pre.ready(1100,words));
  for(size_t i=0;i<3;++i) {words[i*9+1]=1051+i;words[i*9+2]=101+i;}
  assert(pre.ready(1100,words));
  words[9]=5;assert(!pre.ready(1100,words));words[9]=2;
  assert(!pre.ready(11000,words));
  assert(!pre.consume(1100,words,false)); // full read batch waits for qualified source
  assert(pre.active && pre.mask==7);
  assert(pre.consume(6100,words,true)); // exact same reads, no second preflight
  assert(!pre.consume(6101,words,true));assert(!pre.begin(6200,110));
  NativePreflight incomplete;assert(incomplete.begin(1000,100));
  incomplete.receive(0,0);incomplete.receive(1,2);
  assert(!incomplete.ready(1100,words));
  // A read-only batch may be reset ONLY after all callbacks and an explicit
  // safe caller decision, with no reuse of prior request identities.
  NativePreflight reset;assert(reset.begin(1000,100));
  reset.receive(0,0);reset.receive(1,2);
  assert(!reset.reset_completed(true));
  reset.receive(2,800);assert(!reset.reset_completed(true));
  reset.stop();assert(!reset.reset_completed(false));
  assert(reset.reset_completed(true) && reset.mask==0 && !reset.begun);
  assert(reset.begin(2000,110));reset.receive(0,0);reset.receive(1,2);reset.receive(2,800);
  assert(!reset.ready(2100,words)); // old reads cannot satisfy new request floor
  for(size_t i=0;i<3;++i) {words[i*9+1]=2051+i;words[i*9+2]=111+i;}
  assert(reset.consume(2100,words,true));assert(!reset.reset_completed(true));
  NativeInputs native;
  native.heartbeat_age=native.ccl_age=native.dcl_age=native.age108=native.age109=
      native.age128=native.age552=100;
  native.relay=5;native.ccl=240;native.dcl=255;
  native.cap108=75;native.cap109=native.cap128=120;native.bus[8]=100;
  assert(!native_gate_reason(native));
  // Supervised restart may consume only the correlated post-request FC03.
  {
    NativeInputs n=native;
    n.bus[0]=100;n.remote[1]=101;n.remote[2]=91;
    constexpr uint64_t boot=18446744073709551614ULL, session=1706298240556615431ULL;
    RestartProbe probe;
    const auto *initial_reason=probe.reason;
    assert(!probe.ready(n,false)); // current baseline not yet qualified
    n.heartbeat_age=15000;assert(!probe.ready(n,true));
    n.heartbeat_age=100;n.bus[5]=1;n.bus[7]=16;assert(!probe.ready(n,true));
    n.bus[7]=3;assert(probe.ready(n,true));
    n.bus[5]=0;assert(probe.ready(n,true));
    assert(!probe.used && !probe.active && probe.reason==initial_reason);
    assert(!probe.begin(1000,n,boot,session,0,session,true));
    assert(!probe.begin(1000,n,boot,session,boot-1,session,true));
    assert(!probe.begin(1000,n,boot,session,boot,session-1,true));
    assert(!probe.begin(1000,n,boot,session,boot,session,false)); // active or cancelled
    n.remote[0]=1;assert(!probe.ready(n,true));
    assert(!probe.begin(1000,n,boot,session,boot,session,true));
    n.remote[0]=0;assert(probe.ready(n,true));
    assert(probe.begin(1000,n,boot,session,boot,session,true));
    assert(!probe.ready(n,true));
    assert(!probe.begin(1001,n,boot,session,boot,session,true));
    assert(!probe.consume(1002,n,true,true)); // cached 0
    auto timeout=probe, failed=probe;
    assert(!timeout.consume(11000,n,true,true) && !timeout.active);
    failed.fail("ERROR");
    assert(!failed.ready(n,true) && !timeout.ready(n,true));
    assert(!failed.begin(1003,n,boot,session,boot,session,true));
    n.bus[0]=103;n.bus[5]=1;n.bus[6]=1100;n.bus[7]=3;
    auto wrong=probe;
    wrong.response(1200,n,1);
    assert(!wrong.active);
    auto stale=probe;
    n.bus[6]=900;stale.response(1200,n,0);assert(!stale.active);
    n.bus[6]=1100;
    timeout.response(11001,n,0);assert(!timeout.active);
    probe.response(1200,n,0);
    auto no_monitor=probe;
    assert(!no_monitor.consume(1201,n,true,true) && !no_monitor.active);
    n.bus[5]=0;n.remote[1]=1201;n.remote[2]=103;
    auto conflict=probe, foreign=probe, cancelled=probe, fault=probe, written=probe;
    n.remote[0]=1;
    assert(!conflict.consume(1201,n,true,true) && !conflict.active);
    n.remote[0]=0;n.remote[2]=104;
    assert(!foreign.consume(1201,n,true,true) && !foreign.active);
    n.remote[2]=103;n.bus[21]=102;
    assert(!written.consume(1201,n,true,true) && !written.active);
    n.bus[21]=0;
    assert(!cancelled.consume(1201,n,false,true) && !cancelled.active);
    n.bus[4]=1;
    assert(!fault.consume(1201,n,true,true) && !fault.active);
    n.bus[4]=0;
    assert(!probe.consume(1201,n,true,false) && probe.active); // queued one-shot
    assert(probe.consume(1202,n,true,true));
    assert(!probe.consume(1203,n,true,true));
    assert(!probe.begin(1204,n,boot,session,boot,session,true));
  }
  native.cap108=0;assert(std::string(native_gate_reason(native))=="CAP108_NOT_POSITIVE");
  native.cap108=75;assert(!native_gate_reason(native));
  native.bus[2]=1;assert(std::string(native_gate_reason(native))=="MODBUS_UNPAIRED");
  native.bus[2]=0;native.heartbeat_age=15000;
  assert(std::string(native_gate_reason(native))=="HEARTBEAT_STALE");
  native.heartbeat_age=100;native.age109=30000;
  assert(std::string(native_gate_reason(native))=="CAP109_STALE");
  Receiver r; Frame f;
  f.token=std::string(32,'a'); f.captured=100;
  for(size_t i=0;i<roles.size();++i) {
    const auto &role=roles[i];
    f.rows[i]={std::max(0.0,role.min), role.kind==2?1:99,true};
  }
  assert(r.accept(f,100,1000));
  assert(r.complete(100,1000,f.token));
  assert(r.age(0,100,1000)==1);
  assert(!r.accept(f,104,5000));
  assert(r.age(0,104,5000)==5);
  assert(r.complete(104,5000,std::string(32,'b'))); // liveness token arrived first
  assert(!r.complete(104,5000,"invalid"));
  assert(!r.complete(99,5000,f.token));
  assert(!r.complete(100,13000,f.token)); // monotonic elapsed, frozen UTC
  Frame next=f;next.token=std::string(32,'b');next.captured=110;
  next.rows[0].reported=70; // newly received packet but old source
  assert(r.accept(next,110,11000));
  assert(!r.complete(110,11000,next.token));
  assert(!r.accept(f,110,11000));
  next.captured=111;next.token=std::string(32,'c');
  for(auto &s:next.rows) s.reported=110;
  next.rows[6].value=29; // JK frame age adds to transport age
  assert(r.accept(next,111,12000));
  assert(!r.complete(111,12000,next.token));
  next.captured=112;next.token=std::string(32,'d');next.rows[6].value=0;
  next.rows[2].valid=false;
  assert(r.accept(next,112,13000));
  assert(!r.complete(112,13000,next.token));
  r.invalidate();assert(!r.present());
  assert(!r.accept(next,112,13000)); // invalidation does not erase replay floor
  // Field evidence: two seconds of UTC offset. No future packet accepted.
  Receiver delayed; Frame near=f;
  assert(!delayed.accept(near,98,1000));
  assert(std::string(delayed.offer(near,98,1000))=="WAITING_FOR_CLOCK");
  assert(delayed.pending() && !delayed.present());
  assert(std::string(delayed.offer(near,99,2000))=="REPLAY");
  assert(!delayed.poll(99,2000));
  assert(!delayed.present());
  assert(std::string(delayed.poll(100,3000))=="ACCEPTED_AFTER_CLOCK_CATCHUP");
  assert(delayed.complete(100,3000,near.token));
  assert(delayed.age(0,100,3000)==3); // original source age + 2 s wait
  assert(!delayed.complete(100,13000,near.token)); // original receive lifetime
  Receiver expired;
  assert(std::string(expired.offer(near,98,1000))=="WAITING_FOR_CLOCK");
  assert(std::string(expired.poll(100,13000))=="PENDING_EXPIRED");
  assert(!expired.present());
  assert(std::string(expired.offer(near,100,13001))=="REPLAY");
  Receiver far;
  assert(std::string(far.offer(near,87,1000))=="CLOCK_BEHIND_CAPTURE");
  Receiver regression;
  assert(std::string(regression.offer(near,98,1000))=="WAITING_FOR_CLOCK");
  assert(std::string(regression.poll(97,2000))=="CLOCK_REGRESSION");
  Frame stale=near; stale.token=std::string(32,'b');stale.captured=105;
  for(auto &s:stale.rows) s.reported=104;
  stale.rows[0].reported=77; // 28 + 2 s wait = 30 s
  assert(std::string(delayed.offer(stale,103,6000))=="WAITING_FOR_CLOCK");
  assert(std::string(delayed.poll(105,8000))=="ACCEPTED_AFTER_CLOCK_CATCHUP");
  assert(!delayed.complete(105,8000,stale.token));
  // Same source window used by future provider; observe rather than grant.
  Receiver window;
  assert(window.offer(f,100,1000)==std::string("ACCEPTED"));
  auto w=window.source_window(100,1000,f.token);
  assert(w && w->valid_until_ms==13000 && w->age_s[0]==1 && w->frame.captured==100);
  SourceWindow report{};
  for(unsigned i=0;i<1000;++i) {
    assert(window.read_window(report,100,1000+i,f.token));
    assert(report.current && report.valid_until_ms>=12999 && report.valid_until_ms<=13000);
    assert(report.frame.token==f.token);
    // Rendering a report may narrow its deadline, never change the underlying grant.
    report.valid_until_ms=1;
  }
  assert(!window.read_window(report,99,5000,f.token));
  assert(!report.current && !report.valid_until_ms && !window.qualifies(report,false,false));
  assert(window.read_window(report,104,5000,f.token));
  assert(report.valid_until_ms==13000 && report.age_s[0]==5);
  auto later=window.source_window(104,5000,f.token);
  assert(later && later->valid_until_ms==w->valid_until_ms); // status does not renew
  assert(!window.source_window(99,5000,f.token));
  assert(!window.source_window(112,13000,f.token));
  Frame newer=f; newer.token=std::string(32,'z'); // invalid token
  assert(window.offer(newer,104,5000)==std::string("CAPTURE_INVALID"));
  newer.token=std::string(32,'b');newer.captured=105;
  for(auto &s:newer.rows) s.reported=104;
  newer.rows[6].value=25; // effective source age 26s at capture
  auto before_packet=window.source_window(104,5000,newer.token);
  assert(before_packet && before_packet->current && before_packet->valid_until_ms==13000);
  assert(window.offer(newer,104,5000)==std::string("WAITING_FOR_CLOCK"));
  auto pending=window.source_window(104,5000,newer.token);
  assert(pending && pending->frame.token==f.token && pending->valid_until_ms==13000);
  assert(window.complete(104,5000,f.token)); // still the original accepted frame
  assert(!window.source_window(112,13000,newer.token)); // waiting never renews it
  assert(window.poll(105,6000)==std::string("ACCEPTED_AFTER_CLOCK_CATCHUP"));
  auto short_window=window.source_window(105,6000,newer.token);
  assert(short_window && short_window->age_s[6]==27 && short_window->valid_until_ms==9000);
  assert(report.frame.token==f.token); // no alias across clock catchup
  assert(window.read_window(report,105,6000,newer.token));
  assert(report.frame.token==newer.token && report.valid_until_ms==9000);
  assert(!window.read_window(report,108,9000,newer.token) && !report.current);
  assert(!window.source_window(108,9000,newer.token));
  assert(window.source_window(105,6000,f.token)); // packet arrived first
  // Stable discharge must be based on two distinct source reports per pack.
  Receiver trial; Frame one=f;one.captured=200;one.token=std::string(32,'1');
  for(auto &row:one.rows) row.reported=200;
  one.rows[0].value=-8.7;one.rows[12].value=-9.0;
  one.rows[24].value=2;one.rows[25].value=2;one.rows[26].value=1;
  assert(trial.accept(one,200,1000));
  auto first=trial.source_window(200,1000,one.token);
  assert(first && !trial.stable_baseline(*first));
  Frame two=one;two.captured=205;two.token=std::string(32,'2');
  assert(trial.accept(two,205,6000)); // new packet, repeated reports
  auto repeated=trial.source_window(205,6000,two.token);
  assert(repeated && !trial.stable_baseline(*repeated));
  Frame three=two;three.captured=210;three.token=std::string(32,'3');
  three.rows[0].reported=210;three.rows[12].reported=210;
  three.rows[0].value=-9.4;three.rows[12].value=-8.0;
  assert(trial.accept(three,210,11000));
  auto stable=trial.source_window(210,11000,three.token);
  assert(stable && trial.stable_baseline(*stable));
  auto bad=*stable;bad.frame.rows[24].value=10.1;
  assert(!trial.stable_baseline(bad));
  bad=*stable;bad.frame.rows[12].value=-15.1;
  assert(!baseline_in_bounds(bad));
  bad=*stable;bad.frame.rows[12].value=0.6;
  assert(!baseline_in_bounds(bad));
  bad=*stable;bad.age_s[0]=20;
  assert(!trial.stable_baseline(bad)); // preceding independent sample aged out
  Frame four=three;four.captured=220;four.token=std::string(32,'4');
  four.rows[0].reported=220;four.rows[12].reported=220;four.rows[0].value=-13;
  assert(trial.accept(four,220,21000));
  auto changed=trial.source_window(220,21000,four.token);
  assert(changed && !trial.stable_baseline(*changed)); // step exceeds 2 A
  trial.invalidate();
  assert(!trial.stable_baseline(*changed));
  // One coherent qualification throughout commissioning, regardless of
  // raw heartbeat/attribute ordering. The original source ages still apply.
  Frame a=f;a.token=std::string(32,'a');a.captured=300;
  for(size_t i=0;i<roles.size();++i) a.rows[i]={0,300,true};
  for(size_t base:{size_t(0),size_t(12)}) {
    a.rows[base].value=-8;
    a.rows[base+1].value=a.rows[base+2].value=16;
    a.rows[base+4].value=a.rows[base+5].value=3.3;
    for(size_t j:{size_t(7),size_t(9),size_t(10),size_t(11)}) a.rows[base+j].value=1;
  }
  assert(pack_values_ok(a,true) && baseline_values(a));
  for(bool admission:{true,false}) for(bool baseline:{true,false}) {
    Receiver entry;
    auto qualified=[&](int64_t wall,uint64_t mono,const std::string &token) {
      return entry.qualified_window(wall,mono,token,admission,baseline);
    };
    assert(entry.offer(a,300,1000)==std::string("ACCEPTED"));
    auto initial=qualified(300,1000,a.token);
    assert(initial && initial->current && initial->valid_until_ms==13000);
    Frame b=a;b.captured=305;b.token=std::string(32,'b');
    auto gap=qualified(305,6000,b.token);
    assert(gap && gap->frame.token==a.token && gap->valid_until_ms==initial->valid_until_ms);
    assert(entry.offer(b,305,6105)==std::string("ACCEPTED"));
    assert(qualified(305,6105,b.token)->frame.token==b.token);
    Frame c=b;c.captured=310;c.token=std::string(32,'c');
    for(auto &row:c.rows) row.reported=310;
    assert(entry.offer(c,310,11000)==std::string("ACCEPTED"));
    auto reverse=qualified(310,11000,b.token);
    assert(reverse && reverse->frame.token==c.token && reverse->valid_until_ms==23000);
    Frame d=c;d.captured=315;d.token=std::string(32,'d');
    assert(entry.offer(d,314,15000)==std::string("WAITING_FOR_CLOCK"));
    auto clock=qualified(314,15000,d.token);
    assert(clock && clock->frame.token==c.token && clock->valid_until_ms==23000);
    assert(!qualified(313,15105,d.token)); // clock regression
    assert(!qualified(322,23000,d.token)); // expired previous frame
    assert(entry.poll(315,16000)==std::string("ACCEPTED_AFTER_CLOCK_CATCHUP"));
    assert(qualified(315,16000,d.token)->frame.token==d.token);
    assert(!qualified(315,16000,"invalid"));
    entry.invalidate();
    assert(!qualified(315,16000,d.token));
  }
  Frame b=a;b.captured=305;b.token=std::string(32,'b');
  auto rejects_pending=[&](Frame bad,bool admission,bool baseline) {
    Receiver source;assert(source.accept(a,300,1000));
    assert(source.offer(bad,304,5000)==std::string("WAITING_FOR_CLOCK"));
    assert(!source.qualified_window(304,5000,bad.token,admission,baseline));
  };
  Frame bad_frame=b;bad_frame.rows[3].value=1;
  rejects_pending(bad_frame,true,true);rejects_pending(bad_frame,false,false);
  bad_frame=b;bad_frame.rows[24].value=26;
  rejects_pending(bad_frame,true,true);rejects_pending(bad_frame,false,false);
  bad_frame=b;bad_frame.rows[24].value=23;
  rejects_pending(bad_frame,true,false);
  bad_frame=b;bad_frame.rows[2].valid=false;
  rejects_pending(bad_frame,true,true);rejects_pending(bad_frame,false,false);
  bad_frame=b;bad_frame.rows[0].value=-11;
  rejects_pending(bad_frame,true,true);
  Receiver rejected;assert(rejected.accept(a,300,1000));
  b.captured=340;
  assert(rejected.offer(b,305,6000)==std::string("CLOCK_BEHIND_CAPTURE"));
  assert(!rejected.qualified_window(305,6000,b.token,true,true));
  // Separate fixed commissioning deadline from a renewing source window.
  // Default guard remains source-bounded; no authorization on expired data.
  using namespace ems_remote_fixture;
  Context ctx;ctx.scope={1,1,1,{}};
  ctx.authorized=ctx.checks_ok=ctx.local_ok=ctx.owner_clear=true;
  ctx.native_baseline=ctx.transport_drained=true;ctx.mode=Mode::Native;
  ctx.policy_until=31000;ctx.observations_until=3000;
  Guard normal(1,true);assert(normal.confirm_native(1000,ctx,true));
  assert(normal.issue(1000,ctx).deadline==3000);
  Guard commissioning(2,true);assert(commissioning.confirm_native(1000,ctx,true));
  assert(!commissioning.issue(1000,ctx,13001).valid());
  auto ticket=commissioning.issue(1000,ctx,13000);
  assert(ticket.valid() && ticket.deadline==13000);
  assert(commissioning.accept(1200,ctx,{ticket,1}));
  assert(commissioning.before_send(1400,ctx,ticket));
  assert(commissioning.event(1500,ctx,ticket,Event::Sent));
  ctx.observations_until=9000; // genuinely renewed observation, same ticket
  assert(commissioning.event(3100,ctx,ticket,Event::Ack));
  assert(commissioning.tick(8999,ctx));
  assert(!commissioning.tick(9000,ctx)); // true source expiry still locks
  Guard bounded(3,true);ctx.observations_until=4000;
  assert(bounded.confirm_native(1000,ctx,true));
  auto fixed=bounded.issue(1000,ctx,13000);
  assert(fixed.deadline==13000);
  ctx.observations_until=17000;
  assert(bounded.tick(12999,ctx));
  assert(!bounded.tick(13000,ctx)); // renewal cannot extend ticket
  // Physical entry budget is longer than 12 s, but can never prolong
  // the source window or fixed end. All ordinary ticket semantics stay.
  ctx.policy_until=241000;ctx.observations_until=13000;
  Guard physical(4,true);assert(physical.confirm_native(1000,ctx,true));
  assert(!physical.issue(1000,ctx,106000).valid());
  auto entry=physical.issue(1000,ctx,106000,true);
  assert(entry.deadline==106000);
  assert(physical.accept(1500,ctx,{entry,1}));
  assert(physical.before_send(2000,ctx,entry));
  assert(physical.event(2100,ctx,entry,Event::Sent));
  assert(physical.event(3000,ctx,entry,Event::Ack));
  // Continuous, distinct accepted source windows across the whole entry.
  for(Time now=6000;now<106000;now+=5000) {
    ctx.observations_until=now+12000;
    assert(physical.tick(now,ctx));
  }
  ctx.observations_until=117000;
  assert(physical.tick(105999,ctx));
  assert(!physical.tick(106000,ctx));
  Guard physical_stale(5,true);ctx.observations_until=13000;
  assert(physical_stale.confirm_native(1000,ctx,true));
  auto stale_ticket=physical_stale.issue(1000,ctx,106000,true);
  assert(physical_stale.accept(1500,ctx,{stale_ticket,1}));
  assert(!physical_stale.tick(13000,ctx));
  std::cout<<"P2 physical long entry, unchanged source expiry and fixed endpoint PASS\n";
  std::cout<<"P2 coherent source, preflight qualification, fixed ticket and hard limits PASS\n";
}
