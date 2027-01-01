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
int main(){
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
  assert(d.submit("owner",102,100,1000,true,true));b.drain(d,1000);
  assert(d.confirmed()==100 && b.writes.size()==n+2);
  assert(d.submit("owner",103,0,2000,true,true));b.drain(d,2000);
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
      assert(!slow.submit_operator_normal("slow",sequence+1,-31,at,true));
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
