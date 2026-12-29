// P3 supplemental physical observations. No commands or caller-provided grants.
// A second HA packet uses the exact P2 heartbeat token, so current, voltage,
// SOC and phase import belong to the same observation cycle.
#pragma once
#include "p2_observation.h"
#include <string_view>
namespace ems_p3 {
inline constexpr std::array<ems_p2::Role,7> roles{{
  {"pack1_soc","%",0,100,0},{"pack1_voltage","V",16,70,0},
  {"pack2_soc","%",0,100,0},{"pack2_voltage","V",16,70,0},
  {"p1_l1_import","W",0,25000,0},{"p1_l2_import","W",0,25000,0},
  {"p1_l3_import","W",0,25000,0},
}};
// Allow one read-only preflight while a previously received P3 sample is
// waiting for its matching P2 frame or has insufficient wire time left.
// Never use this predicate to grant ARM, writes, or effect evidence.
inline bool preflight_waitable(std::string_view reason,bool received) {
  return received && (reason=="P3_WAIT_FOR_MATCHING_JK_P1" ||
                      reason=="P3_NEXT_SAMPLE_REQUIRED" || reason=="P2_SOURCE_NOT_CURRENT");
}
struct Frame {
  std::string token;
  int64_t captured{};
  std::array<ems_p2::Sample,roles.size()> rows{};
};
struct Observation {
  double pack1_soc{},pack2_soc{},pack1_voltage{},pack2_voltage{};
  double pack1_current{},pack2_current{},discharge_w{},minimum_import_w{};
  std::array<double,3> phase_import_w{};
  uint64_t valid_until_ms{},sample_at_ms{},phase_at_ms{};
};
// Both 16S packs must remain within the qualified cell range (>2.5 V).
// Do not infer net direction or watts from an RMS current.
inline const char *limits(const Observation &o) {
  if(!(o.pack1_soc>30 && o.pack2_soc>30)) return "P3_PACK_RESERVE";
  if(!(o.pack1_voltage>=40 && o.pack2_voltage>=40)) return "P3_PACK_VOLTAGE";
  if(!std::isfinite(o.discharge_w)) return "P3_POWER_INVALID";
  return nullptr;
}
inline double sink(const Observation &o) {
  // At observed zero, use the smallest real import on any phase as
  // a ceiling for the entire DC request, without assuming phase balance,
  // credit for conversion losses, or credit for power already exported.
  // Never spend the measured residual twice. A source change can still
  // change net flow during a trial, so this is not an export guarantee.
  const double budget=o.minimum_import_w-std::abs(o.discharge_w);
  // A setpoint below the existing +/-1 A per-pack zero band would not
  // produce distinguishable evidence. Quantise before checking this.
  return std::floor(budget/15)*15>o.pack1_voltage+o.pack2_voltage?budget:0;
}
inline bool measured_effect(const Observation &o,unsigned applied) {
  return applied && applied<=500 && o.discharge_w>o.pack1_voltage+o.pack2_voltage &&
    o.discharge_w<=500 && std::abs(o.discharge_w-applied)<=o.pack1_voltage+o.pack2_voltage &&
    o.pack1_current<=1 && o.pack2_current<=1 && o.minimum_import_w>0;
}
class Receiver {
 public:
  bool offer(const Frame &f,int64_t wall,uint64_t mono) {
    if(!ems_p2::token_valid(f.token) || f.captured<=0 || wall<=0 ||
       f.captured<=highest_ || f.token==last_token_ ||
       f.captured-wall>=12 || wall-f.captured>=12) return false;
    highest_=f.captured;last_token_=f.token;
    for(size_t i=0;i<roles.size();++i)
      if(!ems_p2::sample_valid(roles[i],f.rows[i],f.captured)) {invalidate();return false;}
    previous_=current_;
    current_=Received{f,wall,mono};
    return true;
  }
  void invalidate() {current_.reset();previous_.reset();}
  bool present() const {return current_.has_value();}
  bool waiting_for_pair(const ems_p2::SourceWindow &w) const {
    // Only the order P2 first, P3 still in transit. A malformed, future
    // or mismatched newer P3 frame is never treated as a handover.
    return current_ && w.frame.captured>current_->frame.captured &&
           w.frame.token!=current_->frame.token;
  }
  std::optional<Observation> observe(const ems_p2::SourceWindow &w,int64_t wall,uint64_t mono) const {
    const auto pick=[&](const std::optional<Received> &s) {
      return s && s->frame.token==w.frame.token &&
             std::abs(s->frame.captured-w.frame.captured)<=2;
    };
    const auto *received=pick(current_)?&*current_:pick(previous_)?&*previous_:nullptr;
    if(!received || !w.current || mono>=w.valid_until_ms ||
       mono<received->mono || wall<received->wall || wall<received->frame.captured) return {};
    const auto &f=received->frame;
    const auto elapsed=std::max(double(mono-received->mono)/1000.0,double(wall-received->wall));
    const auto capture_age=std::max(double(wall-f.captured),elapsed+std::max(0.0,double(received->wall-f.captured)));
    double remaining=12-capture_age;
    if(!(remaining>0)) return {};
    std::array<double,roles.size()> ages{};
    for(size_t i=0;i<roles.size();++i) {
      ages[i]=double(f.captured-f.rows[i].reported)+capture_age;
      const auto limit=(i==0 || i==2)?30.:12.;
      if(ages[i]<0 || ages[i]>=limit) return {};
      remaining=std::min(remaining,limit-ages[i]);
    }
    const auto &p=w.frame.rows;
    if(!ems_p2::pack_values_ok(w.frame,false)) return {};
    if(std::abs(f.rows[1].reported-p[0].reported)>2 ||
       std::abs(f.rows[3].reported-p[12].reported)>2 ||
       std::abs(p[0].reported-p[12].reported)>2 ||
       w.age_s[0]<0 || w.age_s[12]<0 || w.age_s[0]>=12 || w.age_s[12]>=12) return {};
    remaining=std::min({remaining,12-w.age_s[0],12-w.age_s[12]});
    for(size_t i=0;i<3;++i) {
      if(std::abs(f.rows[4+i].reported-p[24+i].reported)>2 || w.age_s[24+i]<0 ||
         w.age_s[24+i]>=12) return {};
      remaining=std::min(remaining,12-w.age_s[24+i]);
    }
    const auto voltage_ok=[&](size_t base,double v) {
      return v>=16*p[base+4].value-1 && v<=16*p[base+5].value+1;
    };
    if(!voltage_ok(0,f.rows[1].value) || !voltage_ok(12,f.rows[3].value)) return {};
    if(!(remaining>=.001)) return {};
    Observation o{};
    o.pack1_soc=f.rows[0].value;o.pack2_soc=f.rows[2].value;
    o.pack1_voltage=f.rows[1].value;o.pack2_voltage=f.rows[3].value;
    o.pack1_current=p[0].value;o.pack2_current=p[12].value;
    // Confirmed JK sign: negative current means battery discharge.
    o.discharge_w=-(o.pack1_voltage*o.pack1_current+o.pack2_voltage*o.pack2_current);
    for(size_t i=0;i<3;++i)o.phase_import_w[i]=f.rows[4+i].value;
    o.minimum_import_w=*std::min_element(o.phase_import_w.begin(),o.phase_import_w.end());
    o.valid_until_ms=std::min(w.valid_until_ms,mono+uint64_t(std::floor(remaining*1000)));
    const auto sample_age=uint64_t(std::ceil(std::max({ages[1],ages[3],w.age_s[0],w.age_s[12]})*1000))+1000;
    o.sample_at_ms=mono>sample_age?mono-sample_age:0;
    const auto phase_age=uint64_t(std::ceil(std::max({ages[4],ages[5],ages[6],
      w.age_s[24],w.age_s[25],w.age_s[26]})*1000))+1000;
    o.phase_at_ms=mono>phase_age?mono-phase_age:0;
    return o;
  }
 private:
  struct Received{Frame frame;int64_t wall;uint64_t mono;};
  std::optional<Received> current_,previous_;
  int64_t highest_{};
  std::string last_token_;
};
} // namespace ems_p3
