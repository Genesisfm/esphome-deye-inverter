#include "p3_physical.h"
#include <cassert>
#include <cmath>
using namespace ems_p3;
int main() {
  assert(preflight_waitable("P3_NEXT_SAMPLE_REQUIRED",true));
  assert(preflight_waitable("P3_WAIT_FOR_MATCHING_JK_P1",true));
  assert(!preflight_waitable("P3_NEXT_SAMPLE_REQUIRED",false));
  assert(!preflight_waitable("P3_PACK_RESERVE",true));
  assert(!preflight_waitable("P3_PACK_VOLTAGE",true));
  assert(!preflight_waitable("CAP108_NOT_POSITIVE",true));
  assert(preflight_waitable("P2_SOURCE_NOT_CURRENT",true));
  {
    ems_p2::NativePreflight pre;
    assert(pre.begin(1000,10,20000));
    std::array<uint64_t,24> words{};
    for(size_t j=0;j<3;++j) {
      pre.receive(j,uint16_t(j+1));
      words[j*9]=j+1;words[j*9+1]=2001;words[j*9+2]=11+j;
    }
    assert(!pre.consume(11000,words,false)); // no ARM with an unqualified sample
    assert(pre.ready(11000,words)); // first reporting cycle may be insufficient
    assert(pre.consume(15000,words,true)); // one qualified finish, no second reads
    assert(!pre.consume(15001,words,true));
    ems_p2::NativePreflight expired;
    assert(expired.begin(1000,10,20000));
    for(size_t j=0;j<3;++j) expired.receive(j,uint16_t(j+1));
    assert(!expired.consume(21000,words,true)); // fixed expiry
  }
  ems_p2::SourceWindow w{};
  w.frame.token=std::string(32,'a');w.frame.captured=100;
  w.current=true;w.valid_until_ms=22000;
  for(size_t b:{size_t(0),size_t(12)}) {
    const double values[]={-4.5,17,18,0,3.27,3.28,1,1,1,1,1,1};
    for(size_t i=0;i<12;++i) w.frame.rows[b+i]={values[i],99,true};
  }
  for(size_t i=24;i<27;++i) w.frame.rows[i]={3,99,true};
  w.age_s.fill(1);
  Frame f{};f.token=w.frame.token;f.captured=100;
  const double values[]={45,52.4,44,52.4,700,600,550,1850,0};
  for(size_t i=0;i<roles.size();++i)f.rows[i]={values[i],99,true};
  Receiver receiver;
  assert(receiver.offer(f,100,10000));
  auto o=receiver.observe(w,100,10000);
  assert(o && std::abs(o->discharge_w-471.6)<.01 && o->minimum_import_w==550 && o->net_import_w==1850);
  assert(o->sample_at_ms==8000 && o->valid_until_ms==21000);
  assert(!limits(*o) && measured_effect(*o,495));
  auto z=*o;z.discharge_w=32;
  assert(!measured_effect(z,495) && sink(z)==1818);
  z.net_import_w=120;assert(sink(z)==0);
  z.pack1_soc=30;assert(limits(z));
  z=*o;z.discharge_w=-495;assert(!measured_effect(z,495));
  z=*o;z.discharge_w=501;assert(!measured_effect(z,495));
  z=*o;z.minimum_import_w=0;assert(measured_effect(z,495)); // phase direction is not the DC limit
  z.net_import_w=0;assert(!measured_effect(z,495));
  z.net_import_w=-50;assert(!measured_effect(z,495) && !sink(z));
  // Exact field example: 425+157+37 W and 51.6 W residual.
  auto field=f;field.rows[4].value=425;field.rows[5].value=157;
  field.rows[6].value=37;field.rows[7].value=619;field.rows[8].value=0;
  Receiver total;assert(total.offer(field,100,10000));
  auto actual=total.observe(w,100,10000);assert(actual && actual->net_import_w==619);
  actual->discharge_w=51.6;assert(sink(*actual)>500);
  // One phase can be supplying all the house demand. Subtract export.
  field.rows[4].value=650;field.rows[5].value=field.rows[6].value=0;
  field.rows[7].value=650;field.rows[8].value=700;
  Receiver exported;assert(exported.offer(field,100,10000));
  auto net=exported.observe(w,100,10000);
  assert(net && net->net_import_w==-50 && !sink(*net) && !measured_effect(*net,495));
  field.rows[8].value=0;
  Receiver unbalanced;assert(unbalanced.offer(field,100,10000));
  auto only_one=unbalanced.observe(w,100,10000);
  assert(only_one && only_one->net_import_w==650 && measured_effect(*only_one,495));
  field.rows[8].reported=96;
  Receiver incoherent;assert(incoherent.offer(field,100,10000));
  assert(!incoherent.observe(w,100,10000));
  assert(o->phase_at_ms==8000);
  // Field report: matching timestamps, oldest JK measurement seven
  // seconds old before the HA packet reaches the ESP. Never artificially
  // refresh those timestamps to satisfy the three-second wire budget.
  {
    auto field=w;auto extra=f;
    field.frame.rows[0].reported=93;field.frame.rows[12].reported=94;
    field.age_s[0]=7;field.age_s[12]=6;
    extra.rows[0].reported=extra.rows[1].reported=93;
    extra.rows[2].reported=extra.rows[3].reported=94;
    Receiver field_receiver;
    assert(field_receiver.offer(extra,102,12000));
    field.age_s[0]=9;field.age_s[12]=8;
    for(size_t j=24;j<27;++j) field.age_s[j]=3;
    auto observed=field_receiver.observe(field,102,12000);
    assert(observed && observed->valid_until_ms==15000);
    assert(observed->valid_until_ms<=12000+3000);
    assert(preflight_waitable("P3_NEXT_SAMPLE_REQUIRED",true));
  }
  assert(!receiver.offer(f,101,11000));
  assert(!receiver.observe(w,112,22000));
  auto next=f;next.captured=101;next.token=std::string(32,'b');
  assert(receiver.offer(next,100,10100)); // future evidence not used
  assert(receiver.observe(w,100,10100)); // previous matched frame remains useful
  auto w2=w;w2.frame.token=next.token;w2.frame.captured=101;
  assert(!receiver.observe(w2,100,10100));
  assert(receiver.observe(w2,101,11000));
  auto bad=next;bad.captured=102;bad.token=std::string(32,'c');bad.rows[1].value=60;
  assert(receiver.offer(bad,102,12000));
  w2.frame.token=bad.token;w2.frame.captured=102;
  assert(!receiver.observe(w2,102,12000)); // incompatible cell/pack voltages
  bad.captured=103;bad.token=std::string(32,'d');bad.rows[1].value=52.4;
  bad.rows[4].reported=90;
  w2.frame.token=bad.token;w2.frame.captured=103;
  assert(receiver.offer(bad,103,13000));
  assert(!receiver.observe(w2,103,13000)); // stale power
  bad.captured=104;bad.token=std::string(32,'e');bad.rows[0].value=101;
  assert(!receiver.offer(bad,104,14000));
  assert(!receiver.present());

  // Run the deployed physical provider, without replacement grant flags.
  // Normal TOU first supplies the house. Import is observed only at zero.
  using namespace ems_m3b;
  ems_p2::NativeInputs n{};
  n.relay=5;n.ccl=240;n.dcl=255;n.cap108=75;n.cap109=n.cap128=120;
  n.heartbeat_age=n.ccl_age=n.dcl_age=n.age108=n.age109=n.age128=n.age552=100;
  n.bus[0]=100;n.bus[8]=99;
  n.output_stamp.fill(19001);
  n.output_a={4,-6,5};n.output_v={230,231,229};n.output_w={900,1300,1100};
  {
    // Measured JK and P1 baseline 29 Dec 23:15, synthetic AC output.
    auto data=w.frame;
    data.rows[0].value=-26.185;data.rows[12].value=-29.058;
    data.rows[24].value=2;data.rows[25].value=3;data.rows[26].value=1;
    assert(!ems_p2::baseline_values(data) && !start_limits(n,data,20000));
    auto x=transfer(n,data,20000);
    assert(!x.reason && x.until==31000 && x.projected[0]==6 && x.projected[1]==8 && x.projected[2]==7);
    auto veto=data;
    veto.rows[0].value=.51;
    assert(restart_load_ok(data,nullptr,n) && !restart_load_ok(data,&veto,n));
    assert(start_limits(n,veto,20000));
    auto low=n;low.dcl=55;
    assert(start_limits(low,data,20000) && !restart_load_ok(data,nullptr,low));
    low=n;low.cap109=55;assert(start_limits(low,data,20000));
    assert(transfer(n,data,31000).reason);
    auto stale=n;stale.output_stamp[1]=0;assert(transfer(stale,data,20000).reason);
    stale=n;stale.output_a[1]=std::nan("");assert(transfer(stale,data,20000).reason);
    stale=n;stale.output_v[0]=0;assert(transfer(stale,data,20000).reason);
    stale=n;stale.output_a.fill(0);assert(transfer(stale,data,20000).reason);
    stale=n;stale.output_stamp[7]=16000;assert(transfer(stale,data,20000).reason);
    data.rows[25].value=17;
    assert(!start_limits(n,data,20000)); // 17 + 5 = 22 A in P1 order
    auto larger=n;larger.output_w[2]=-1400;
    assert(start_limits(larger,data,20000));
    data.rows[25].value=17.1;
    assert(std::string(start_limits(n,data,20000))=="P3_TRANSFER_L2");
    data.rows[25].value=23;
    assert(!ems_p2::pack_values_ok(data,true));
    data.rows[25].value=3;data.rows[3].value=1;
    assert(!ems_p2::pack_values_ok(data,true));
    data.rows[3].value=0;data.rows[1].value=53;
    assert(!ems_p2::pack_values_ok(data,true));
  }
  n.remote[0]=0;n.remote[9]=2;n.remote[18]=800;
  n.remote[1]=n.remote[10]=n.remote[19]=19001;
  n.remote[2]=89;n.remote[11]=90;n.remote[20]=91;
  ems_p2::Receiver jk;
  ems_p3::Receiver power;
  TrialInput i{};
  i.phase=Phase::Locked;i.soc=800;i.completion=3000;
  DischargeRequest q{{{123,1,{123,1,42,{66,1,2,1,27}},140000},1},
                       500000,80000,20000,220000,320000};
  const char *why="NONE";
  auto packet=[&](uint64_t t,char id,double current,double import_w,double export_w=0) {
    auto u=w.frame;auto x=f;
    i.now=t;n.wall=100+t/1000;
    n.heartbeat=x.token=u.token=std::string(32,id);
    x.captured=u.captured=n.wall;
    for(auto &row:u.rows) row.reported=n.wall;
    for(auto &row:x.rows) row.reported=n.wall;
    u.rows[0].value=u.rows[12].value=current;
    x.rows[4].value=x.rows[5].value=x.rows[6].value=import_w;
    x.rows[7].value=3*import_w;x.rows[8].value=export_w;
    assert(jk.accept(u,n.wall,t));
    assert(power.offer(x,n.wall,t));
  };
  auto sample=[&](){return physical_discharge_evidence(q,i,n,jk,power,why);};
  packet(10000,'1',-26,0);
  auto single=jk.qualified_window(n.wall,i.now,n.heartbeat,true,false);
  assert(single && !jk.stable_discharge(*single));
  packet(20000,'2',-47,0); // large normal TOU load step (e.g. Quooker)
  auto qualified=jk.qualified_window(n.wall,i.now,n.heartbeat,true,false);
  assert(qualified && jk.stable_discharge(*qualified) && !jk.stable_baseline(*qualified));
  assert(!jk.qualified_window(n.wall,i.now,n.heartbeat,true,true));
  // Regression: idle status + P3 report while P2 is blocked by TOU load.
  // Never reuse the previous window when a report goes stale.
  ems_p2::SourceWindow report{};
  for(unsigned k=0;k<256;++k) {
    assert(jk.read_window(report,n.wall,i.now,n.heartbeat));
    assert(!jk.qualifies(report,true,true) && jk.qualifies(report,true,false));
    assert(!baseline(n,jk,report,i.now,true));
    auto observed=power.observe(report,n.wall,i.now);
    assert(observed && !limits(*observed) && !sink(*observed));
    assert(!jk.read_window(report,n.wall+12,i.now+12000,n.heartbeat));
    assert(!power.observe(report,n.wall,i.now) && !jk.qualifies(report,true,false));
  }
  assert(qualified->current && qualified->frame.token==n.heartbeat);
  n.output_a[2]=20;assert(!sample().entry.current);
  n.output_a[2]=5;
  n.relay=0;assert(!sample().entry.current);n.relay=5;
  auto entry=sample();
  assert(entry.entry.admission(q,i.now,i.completion));
  assert(!entry.entry.candidate(q,i.now,i.completion)); // no pre-zero positive grant
  i.phase=Phase::Entry;
  auto pending=qualified->frame;
  pending.token=std::string(32,'9');pending.captured=n.wall+1;
  pending.rows[0].value=-26;pending.rows[12].value=-26;
  for(auto &row:pending.rows) row.reported=pending.captured;
  assert(std::string(jk.offer(pending,n.wall,i.now))=="WAITING_FOR_CLOCK");
  assert(sample().entry.current); // change is not a veto while both frames meet the limits
  n.output_a[0]=20;assert(!sample().entry.current);n.output_a[0]=4;
  n.cap109=90;assert(!sample().entry.current);n.cap109=120;
  // Heartbeat and observation tokens need not arrive in lockstep. Test
  // a genuinely expired coherent window instead of a different live token.
  auto stale_i=i;stale_i.now+=12000;
  auto stale_n=n;stale_n.wall+=12;
  auto gap=physical_discharge_evidence(q,stale_i,stale_n,jk,power,why);
  assert(!gap.entry.current && gap.wait_for_sample);
  assert(std::string(jk.poll(n.wall+1,i.now+1000))=="ACCEPTED_AFTER_CLOCK_CATCHUP");
  // Real provider, after remote mode-on read and before watchdog FC03.
  // P2 can arrive before P3. A missing companion can never authorize a
  // frame. A stale mode or an alarm still requires the existing stop.
  {
    auto probe=i;auto hw=n;
    probe.activated_at=21000;probe.now=22000;probe.last_raw=21000;
    hw.wall+=2;hw.remote[0]=1;hw.remote[1]=21001;hw.remote[2]=102;
    auto readback=[&](){return physical_discharge_evidence(q,probe,hw,jk,power,why);};
    auto transit=readback();
    assert(transit.wait_for_sample && !transit.entry.current && transit.stop_authorized);
    assert(std::string(transit.blocker)=="P3_JK_P1_NOT_MATCHED");
    hw.relay=0;auto veto=readback();
    assert(!veto.wait_for_sample && veto.stop_authorized && std::string(veto.blocker)=="RELAY_NOT_READY");
    hw.relay=5;probe.cancelled=true;
    assert(!readback().wait_for_sample);probe.cancelled=false;
    probe.now=51000;auto expired=readback();
    assert(!expired.wait_for_sample && std::string(expired.blocker)=="P3_MODE_NOT_CONFIRMED");
  }
  i.phase=Phase::ZeroObservation;i.activated_at=26000;i.last_raw=28000;
  n.remote[0]=1;n.remote[1]=26001;n.remote[2]=102;n.bus[0]=103;
  packet(30000,'3',-.25,550);
  auto zero=sample();assert(zero.zero_verified && zero.stop_authorized);
  {
    // 13/0/0 W, 64 W residual: no blind minimum step, no new
    // allowance on an unchanged report or a single refreshed phase.
    auto field=*o;
    field.minimum_import_w=0;field.phase_import_w={13,0,0};field.net_import_w=13;
    field.discharge_w=.489*52.392+.741*52.395;
    auto first=zero;first.entry.sink_dc_w=sink(field);
    assert(!first.entry.candidate(q,i.now,i.completion));
    SinkWait wait;
    assert(wait.waiting(30000,first));
    assert(wait.waiting(31000,zero));
    auto later=zero;later.phase_report[0]++;
    assert(wait.waiting(31500,later));
    later.phase_report[1]++;later.phase_report[2]++;
    assert(wait.waiting(34000,later)); // total demand is still the old measurement
    later.phase_report[3]++;later.phase_report[4]++;
    assert(!wait.waiting(35000,later));
    assert(!wait.expired(41999,26000,140000,3000));
    assert(wait.expired(42000,26000,140000,3000));
    assert(wait.expired(39000,15000,140000,3000));
    assert(wait.expired(36000,26000,42000,3000));
    assert(wait.since==30000);
  }
  auto word=zero.entry.candidate(q,i.now,i.completion);
  assert(word && word->magnitude==33);
  i.phase=Phase::EffectObservation;i.output_at=31000;i.last_raw=32000;i.applied=495;
  packet(35000,'4',-4.5,50);
  auto effect=sample();
  assert(effect.effect_verified && effect.continuation_ok && !effect.native_verified);
  i.last_raw=34500;assert(!sample().effect_verified);i.last_raw=32000;
  n.heartbeat_age=16000;
  assert(!sample().continuation_ok && sample().stop_authorized);
  n.heartbeat_age=0;n.bus[4]=1;assert(!sample().stop_authorized);n.bus[4]=0;
  packet(36000,'8',-4.5,50,151);
  assert(!sample().continuation_ok && !sample().effect_verified && sample().stop_authorized);
  packet(40000,'5',4.5,50);
  assert(!sample().effect_verified && !sample().continuation_ok);
  packet(45000,'6',-5,50);
  assert(!sample().effect_verified && !sample().continuation_ok);
  i.phase=Phase::NativeObservation;i.native_read_at=46500;i.native_id=112;
  i.last_raw=46500;n.bus[0]=112;n.bus[21]=111;
  n.remote[0]=0;n.remote[1]=46501;n.remote[2]=112;
  packet(50000,'7',-7,0);
  assert(!sample().native_verified);
  i.native_at=49000;assert(sample().native_verified);
  n.remote[2]=102;assert(!sample().native_verified);n.remote[2]=112;
  n.bus[21]=113;assert(!sample().native_verified);n.bus[21]=111;
  i.now=320000;assert(!sample().native_verified);
}
