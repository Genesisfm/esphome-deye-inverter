#include "p2_observation.h"
#include <cassert>
#include <iostream>
using namespace ems_p2;
int main() {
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
  pre.stop();assert(!pre.ready(1100,words));assert(!pre.begin(1200,110));
  NativePreflight incomplete;assert(incomplete.begin(1000,100));
  incomplete.receive(0,0);incomplete.receive(1,2);
  assert(!incomplete.ready(1100,words));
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
  assert(!window.complete(104,5000,f.token)); // status cannot say current while pending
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
  // Real entry selector, distinct 5 s heartbeat/packet publications.
  // The original absolute source age survives both delivery orders.
  Frame a=f;a.token=std::string(32,'a');a.captured=300;
  for(size_t i=0;i<roles.size();++i) a.rows[i]={0,300,true};
  for(size_t base:{size_t(0),size_t(12)}) {
    a.rows[base].value=-8;
    a.rows[base+1].value=a.rows[base+2].value=16;
    a.rows[base+4].value=a.rows[base+5].value=3.3;
    for(size_t j:{size_t(7),size_t(9),size_t(10),size_t(11)}) a.rows[base+j].value=1;
  }
  assert(pack_values_ok(a,true) && baseline_values(a));
  Receiver entry;
  assert(entry.offer(a,300,1000)==std::string("ACCEPTED"));
  auto initial=entry.entry_window(300,1000,a.token,true);
  assert(initial && initial->current && initial->valid_until_ms==13000);
  Frame b=a;b.captured=305;b.token=std::string(32,'b');
  auto gap=entry.entry_window(305,6000,b.token,true);
  assert(gap && !gap->current && gap->valid_until_ms==initial->valid_until_ms);
  assert(!entry.source_window(305,6000,b.token)); // no queue or send
  assert(entry.offer(b,305,6105)==std::string("ACCEPTED"));
  auto current=entry.entry_window(305,6105,b.token,true);
  assert(current && current->current && current->frame.token==b.token);
  Frame c=b;c.captured=310;c.token=std::string(32,'c');
  for(auto &row:c.rows) row.reported=310;
  assert(entry.offer(c,310,11000)==std::string("ACCEPTED"));
  auto reverse=entry.entry_window(310,11000,b.token,true);
  assert(reverse && !reverse->current && reverse->frame.token==c.token);
  assert(!entry.source_window(310,11000,b.token));
  assert(entry.entry_window(310,11105,c.token,true)->current);
  Frame d=c;d.captured=315;d.token=std::string(32,'d');
  assert(entry.offer(d,314,15000)==std::string("WAITING_FOR_CLOCK"));
  auto clock=entry.entry_window(314,15000,d.token,true);
  assert(clock && !clock->current && clock->valid_until_ms==23000);
  assert(!entry.entry_window(313,15105,d.token,true)); // clock regression
  assert(!entry.entry_window(314,15105,std::string(32,'e'),true)); // unrelated token
  assert(entry.poll(315,16000)==std::string("ACCEPTED_AFTER_CLOCK_CATCHUP"));
  assert(entry.entry_window(315,16000,d.token,true)->current);
  assert(!entry.entry_window(315,16000,"invalid",true));
  Receiver hard;assert(hard.accept(a,300,1000));
  b.rows[3].value=1; // reported pack alarm: not a transient gap
  assert(hard.offer(b,304,5000)==std::string("WAITING_FOR_CLOCK"));
  assert(!hard.entry_window(304,5000,b.token,true));
  Receiver p1;assert(p1.accept(a,300,1000));
  b.rows[3].value=0;b.rows[24].value=26;
  assert(p1.offer(b,304,5000)==std::string("WAITING_FOR_CLOCK"));
  assert(!p1.entry_window(304,5000,b.token,true));
  Receiver invalid_row;assert(invalid_row.accept(a,300,1000));
  b.rows[24].value=0;b.rows[2].valid=false;
  assert(invalid_row.offer(b,304,5000)==std::string("WAITING_FOR_CLOCK"));
  assert(!invalid_row.entry_window(304,5000,b.token,true));
  Receiver expired_gap;assert(expired_gap.accept(a,300,1000));
  assert(!expired_gap.entry_window(312,13000,b.token,true));
  Receiver rejected;assert(rejected.accept(a,300,1000));
  b.captured=340;b.rows[2].valid=true;
  assert(rejected.offer(b,305,6000)==std::string("CLOCK_BEHIND_CAPTURE"));
  assert(!rejected.entry_window(305,6000,b.token,true));
  entry.invalidate();
  assert(!entry.entry_window(315,16000,d.token,true));
  std::cout<<"P2 observation source freshness, replay and bounded handover PASS\n";
}
