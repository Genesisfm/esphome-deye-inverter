#define EMS_REMOTE_TRANSPORT_BENCH
#include "ems_remote_transport_bench.h"
#include <cassert>
#include <iostream>
using namespace ems_remote_fixture;
using namespace esphome::modbus;
struct Source:LocalSource {
  LocalView view;
  Source(){
    view.context.scope={9,1,41,{1,2,3,4,5}};
    view.context.authorized=view.context.checks_ok=view.context.local_ok=view.context.owner_clear=true;
    view.context.native_baseline=view.context.transport_drained=true;
    view.context.mode=Mode::Native;
    view.context.policy_until=200;view.context.observations_until=180;
    view.limits={900,20,90};view.safe_until=180;view.bounded_completion_ms=20;
    view.timing_proven=view.correlation_proven=true;
  }
  LocalView sample() override {view.now=fake_us/1000;return view;}
};
const Intent intent{1000,800,300,15,20,85};
struct Rig {
  ModbusClientHub hub;
  Source source;
  BenchRemoteDevice remote{&hub,source,42,true};
  ModbusClientDevice legacy{&hub,1};
  Rig(){fake_us=100000;blocked=arrive_during_delay=false;}
  Envelope enqueue() {
    assert(remote.confirm_native(true));
    auto t=remote.issue();assert(t.valid());
    Envelope e{{t,1},intent};
    assert(remote.submit(e));assert(!remote.submit(e));
    return e;
  }
  void native_queue(){const uint8_t p[]={3,0,1,0,1};assert(legacy.queue_pdu(p));}
};
int main(){
  { Rig r; BenchRemoteDevice disabled(&r.hub,r.source,99);
    assert(!disabled.confirm_native(true)); assert(!disabled.issue().valid()); }
  { Rig r;r.enqueue();r.native_queue();r.remote.revoke();
    r.hub.send_next_frame_();assert((r.hub.wire==std::vector<uint8_t>{1})); }
  { Rig r;r.enqueue();r.native_queue();r.hub.delay_until=165000;
    r.hub.send_next_frame_();assert(r.hub.wire.empty()); // now + 20 exceeds 180
    assert(r.hub.sweep_needed_);r.hub.sweep();
    r.hub.send_next_frame_();assert((r.hub.wire==std::vector<uint8_t>{1})); }
  { Rig r;r.enqueue();r.hub.delay_until=103000;arrive_during_delay=true;
    r.hub.send_next_frame_();assert(r.hub.wire.empty());
    assert(r.remote.state()==State::Queued); // genuine deferral, not permission
    blocked=arrive_during_delay=false;fake_us=181000;
    r.hub.send_next_frame_();assert(r.hub.wire.empty());assert(r.remote.state()==State::FaultLocked); }
  { Rig r;r.enqueue();r.source.view.context.scope.revisions[2]++;
    r.hub.send_next_frame_();assert(r.hub.wire.empty()); }
  { Rig r;r.enqueue();r.source.view.limits.total_charge_a=19;
    r.hub.send_next_frame_();assert(r.hub.wire.empty()); }
  { Rig r;r.enqueue();r.source.view.bounded_completion_ms=1;
    r.hub.send_next_frame_();assert(r.hub.wire.empty()); } // physical duration minimum 
  { Rig r;auto e=r.enqueue();r.hub.send_next_frame_();
    assert((r.hub.wire==std::vector<uint8_t>{126}));assert(r.remote.state()==State::Sent);
    assert(!r.hub.respond());assert(r.remote.state()==State::Acked);
    r.source.view.context.mode=Mode::Remote;
    assert(!r.remote.observe(e.request.ticket,2,Event::RawMatch));
    assert(r.remote.observe(e.request.ticket,1,Event::RawMatch));
    assert(r.remote.observe(e.request.ticket,1,Event::EffectMatch));
    assert(r.remote.state()==State::Active); }
  { Rig r;r.enqueue();r.hub.send_next_frame_();assert(!r.hub.respond(true));
    assert(r.remote.state()==State::FaultLocked);assert(!r.remote.issue().valid());
    r.source.view.correlation_proven=false;assert(!r.remote.confirm_native(true));
    r.hub.send_next_frame_();assert(r.hub.wire.size()==1); }
  { Rig r;r.enqueue();r.hub.send_next_frame_();r.remote.revoke();
    r.source.view.context.transport_drained=false;
    assert(!r.remote.confirm_native(true));assert(!r.hub.respond());
    assert(r.remote.state()==State::FaultLocked);assert(r.hub.wire.size()==1); }
  { Rig r;r.enqueue();r.hub.send_next_frame_();r.hub.respond(false,true);
    assert(r.remote.state()==State::FaultLocked); }
  std::cout << "M1 pinned send-path logic: 11 dummy scenarios passed\n";
}
