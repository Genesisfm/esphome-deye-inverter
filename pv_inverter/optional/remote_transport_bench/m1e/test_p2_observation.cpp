#include "p2_observation.h"
#include <cassert>
#include <iostream>
using namespace ems_p2;
int main() {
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
  assert(!r.complete(104,5000,std::string(32,'b')));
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
  std::cout<<"P2 observation source freshness and replay PASS\n";
}
