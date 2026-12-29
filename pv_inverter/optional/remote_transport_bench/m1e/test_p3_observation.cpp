#include "p3_observation.h"
#include <cassert>
#include <cmath>
using namespace ems_p3;
int main() {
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
  const double values[]={45,52.4,44,52.4,700,600,550};
  for(size_t i=0;i<roles.size();++i)f.rows[i]={values[i],99,true};
  Receiver receiver;
  assert(receiver.offer(f,100,10000));
  auto o=receiver.observe(w,100,10000);
  assert(o && std::abs(o->discharge_w-471.6)<.01 && o->minimum_import_w==550);
  assert(o->sample_at_ms==8000 && o->valid_until_ms==21000);
  assert(!limits(*o) && measured_effect(*o,495));
  auto z=*o;z.discharge_w=32;
  assert(!measured_effect(z,495) && sink(z)==518);
  z.minimum_import_w=120;assert(sink(z)==0);
  z.pack1_soc=30;assert(limits(z));
  z=*o;z.discharge_w=-495;assert(!measured_effect(z,495));
  z=*o;z.discharge_w=501;assert(!measured_effect(z,495));
  z=*o;z.minimum_import_w=0;assert(!measured_effect(z,495));
  assert(o->phase_at_ms==8000);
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
}
