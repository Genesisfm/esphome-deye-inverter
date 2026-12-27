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
  // Same source window used by future provider; observe rather than grant.
  Receiver window;
  assert(window.offer(f,100,1000)==std::string("ACCEPTED"));
  auto w=window.source_window(100,1000,f.token);
  assert(w && w->valid_until_ms==13000 && w->age_s[0]==1 && w->frame.captured==100);
  auto later=window.source_window(104,5000,f.token);
  assert(later && later->valid_until_ms==w->valid_until_ms); // status does not renew
  assert(!window.source_window(99,5000,f.token));
  assert(!window.source_window(112,13000,f.token));
  Frame newer=f; newer.token=std::string(32,'z'); // invalid token
  assert(window.offer(newer,104,5000)==std::string("CAPTURE_INVALID"));
  newer.token=std::string(32,'b');newer.captured=105;
  for(auto &s:newer.rows) s.reported=104;
  newer.rows[6].value=25; // effective source age 26s at capture
  auto before_packet=window.passive_window(104,5000,newer.token);
  assert(before_packet && !before_packet->current && before_packet->valid_until_ms==13000);
  assert(!window.source_window(104,5000,newer.token));
  assert(window.offer(newer,104,5000)==std::string("WAITING_FOR_CLOCK"));
  assert(!window.source_window(104,5000,f.token)); // old heartbeat also blocked
  assert(!window.source_window(104,5000,newer.token));
  auto passive=window.passive_window(104,5000,newer.token);
  assert(passive && !passive->current && passive->valid_until_ms==13000);
  auto old_passive=window.passive_window(104,5000,f.token);
  assert(old_passive && !old_passive->current && old_passive->valid_until_ms==13000);
  assert(!window.passive_window(112,13000,newer.token));
  assert(window.poll(105,6000)==std::string("ACCEPTED_AFTER_CLOCK_CATCHUP"));
  auto short_window=window.source_window(105,6000,newer.token);
  assert(short_window && short_window->age_s[6]==27 && short_window->valid_until_ms==9000);
  assert(!window.source_window(108,9000,newer.token));
  assert(!window.source_window(105,6000,f.token));
  std::cout<<"P2 observation source freshness and replay PASS\n";
}
