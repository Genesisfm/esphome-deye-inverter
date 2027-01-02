#include "ems_remote_power.h"
#include <cassert>
#include <vector>
#include <map>
#include <iostream>
using namespace ems_remote_power;
struct Bus {
  std::map<int,uint16_t> regs{{1100,0},{1101,65535},{1104,0},{1105,2},{1109,123}};
  std::vector<std::pair<int,int>> writes;
  void step(Driver &d,uint64_t now) {
    auto op=d.op(); assert(d.begin());
    if(op.write) {d.sent();regs[op.reg]=op.value; writes.emplace_back(op.reg,op.value);d.written(now);}
    else {
      std::vector<uint16_t> vals;
      for(int i=0;i<op.count;i++) vals.push_back(regs[op.reg+i]);
      d.read(vals,now);
    }
  }
  void drain(Driver &d,uint64_t now) {
    for(int n=0; d.ready() && n<30; ++n) step(d,now);
    assert(!d.busy());
  }
};
static std::vector<uint16_t> block(int word) {
  return {1,59,0,0,1,2,0,0,0,uint16_t(word)};
}
static void queued_reduction() {
  // #588: 329 W -> HOLD -> 355 W. Replace before FC16, including when
  // the native snapshot or activation readback is still outstanding.
  for (int step=0; step<=9; ++step) {
    Driver d; Bus b;
    assert(d.submit_operator_normal("p",480,-20,100,true));
    for (int i=0; i<step; ++i) b.step(d,110+i);
    assert(!d.reduce_queued("other",481,0,120,true));
    assert(!d.reduce_queued("p",482,0,120,true));
    assert(!d.reduce_queued("p",481,-21,120,true));
    assert(!d.reduce_queued("p",481,1,120,true));
    if (!d.reduce_queued("p",481,0,121,true)) {
      std::cerr << "entry step " << step << " confirmed " << d.confirmed()
                << " unverified " << d.unverified_word() << " reason " << d.stop_reason() << '\n';
      assert(false);
    }
    b.drain(d,130);
    assert(d.state()=="ACTIVE" && d.confirmed()==0);
    assert(d.reg_ack(0)==1 && d.reg_ack(4)==1); // clear stale native 123 only
    assert(d.submit_operator_normal("p",482,-22,140,true));
    b.drain(d,150);
    assert(d.confirmed()==-22 && d.reg_ack(0)==1 && d.reg_ack(4)==2);
  }
  for (int step : {0,1,2,3}) {
    Driver d; Bus b;
    assert(d.submit_operator_normal("p",1,0,100,true));
    b.drain(d,101);
    assert(d.submit_operator_normal("p",2,-20,102,true));
    for (int i=0;i<step;++i) b.step(d,103+i);
    if (!step) {
      assert(d.reduce_queued("p",3,-10,110,true));
      b.drain(d,111);
      assert(d.confirmed()==-10 && d.reg_ack(4)==2);
    } else {
      // FC16 on bus, already verified or ACTIVE since EMS observation.
      assert(!d.reduce_queued("p",3,0,110,true));
      b.drain(d,111);
      assert(d.state()=="NATIVE" && d.reg_ack(0)==2);
    }
  }
  Driver d; Bus b;
  assert(d.submit_operator_normal("p",1,-20,100,true));
  assert(d.begin()); d.read(std::vector<uint16_t>(10,0),101);
  while (d.ready() && d.op().reg!=1109) b.step(d,102);
  assert(d.op().reg==1109);
  assert(d.begin()); // handed off, even before sent()
  assert(!d.reduce_queued("p",2,0,103,true));
  assert(d.state()=="STOPPING");
}
static void pending_reductions() {
  // Shrink at every point of the real native-entry queue, including while
  // a write or the corresponding read has been handed to the Modbus client.
  for (int target : {115,80,83,-115}) {
    const int lower=target>0 ? 50 : -50;
    for (int step=0; step<12; ++step) {
      Driver d; Bus b;
      assert(d.submit_operator_normal("p",1,target,100,true));
      for (int i=0; i<step; ++i) b.step(d,110+i);
      assert(d.pending_reduction_available(200));
      const bool progress=d.pending_renewal_available(200);
      assert(!d.submit_operator_normal("q",2,lower,200,true));
      assert(!d.submit_operator_normal("p",1,lower,200,true));
      assert(!d.submit_operator_normal("p",2,lower,200,false));
      assert(!d.submit_operator_normal("p",2,-lower,200,true));
      assert(!d.submit_operator_normal("p",2,target*2,200,true));
      assert(!d.submit_operator_normal("p",2,lower,100+LEASE_MS,true));
      assert(d.submit_operator_normal("p",2,lower,200,true));
      assert(d.lease_at()==(progress ? 200u : 100u));
      assert(!d.pending_renewal_available(201));
      assert(!d.submit_operator_normal("p",3,lower,201,true));
      assert(d.submit_operator_normal("p",3,lower/2,201,true));
      assert(d.lease_at()==(progress ? 200u : 100u));
      b.drain(d,205);
      assert(d.state()=="ACTIVE" && d.wanted()==lower/2 && d.confirmed()==lower/2);
      assert(d.reg_attempt(0)==1 && d.reg_ack(0)==1);
      assert(d.reg_attempt(4)==(step>=10 ? 3u : 2u)); // zero, [begun target,] lower
      assert(d.reg_ack(4)==d.reg_attempt(4));
    }
  }
  Driver d; Bus b;
  assert(d.submit("p",1,115,100,true,true));
  b.drain(d,101);
  // A queued increase which collapses to the original word costs no write.
  assert(d.submit("p",2,170,102,true,true));
  assert(d.submit("p",3,115,103,true,true));
  b.drain(d,104); assert(d.confirmed()==115 && d.reg_attempt(4)==2);
  // Direction reversal retains its zero stage exactly once, also when the
  // user asks for zero while that stage is still waiting for its FC03.
  assert(d.submit("p",4,-115,105,true,true));
  b.step(d,106); assert(d.unverified_word()==0 && d.confirmed()==115);
  assert(d.submit("p",5,-80,107,true,true));
  assert(d.submit("p",6,0,108,true,true));
  assert(!d.pending_reduction_available(109));
  b.drain(d,110); assert(d.confirmed()==0 && d.reg_attempt(4)==3);
  assert(d.submit("p",7,-115,111,true,true));
  assert(d.begin()); d.sent(); b.regs[1109]=uint16_t(-115);
  assert(d.submit("p",8,-80,112,true,true));
  assert(d.unverified_word()==-115 && d.wanted()==-80 && d.confirmed()==0);
  d.written(113); assert(d.unverified_word()==-115);
  assert(d.begin()); assert(d.submit("p",9,-40,114,true,true));
  d.read(std::vector<uint16_t>{uint16_t(-115)},115);
  assert(d.confirmed()==-115 && d.wanted()==-40 && d.busy());
  b.drain(d,116);
  assert(d.confirmed()==-40 && d.reg_attempt(4)==5);
  // A full block already in flight must validate its original value.
  assert(d.submit("p",10,-40,117,true,true));
  assert(d.begin() && d.op().count==10);
  assert(d.submit("p",11,-33,118,true,true));
  assert(d.submit("p",12,0,119,true,true));
  d.read(block(-40),120);
  assert(d.busy() && d.confirmed()==-40 && d.wanted()==0);
  b.drain(d,121);
  assert(d.confirmed()==0 && d.reg_attempt(4)==6 && d.reg_attempt(0)==1);
  for (int i=1; i<=3; ++i) {
    assert(d.submit("p",12+i,0,10000*i,true,true));
    b.drain(d,10000*i);
  }
  assert(d.submit("p",16,115,30101,true,true));
  assert(d.submit("p",17,80,30102,true,true));
  b.drain(d,30103);
  assert(d.reg_attempt(1)==2 && d.confirmed()==80);
  // No progress while waiting for the first native read: shrinking does
  // not grant a longer lease or allow an expired target to execute.
  Driver stalled; Bus bus;
  assert(stalled.submit_operator_normal("x",1,83,100,true) && stalled.begin());
  assert(stalled.submit_operator_normal("x",2,40,15099,true));
  stalled.supervise(15100,true);
  stalled.read(std::vector<uint16_t>(10,0),15101);
  bus.drain(stalled,15102);
  assert(stalled.state()=="NATIVE" && bus.writes.empty());
  // A locally unsafe previously dispatched word cancels the queued delta.
  assert(d.submit("p",18,115,30105,true,true));
  b.step(d,30106);
  assert(d.submit("p",19,50,30107,true,true));
  assert(d.unverified_word()==115 && d.confirmed()==80);
  const auto writes=d.reg_attempt(4);
  d.supervise(30108,false);
  assert(!d.submit("p",20,0,30109,true,true));
  b.drain(d,30110);
  assert(d.state()=="NATIVE" && d.reg_attempt(4)==writes);
}
static void mismatch_evidence() {
  for (int reg : {1100,1101,1104,1105,1109}) {
    Driver d; Bus b;
    assert(d.submit_operator_normal("p",1,115,100,true));
    b.drain(d,101);
    assert(d.submit_operator_normal("p",2,115,105,true) && d.begin());
    assert(d.submit_operator_normal("p",3,80,106,true));
    auto values=block(115);
    const auto expected=reg==1101 ? 60 : values[reg-1100];
    const uint16_t wrong=reg==1109 ? 80 : 0;
    values[reg-1100]=wrong;
    b.regs[reg]=wrong;
    d.read(values,107);
    assert(d.stopping() && std::string(d.stop_reason())=="READBACK_MISMATCH");
    assert(d.mismatch_register()==reg && d.mismatch_expected()==expected && d.mismatch_actual()==wrong);
    b.drain(d,108);
    assert(d.state()=="NATIVE" && d.reg_attempt(4)==2 && d.reg_attempt(0)==(reg==1100 ? 1u : 2u));
    assert(d.release("p",4) && d.mismatch_register()==reg);
    assert(d.submit_operator_normal("p",5,0,109,true) && !d.mismatch_register());
  }
  Driver d; Bus b;
  assert(d.submit("p",1,-115,100,true,true));
  b.drain(d,101);
  assert(d.submit("p",2,-100,102,true,true));
  b.step(d,103);
  assert(d.submit("p",3,-80,104,true,true));
  b.regs[1109]=uint16_t(-80);
  b.drain(d,105);
  assert(d.state()=="NATIVE" && d.mismatch_register()==1109);
  assert(d.mismatch_expected()==uint16_t(-100) && d.mismatch_actual()==uint16_t(-80));
  assert(d.reg_attempt(4)==3); // no replay after unconfirmed FC03
}
static void active_lease_boundary() {
  // Incoming command beats the next supervise() callback by up to one tick.
  for (int target : {0, 40, 80, 115, -80}) {
    Driver d; Bus b;
    assert(d.submit_operator_normal("p",1,80,100,true));
    b.drain(d,101);
    const auto last_valid=100+LEASE_MS-1;
    assert(d.submit_operator_normal("p",2,80,last_valid,true));
    b.drain(d,last_valid);
    assert(d.state()=="ACTIVE" && d.lease_at()==last_valid);
    const auto deadline=last_valid+LEASE_MS;
    const auto writes=b.writes.size();
    assert(!d.submit_operator_normal("p",3,target,deadline,true));
    assert(d.stopping() && std::string(d.stop_reason())=="CONTROLLER_LEASE_EXPIRED");
    assert(d.sequence()==2 && d.wanted()==80 && d.lease_at()==last_valid);
    d.supervise(deadline+1,true);
    b.drain(d,deadline+2);
    assert(d.state()=="NATIVE" && b.writes.size()==writes+1);
    assert(b.writes.back()==std::make_pair(1100,0));
    assert(!d.submit_operator_normal("p",3,target,deadline+3,true));
    assert(d.release("p",3));
  }
}
static void foreign_after_release_read_only_recovery() {
  Driver d; Bus b;
  assert(d.submit_operator_normal("old",1,-168,100,true));
  b.drain(d,101);
  assert(d.stop("old",2)); b.drain(d,102);
  assert(d.release("old",3));
  const auto writes=b.writes.size();
  b.regs[1100]=1; // unexpected actual mode after confirmed native release
  assert(d.submit_operator_normal("new",4,0,103,true));
  b.drain(d,104);
  assert(d.state()=="UNCERTAIN" && std::string(d.stop_reason())=="FOREIGN_MODE");
  assert(d.mismatch_register()==1100 && d.mismatch_expected()==0 && d.mismatch_actual()==1);
  assert(d.foreign_native_observe_available());
  assert(!d.stop("new",5) && !d.release("new",5));
  assert(!d.observe_native("wrong",5) && !d.observe_native("new",4));
  assert(d.observe_native("new",5)); b.drain(d,105);
  assert(d.state()=="UNCERTAIN" && b.writes.size()==writes);
  assert(d.observe_native("new",6) && d.begin()); d.failed();
  assert(d.state()=="UNCERTAIN" && d.foreign_native_observe_available());
  b.regs[1100]=0;
  assert(d.observe_native("new",7)); b.drain(d,106);
  assert(d.state()=="NATIVE" && d.mode()==0 && b.writes.size()==writes);
  assert(!d.submit_operator_normal("new",8,-168,107,true)); // no replay
  assert(d.release("new",8));
  assert(d.submit_operator_normal("fresh",9,0,108,true)); b.drain(d,109);
  assert(d.state()=="ACTIVE" && d.confirmed()==0);
  // Cold-start foreign owner is not eligible.
  Driver cold; Bus other; other.regs[1100]=1;
  assert(cold.submit_operator_normal("cold",1,0,100,true)); other.drain(cold,101);
  assert(!cold.foreign_native_observe_available() && !cold.observe_native("cold",2));
  assert(other.writes.empty());
}
static void grid_zero_candidate() {
  Driver d; Bus b;
  b.regs[1104]=1; b.regs[1106]=1; b.regs[1111]=23;
  assert(!d.submit_operator_grid_zero("g",1,1,100,true));
  assert(!d.submit_operator_grid_zero("g",1,0,100,false));
  assert(d.submit_operator_grid_zero("g",1,0,100,true));
  assert(d.grid_side_owner() && d.op().count==12);
  assert(!d.submit_operator_normal("g",2,0,101,true));
  b.drain(d,102);
  assert(d.state()=="ACTIVE" && d.mode()==1 && d.control_side()==2);
  assert(b.regs[1106]==0 && b.regs[1111]==0 && b.regs[1109]==0 && b.regs[1105]==2);
  assert(b.writes.back()==std::make_pair(1100,1));
  assert(!d.submit_operator_grid_zero("foreign",2,0,200,true));
  auto writes=b.writes.size();
  for (int i=1;i<=3;++i) {
    assert(d.submit_operator_grid_zero("g",1+i,0,10000*i,true));
    b.drain(d,10000*i);
  }
  assert(b.writes.size()==writes);
  assert(d.submit_operator_grid_zero("g",5,0,31000,true));
  b.drain(d,31000);
  assert(b.writes.size()==writes+1 && b.writes.back()==std::make_pair(1101,60));
  assert(d.reg_attempt(6)==1 && d.reg_ack(6)==1);
  d.supervise(31001,false);
  b.drain(d,31002);
  assert(d.state()=="NATIVE" && b.writes.back()==std::make_pair(1100,0));
  assert(d.release("g",6) && !d.grid_side_owner());
  assert(d.submit_operator_normal("b",7,30,31003,true));
  b.drain(d,31004);
  assert(d.state()=="ACTIVE" && d.control_side()==1 && d.confirmed()==30);
  Driver grid_mismatch; Bus mismatch_bus;
  assert(grid_mismatch.submit_operator_grid_zero("g",1,0,100,true));
  mismatch_bus.drain(grid_mismatch,101);
  mismatch_bus.regs[1111]=10;
  assert(grid_mismatch.submit_operator_grid_zero("g",2,0,200,true));
  mismatch_bus.drain(grid_mismatch,201);
  assert(grid_mismatch.state()=="NATIVE" && grid_mismatch.mismatch_register()==1111);
  Driver grid_lost; Bus loss_bus;
  assert(grid_lost.submit_operator_grid_zero("g",1,0,100,true));
  loss_bus.drain(grid_lost,101);
  grid_lost.supervise(100+LEASE_MS,true);
  loss_bus.drain(grid_lost,100+LEASE_MS);
  assert(grid_lost.state()=="NATIVE" && loss_bus.regs[1100]==0);
}
int main(){
  grid_zero_candidate();
  foreign_after_release_read_only_recovery();
  active_lease_boundary();
  queued_reduction();
  pending_reductions();
  mismatch_evidence();
  Driver d; Bus b;
  assert(!d.submit("owner",1,-100,100,false,true));
  assert(!d.submit("owner",1,-100,100,true,false));
  assert(d.submit("owner",1,-100,100,true,true));
  b.drain(d,100);
  assert(d.state()=="ACTIVE" && d.mode()==1 && d.confirmed()==-100);
  assert(b.writes.back()==std::make_pair(1109,65436));
  assert(b.writes[b.writes.size()-2]==std::make_pair(1100,1));
  assert(!d.submit("other",2,10,200,true,true));
  auto n=b.writes.size();
  for(int i=2;i<=101;++i){
    assert(d.submit("owner",i,-100,100+i,true,true));b.drain(d,100+i);
  }
  assert(b.writes.size()==n);
  assert(d.reg_attempt(0)==1 && d.reg_ack(0)==1);
  assert(d.submit("owner",102,100,10500,true,true));b.drain(d,10500);
  assert(d.confirmed()==100 && b.writes.size()==n+2);
  assert(d.submit("owner",103,0,20500,true,true));b.drain(d,20500);
  assert(d.confirmed()==0 && b.writes.size()==n+3);
  assert(d.submit("owner",104,0,30100,true,true));b.drain(d,30100);
  assert(b.writes.back()==std::make_pair(1101,60));
  d.supervise(45100,true);b.drain(d,45100);
  assert(d.state()=="NATIVE" && d.mode()==0);
  assert(d.release("owner",105));
  assert(!d.submit("old",104,100,45200,true,true));
  assert(d.submit("new",106,20,45200,true,true));
  assert(d.begin());d.supervise(45201,false);
  // An in-flight earlier request cannot authorize any more positive stages.
  d.read(std::vector<uint16_t>(10,0),45202);b.drain(d,45203);
  assert(d.state()=="NATIVE");
  assert(d.release("new",107));
  assert(d.submit("ambiguous",108,100,45300,true,true));
  assert(d.begin());d.read(std::vector<uint16_t>(10,0),45301);
  assert(d.begin());d.failed();b.drain(d,45302);
  assert(d.state()=="NATIVE");
  assert(!d.submit("ambiguous",109,100,45400,true,true));
  assert(d.release("ambiguous",109));
  // Receiver after reboot cannot accept a delayed permit with old boot;
  // the YAML API checks boot and sequence. A fresh explicit stop can
  // recover a known durable EMS owner; ACK alone is not native evidence.
  Driver restarted; Bus active; active.regs[1100]=1;
  assert(restarted.stop("durable",1));active.drain(restarted,50000);
  assert(restarted.mode()==0 && restarted.state()=="NATIVE");
  Driver external; Bus foreign; foreign.regs[1100]=1;
  assert(external.submit("new",1,100,50000,true,true));foreign.drain(external,50000);
  assert(external.state()=="UNCERTAIN" && foreign.writes.empty());
  // Common functional scenario, fresh actual simulated RTU frames:
  // entry, 100 steady cycles, next quarter, two target increases,
  // reversal, discharge change, hold, watchdog refresh, stop and resume.
  Driver trace; Bus wire;
  int seq=1; uint64_t time=100;
  auto apply=[&](int w) {
    auto from=wire.writes.size();
    assert(trace.submit("trace",seq++,w,time,true,true));
    wire.drain(trace,time++);
    return wire.writes.size()-from;
  };
  auto entry=apply(-100); assert(entry==5);
  for(int n=0;n<100;n++) assert(apply(-100)==0);
  assert(apply(-100)==0); // adjacent quarter, no extra activation
  assert(apply(-200)==1); assert(apply(-150)==1);
  assert(apply(100)==2); assert(apply(200)==1);
  assert(apply(0)==1);
  time=10000; assert(apply(0)==0);
  time=20000; assert(apply(0)==0);
  time=30200; assert(apply(0)==1);
  assert(trace.last_sent_reg()==1101 && trace.last_sent_value()==60);
  auto before=wire.writes.size();
  assert(trace.stop("trace",seq++)); wire.drain(trace,time++);
  assert(wire.writes.size()-before==1 && trace.last_sent_reg()==1100);
  assert(trace.release("trace",seq++));
  auto resumed=apply(-100); assert(resumed==2);
  assert(trace.reg_attempt(0)==trace.reg_ack(0));
  std::cout<<"Remote wire trace: entry="<<entry<<" steady100=0 adjacent=0 charge_delta=2 reversal=2 discharge_delta=1 hold=1 watchdog=1 stop=1 resume="<<resumed<<" total="<<wire.writes.size()<<"\\n";
  // A supervised charge uses exactly the same normal driver/lease, once per
  // receiver boot. Full qualification remains false; no positive/zero output,
  // oversized charge, second SET, renewal or watchdog refresh is permitted.
  Driver scoped; Bus supervised;
  assert(!scoped.submit("scoped",1,33,100,false,true,true));
  assert(!scoped.submit("scoped",1,0,100,false,true,true));
  assert(!scoped.submit("scoped",1,-34,100,false,true,true));
  assert(!scoped.submit("scoped",1,-33,100,true,true,true));
  assert(scoped.submit("scoped",1,-33,100,false,true,true));
  supervised.drain(scoped,101);
  assert(scoped.state()=="ACTIVE" && scoped.confirmed()==-33);
  auto scoped_writes=supervised.writes.size();
  assert(!scoped.submit("scoped",2,-33,200,false,true,true));
  assert(!scoped.submit("scoped",2,-20,300,false,true,true));
  assert(!scoped.submit("other",2,-33,400,false,true,true));
  scoped.supervise(100+LEASE_MS,true); supervised.drain(scoped,100+LEASE_MS);
  assert(scoped.state()=="NATIVE" && scoped.mode()==0);
  assert(supervised.writes.size()==scoped_writes+1);
  assert(scoped.reg_attempt(1)==1);
  assert(scoped.release("scoped",2));
  assert(!scoped.submit("next",3,-33,100+LEASE_MS+1,false,true,true));
  Driver interrupted; Bus interruption;
  assert(interrupted.submit("scoped",1,-33,100,false,true,true));
  assert(interrupted.begin()); interrupted.supervise(110,false);
  interrupted.read(std::vector<uint16_t>(10,0),120); interruption.drain(interrupted,120);
  assert(interrupted.state()=="NATIVE" && interruption.writes.empty());
  // Normal EMS permission is carried by SET_NORMAL, not stored at boot.
  Driver operator_driver; Bus operator_bus;
  assert(!operator_driver.operator_normal_owner());
  assert(!operator_driver.submit_operator_normal("op",1,-30,100,false));
  assert(operator_driver.submit_operator_normal("op",1,-30,100,true));
  assert(operator_driver.operator_normal_owner());
  operator_bus.drain(operator_driver,101);
  assert(operator_driver.confirmed()==-30);
  assert(!operator_driver.submit_operator_normal("foreign",2,30,200,true));
  assert(operator_driver.submit_operator_normal("op",2,30,200,true));
  operator_bus.drain(operator_driver,201);
  assert(operator_driver.confirmed()==30);
  operator_driver.supervise(200+LEASE_MS,true);
  operator_bus.drain(operator_driver,200+LEASE_MS);
  assert(operator_driver.state()=="NATIVE" && operator_driver.mode()==0);
  assert(operator_driver.release("op",3));
  assert(!operator_driver.operator_normal_owner());
  Driver operator_restarted; assert(!operator_restarted.operator_normal_owner());
  // Field trace #388: staging takes longer than one lease. Fresh identical
  // admitted cycles keep local authority only while real operations progress.
  Driver slow; Bus slow_bus; int sequence=1; uint64_t at=100;
  assert(slow.submit_operator_normal("slow",sequence,-32,at,true));
  assert(!slow.pending_renewal_available(at+100));
  for (int n=0; slow.ready() && n<30; ++n) {
    at+=3000;
    slow.supervise(at,true); assert(!slow.stopping());
    slow_bus.step(slow,at);
    if (slow.pending_renewal_available(at)) {
      auto writes=slow_bus.writes.size();
      assert(!slow.submit_operator_normal("foreign",sequence+1,-32,at,true));
      assert(!slow.submit_operator_normal("slow",sequence+1,-33,at,true));
      assert(!slow.submit_operator_normal("slow",sequence+1,-32,at,false));
      assert(slow.submit_operator_normal("slow",++sequence,-32,at,true));
      assert(slow_bus.writes.size()==writes);
      assert(!slow.pending_renewal_available(at));
      assert(!slow.submit_operator_normal("slow",sequence+1,-32,at,true));
    }
  }
  assert(at>100+LEASE_MS && slow.state()=="ACTIVE" && slow.confirmed()==-32);
  assert(slow.reg_attempt(0)==1 && slow.reg_attempt(4)==2); // zero stage + target, no repeated activation
  slow.supervise(slow.lease_at()+LEASE_MS,true); slow_bus.drain(slow,at+LEASE_MS);
  assert(slow.state()=="NATIVE" && std::string(slow.stop_reason())=="CONTROLLER_LEASE_EXPIRED");
  Driver stalled; Bus stalled_bus;
  assert(stalled.submit_operator_normal("stalled",1,-32,100,true));
  stalled_bus.step(stalled,110); stalled_bus.step(stalled,120);
  assert(stalled.pending_renewal_available(121));
  assert(stalled.submit_operator_normal("stalled",2,-32,121,true));
  assert(!stalled.submit_operator_normal("stalled",3,-32,122,true));
  assert(!stalled.submit_operator_normal("stalled",3,-32,121+LEASE_MS,true));
  stalled.supervise(121+LEASE_MS,true); stalled_bus.drain(stalled,121+LEASE_MS);
  assert(stalled.state()=="NATIVE" && stalled.mode()==0);
  Driver uncertainty; assert(uncertainty.stop("durable",1));
  assert(uncertainty.begin()); uncertainty.failed();
  assert(uncertainty.state()=="UNCERTAIN" && !uncertainty.release("durable",2));
}
