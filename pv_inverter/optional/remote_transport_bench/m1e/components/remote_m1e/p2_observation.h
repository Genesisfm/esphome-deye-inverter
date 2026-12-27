// P2 observation-only receiver. Never an admission/safety authority.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <algorithm>
#include <optional>
#include <limits>
namespace ems_p2 {
// A single explicit read-only preflight per boot. Each callback must belong
// to this batch, and the passive monitor must have a new matching FC03 word.
struct NativePreflight {
  static constexpr uint64_t timeout_ms=10000;
  bool begun{},active{};
  uint64_t started{},request_floor{};
  uint8_t mask{};
  std::array<uint16_t,3> values{};
  bool begin(uint64_t now,uint64_t counter) {
    if(begun) return false;
    begun=active=true;started=now;request_floor=counter;return true;
  }
  void receive(size_t i,uint16_t raw) {
    if(!active || i>=values.size()) return;
    values[i]=raw;mask|=uint8_t(1u<<i);
  }
  bool ready(uint64_t now,const std::array<uint64_t,24> &words) const {
    if(!active || now<started || now-started>=timeout_ms || mask!=7) return false;
    constexpr size_t offsets[]={0,9,18};
    for(size_t i=0;i<3;++i) {
      const size_t j=offsets[i];const uint64_t stamp=words[j+1];
      if(!stamp || stamp-1<started || stamp-1>now ||
         words[j+2]<=request_floor || words[j]!=values[i]) return false;
    }
    return true;
  }
  void stop(){active=false;}
};
struct Role { const char *name; const char *unit; double min,max; int kind; };
inline constexpr std::array<Role,27> roles{{
  {"pack1_current","A",-400,400.0,0},
  {"pack1_temp_1","°C",-40,80.0,0},
  {"pack1_temp_2","°C",-40,80.0,0},
  {"pack1_alarm","",0,4294967295.0,3},
  {"pack1_cell_min","V",1,5.0,0},
  {"pack1_cell_max","V",1,5.0,0},
  {"pack1_celblok_age","s",0,30.0,1},
  {"pack1_celblok_online","",0,1.0,2},
  {"pack1_runtimeblok_age","s",0,30.0,1},
  {"pack1_runtimeblok_online","",0,1.0,2},
  {"pack1_charge_mos","",0,1.0,2},
  {"pack1_discharge_mos","",0,1.0,2},
  {"pack2_current","A",-400,400.0,0},
  {"pack2_temp_1","°C",-40,80.0,0},
  {"pack2_temp_2","°C",-40,80.0,0},
  {"pack2_alarm","",0,4294967295.0,3},
  {"pack2_cell_min","V",1,5.0,0},
  {"pack2_cell_max","V",1,5.0,0},
  {"pack2_celblok_age","s",0,30.0,1},
  {"pack2_celblok_online","",0,1.0,2},
  {"pack2_runtimeblok_age","s",0,30.0,1},
  {"pack2_runtimeblok_online","",0,1.0,2},
  {"pack2_charge_mos","",0,1.0,2},
  {"pack2_discharge_mos","",0,1.0,2},
  {"p1_l1","A",0,1000.0,0},
  {"p1_l2","A",0,1000.0,0},
  {"p1_l3","A",0,1000.0,0},
}};
struct Sample {double value{}; int64_t reported{}; bool valid{};};
struct Frame {std::string token; int64_t captured{}; std::array<Sample,roles.size()> rows{};};
// Typed source evidence, not a physical lease or a safety-policy decision.
// Keep original capture/report identity together with ages and upper bound.
struct SourceWindow {
  Frame frame;
  std::array<double,roles.size()> age_s{};
  uint64_t valid_until_ms{};
  bool current{true};
};
inline bool token_valid(const std::string &s) {
  if(s.size()!=32) return false;
  for(char c:s) if(!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
  return true;
}
inline bool sample_valid(const Role &role, const Sample &s,int64_t capture) {
  return s.valid && s.reported>0 && s.reported<=capture && std::isfinite(s.value) &&
         s.value>=role.min && s.value<=role.max &&
         (role.kind!=2 || s.value==0 || s.value==1) &&
         (role.kind!=3 || std::floor(s.value)==s.value);
}
// Commissioning admission only: bounded discharge, not battery safety limits.
// Sign follows the observed JK source (negative = discharge). A small
// near-zero tolerance is unchanged; genuine charging is not admitted.
inline bool baseline_current(double a) { return std::isfinite(a) && a>=-15 && a<=0.5; }
inline bool baseline_values(const Frame &f) {
  return baseline_current(f.rows[0].value) && baseline_current(f.rows[12].value) &&
         f.rows[24].value<=10 && f.rows[25].value<=10 && f.rows[26].value<=10;
}
inline bool baseline_in_bounds(const SourceWindow &w) {
  return w.current && baseline_values(w.frame);
}
// Identical hard pack/P1 checks for current observations and for detecting
// disqualifying values in a not-yet-current packet. The latter never admits.
inline bool pack_values_ok(const Frame &f,bool admission) {
  for(size_t base:{size_t(0),size_t(12)}) {
    const auto &r=f.rows;
    if(r[base+3].value!=0 || r[base+4].value<=2.5 || r[base+5].value>=3.6 ||
       r[base+4].value>r[base+5].value ||
       std::min(r[base+1].value,r[base+2].value)<2 ||
       std::max(r[base+1].value,r[base+2].value)>=53 ||
       r[base+7].value!=1 || r[base+9].value!=1 ||
       r[base+10].value!=1 || r[base+11].value!=1) return false;
  }
  for(size_t i=24;i<27;++i)
    if(f.rows[i].value>(admission?22:25)) return false;
  return true;
}
class StableBaseline {
 public:
  void observe(const Frame &f) {
    for(size_t j=0;j<2;++j) {
      const auto i=j*12;
      const auto &v=f.rows[i];
      auto &h=history_[j];
      if (!sample_valid(roles[i],v,f.captured) || !baseline_current(v.value)) {
        h={};continue;
      }
      if (!h.latest.valid || v.reported<h.latest.reported ||
          (v.reported==h.latest.reported && v.value!=h.latest.value)) {
        h={};h.latest=v;
      } else if(v.reported>h.latest.reported) {
        h.previous=h.latest;h.latest=v;
      }
    }
  }
  bool ready(const SourceWindow &w) const {
    if (!baseline_in_bounds(w)) return false;
    for(size_t j=0;j<2;++j) {
      const auto i=j*12;
      const auto &h=history_[j];
      const auto &v=w.frame.rows[i];
      // Distinct independently reported samples, not repeated HA snapshots.
      // Two reports within the existing 30 s age ceiling and <=2 A variation
      // per pack; this is a test repeatability criterion, not a safety cap.
      if (!h.latest.valid || !h.previous.valid || v.reported!=h.latest.reported ||
          v.value!=h.latest.value || h.previous.reported>=h.latest.reported ||
          w.age_s[i]<0 || w.age_s[i]+double(h.latest.reported-h.previous.reported)>=30 ||
          std::abs(h.latest.value-h.previous.value)>2) return false;
    }
    return true;
  }
 private:
  struct History {Sample previous{},latest{};};
  std::array<History,2> history_{};
};
class Receiver {
 public:
  // Receiver time is monotonic. UTC is used for source age, not lease authority.
  // Never make an old reported sample younger on a repeated HA message.
  bool accept(const Frame &f,int64_t wall,uint64_t mono,uint64_t waited_ms=0) {
    if (!token_valid(f.token) || f.captured<=0 || wall<f.captured ||
        f.captured<=highest_capture_ || f.token==last_token_) return false;
    // A buffered packet cannot become younger while waiting on the UTC clock.
    const double initial=std::max(double(wall-f.captured),double(waited_ms)/1000.0);
    if(initial>=12) return false;
    initial_age_=initial;
    highest_capture_=f.captured; last_token_=f.token;
    frame_=f; received_=mono; wall_at_receive_=wall; present_=true;
    baseline_.observe(f);
    return true;
  }
  const char *offer(const Frame &f,int64_t wall,uint64_t mono) {
    if(!token_valid(f.token) || f.captured<=0 || wall<=0) return "CAPTURE_INVALID";
    if(f.captured<=highest_offered_ || f.captured<=highest_capture_ ||
       f.token==last_offered_token_ || f.token==last_token_) return "REPLAY";
    highest_offered_=f.captured;last_offered_token_=f.token;
    pending_.reset();
    if(f.captured>wall) {
      // Only wait inside the existing observation lifetime. No future-dated
      // packet can be used as evidence; no clock-offset allowance or lease.
      if(f.captured-wall>=12) return "CLOCK_BEHIND_CAPTURE";
      pending_=f;pending_wall_=wall;pending_mono_=mono;
      return "WAITING_FOR_CLOCK";
    }
    if(wall-f.captured>=12) return "CAPTURE_OLD";
    return accept(f,wall,mono)?"ACCEPTED":"REPLAY";
  }
  bool pending() const {return pending_.has_value();}
  // Called on the normal receiver loop, not on status requests or data polls.
  const char *poll(int64_t wall,uint64_t mono) {
    if(!pending_) return nullptr;
    if(wall<pending_wall_ || mono<pending_mono_) {
      pending_.reset();return "CLOCK_REGRESSION";
    }
    pending_wall_=wall;
    const auto waited=mono-pending_mono_;
    if(waited>=12000) {pending_.reset();return "PENDING_EXPIRED";}
    if(wall<pending_->captured) return nullptr;
    const bool ok=accept(*pending_,wall,mono,waited);
    pending_.reset();
    return ok?"ACCEPTED_AFTER_CLOCK_CATCHUP":"CAPTURE_OLD";
  }
  void invalidate() {present_=false;pending_.reset();baseline_={};}
  bool stable_baseline(const SourceWindow &w) const {return baseline_.ready(w);}
  bool present() const {return present_;}
  const Frame &frame() const {return frame_;}
  // Conservatively account for elapsed receiver time even on a wall-clock setback.
  double age(size_t i,int64_t wall,uint64_t mono) const {
    if(!present_ || mono<received_ || wall<wall_at_receive_ ||
       !sample_valid(roles[i],frame_.rows[i],frame_.captured)) return -1;
    const auto &s=frame_.rows[i];
    double elapsed=std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0);
    return double(frame_.captured-s.reported)+initial_age_+elapsed+(roles[i].kind==1?s.value:0);
  }
  bool snapshot_current(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return present_ && heartbeat==frame_.token && wall>=wall_at_receive_ &&
           mono>=received_ && double(initial_age_)+
           std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0)<12;
  }
  // A new commissioning admission may not use the previous frame while a
  // newer heartbeat packet is pending. No wall-clock allowance or new TTL.
  // valid_until_ms is a ceiling on source freshness ONLY, not a Deye expiry,
  // completion bound, owner authorization or permission to write.
  std::optional<SourceWindow> source_window(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return window(wall,mono,heartbeat,false);
  }
  // Entry handover is NOT current evidence and must never authorize a new
  // frame. Keep the prior complete window solely to pause the same accepted
  // sequence or account for an already transmitted, correlated response.
  // A rejected/expired packet, clock regression or invalid new source is not
  // a handover. No added age allowance, no deadline or token renewal.
  std::optional<SourceWindow> entry_window(int64_t wall,uint64_t mono,
                                           const std::string &heartbeat,
                                           bool require_baseline) const {
    if(auto w=source_window(wall,mono,heartbeat)) return w;
    if(!token_valid(heartbeat) || (highest_offered_>frame_.captured && !pending_))
      return std::nullopt;
    if(pending_) {
      if(wall<pending_wall_ || mono<pending_mono_ || mono-pending_mono_>=12000 ||
         (heartbeat!=frame_.token && heartbeat!=pending_->token))
        return std::nullopt;
      for(size_t i=0;i<roles.size();++i) {
        const auto &s=pending_->rows[i]; const auto &role=roles[i];
        if(!sample_valid(role,s,pending_->captured) ||
           (role.kind!=2 && double(pending_->captured-s.reported)+(role.kind==1?s.value:0)>=30))
          return std::nullopt;
      }
      if(!pack_values_ok(*pending_,true) || (require_baseline && !baseline_values(*pending_)))
        return std::nullopt;
    }
    return window(wall,mono,heartbeat,true);
  }
  // Only for the passive phase: retain the original absolute source age while
  // the newest token catches up. Not a current effect or write observation.
  std::optional<SourceWindow> passive_window(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return window(wall,mono,heartbeat,true);
  }
 private:
  std::optional<SourceWindow> window(int64_t wall,uint64_t mono,const std::string &heartbeat,bool passive) const {
    const bool current=!pending() && highest_offered_<=frame_.captured && snapshot_current(wall,mono,heartbeat);
    // HA publishes heartbeat and packet separately. Even before a new
    // packet arrives, a previous accepted frame can remain a bounded
    // passive observation only. Neither its age nor its absolute ceiling
    // changes; it cannot authorize writes or count as a fresh effect.
    if (!current && !(passive && token_valid(heartbeat) &&
         snapshot_current(wall,mono,frame_.token))) return std::nullopt;
    const auto elapsed=std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0);
    double remaining=12-initial_age_-elapsed;
    SourceWindow out{};
    for(size_t i=0;i<roles.size();++i) {
      const auto a=age(i,wall,mono);
      if(a<0 || (roles[i].kind!=2 && a>=30)) return std::nullopt;
      out.age_s[i]=a;
      if(roles[i].kind!=2) remaining=std::min(remaining,30-a);
    }
    const auto ms=std::floor(remaining*1000);
    if(!(ms>=1) || ms>12000) return std::nullopt;
    const auto duration=uint64_t(ms);
    if(mono>std::numeric_limits<uint64_t>::max()-duration) return std::nullopt;
    out.valid_until_ms=mono+duration;
    out.frame=frame_;
    out.current=current;
    return out;
  }
 public:
  bool complete(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    if(!snapshot_current(wall,mono,heartbeat)) return false;
    for(size_t i=0;i<roles.size();++i) {
      const auto a=age(i,wall,mono);
      // Binary states follow the independent frame age; they need not change
      // value every report. Numeric source age follows existing #264/P1 policy.
      if(a<0 || (roles[i].kind!=2 && a>=30)) return false;
    }
    return true;
  }
 private:
  StableBaseline baseline_{};
  Frame frame_{};
  std::string last_token_;
  int64_t highest_capture_{},wall_at_receive_{};
  double initial_age_{};
  std::optional<Frame> pending_;
  int64_t highest_offered_{},pending_wall_{};
  uint64_t pending_mono_{};
  std::string last_offered_token_;
  uint64_t received_{};
  bool present_{};
};
} // namespace ems_p2
