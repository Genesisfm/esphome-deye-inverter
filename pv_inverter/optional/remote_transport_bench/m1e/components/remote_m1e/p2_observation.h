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
  bool begun{},active{},consumed{};
  uint64_t started{},request_floor{};
  uint8_t mask{};
  std::array<uint16_t,3> values{};
  uint64_t budget_ms{timeout_ms};
  bool begin(uint64_t now,uint64_t counter,uint64_t budget=timeout_ms) {
    if(begun || (budget!=timeout_ms && budget!=20000)) return false;
    begun=active=true;started=now;request_floor=counter;budget_ms=budget;return true;
  }
  void receive(size_t i,uint16_t raw) {
    if(!active || i>=values.size()) return;
    values[i]=raw;mask|=uint8_t(1u<<i);
  }
  bool ready(uint64_t now,const std::array<uint64_t,24> &words) const {
    if(!active || now<started || now-started>=budget_ms || mask!=7) return false;
    constexpr size_t offsets[]={0,9,18};
    for(size_t i=0;i<3;++i) {
      const size_t j=offsets[i];const uint64_t stamp=words[j+1];
      if(!stamp || stamp-1<started || stamp-1>now ||
         words[j+2]<=request_floor || words[j]!=values[i]) return false;
    }
    return true;
  }
  // Exactly one successfully qualified finish; failed qualification only
  // waits inside the original read-only batch. No new reads or time budget.
  bool consume(uint64_t now,const std::array<uint64_t,24> &words,bool qualified) {
    if(!qualified || !ready(now,words)) return false;
    consumed=true;stop();return true;
  }
  // Reset only a completed, failed read-only batch after all three
  // callbacks. The caller must independently rule out any arm/ticket/write.
  bool reset_completed(bool permitted) {
    if(!permitted || !begun || active || consumed || mask!=7) return false;
    *this={};return true;
  }
  void stop(){active=false;}
};
// Same native input checks for read-only readiness, arm and all phases.
// Return a specific reason without any side effect or new Modbus request.
struct NativeInputs {
  int64_t wall{};
  std::string heartbeat;
  int64_t heartbeat_age{-1},ccl_age{-1},dcl_age{-1},age108{-1},age109{-1},age128{-1},age552{-1};
  double ccl{},dcl{},cap108{},cap109{},cap128{};
  std::array<double,3> output_a{},output_v{},output_w{};
  std::array<uint64_t,9> output_stamp{}; // local publish time + 1
  uint16_t relay{};
  std::array<uint64_t,24> remote{};
  std::array<uint64_t,24> bus{};
};
inline const char *native_gate_reason(const NativeInputs &n) {
  const auto fresh=[](int64_t a,int64_t max){return a>=0 && a<max;};
  const auto positive=[](double v){return std::isfinite(v) && v>0;};
  if(!fresh(n.heartbeat_age,15000)) return "HEARTBEAT_STALE";
  if(!fresh(n.ccl_age,30000)) return "CCL_STALE";
  if(!fresh(n.dcl_age,30000)) return "DCL_STALE";
  if(!fresh(n.age108,30000)) return "CAP108_STALE";
  if(!fresh(n.age109,30000)) return "CAP109_STALE";
  if(!fresh(n.age128,30000)) return "CAP128_STALE";
  if(!fresh(n.age552,30000)) return "RELAY_STALE";
  if(!(n.relay&4)) return "RELAY_NOT_READY";
  if(!positive(n.ccl)) return "CCL_NOT_POSITIVE";
  if(!positive(n.dcl)) return "DCL_NOT_POSITIVE";
  if(!positive(n.cap108)) return "CAP108_NOT_POSITIVE";
  if(!positive(n.cap109)) return "CAP109_NOT_POSITIVE";
  if(!positive(n.cap128)) return "CAP128_NOT_POSITIVE";
  if(!n.bus[8]) return "MODBUS_NO_SAMPLES";
  if(n.bus[2]) return "MODBUS_UNPAIRED";
  if(n.bus[3]) return "MODBUS_EXCEPTION";
  if(n.bus[4]) return "MODBUS_MISMATCH";
  return nullptr;
}
// An operator-requested maintenance restart is bound to the completed P2
// session. Never restart from a previously observed word. One new read only.
struct RestartProbe {
  uint64_t started{}, floor{}, prior{}, request{}, reply_at{};
  bool used{}, active{};
  const char *reason{"NOT_REQUESTED"};
  bool open(uint64_t now) const {
    return active && now>=started && now-started<NativePreflight::timeout_ms;
  }
  bool fail(const char *why) {
    if(active) {active=false;reason=why;}
    return false;
  }
  // Status polling never reserves a probe or changes a refusal reason.
  bool ready(const NativeInputs &n,bool permitted) const {
    return !used && !active && permitted && !native_gate_reason(n) &&
           n.remote[1] && n.remote[2] && n.remote[0]==0 && n.remote[2]<=n.bus[0] &&
           (!n.bus[5] || n.bus[7]==3 || n.bus[7]==4);
  }
  bool begin(uint64_t now,const NativeInputs &n,uint64_t boot,uint64_t session,
             uint64_t expected_boot,uint64_t expected_session,bool permitted) {
    if(used) return false;
    if(!boot || !session || expected_boot!=boot || expected_session!=session || !ready(n,permitted)) {
      reason="RESTART_DENIED";return false;
    }
    started=now;floor=n.bus[0];prior=n.remote[2];
    active=used=true;reason="READING_1100";return true;
  }
  // In the pinned driver the action's callback precedes publication of
  // the monitor's FC03. Capture its exact current TX ID, not a later poll.
  void response(uint64_t now,const NativeInputs &n,uint16_t raw) {
    if(!open(now) || request || raw!=0 || n.remote[0]!=0 || n.remote[2]!=prior ||
       !n.bus[5] || n.bus[7]!=3 || n.bus[6]<started || n.bus[6]>now ||
       n.bus[0]<=floor || n.bus[21]>floor) {
      fail("RESTART_READ_REJECTED");return;
    }
    request=n.bus[0];reply_at=now;
  }
  bool consume(uint64_t now,const NativeInputs &n,bool permitted,bool idle) {
    if(!active) return false;
    if(!open(now)) return fail("RESTART_TIMEOUT");
    if(!permitted || native_gate_reason(n) || n.bus[21]>floor || n.remote[0]!=0 ||
       n.remote[2]!=(request?request:prior)) return fail("RESTART_CONFLICT");
    if(!request) return false;
    const auto stamp=n.remote[1];
    if(!stamp || stamp-1<reply_at || stamp-1>now || request>n.bus[0])
      return fail("RESTART_UNCORRELATED");
    if(!idle || n.bus[5]) return false;
    active=false;reason="RESTART_CONFIRMED";return true;
  }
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
// Effect measurement only; never use the deadband to relax physical caps.
inline bool near_zero_current(double a) { return std::isfinite(a) && std::abs(a)<=1.0; }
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
  void observe(const Frame &f,bool discharge=false) {
    for(size_t j=0;j<2;++j) {
      const auto i=j*12;
      const auto &v=f.rows[i];
      auto &h=history_[j];
      if (!sample_valid(roles[i],v,f.captured) || (discharge?v.value>0.5:!baseline_current(v.value))) {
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
  bool ready(const SourceWindow &w,bool discharge=false) const {
    // P3 uses a separate history and requalifies actual current/phase
    // headroom at every admission. Never relax the P2 history.
    if (!w.current || (!discharge && !baseline_in_bounds(w))) return false;
    for(size_t j=0;j<2;++j) {
      const auto i=j*12;
      const auto &h=history_[j];
      const auto &v=w.frame.rows[i];
      // Distinct independently reported samples, not repeated HA snapshots.
      // Two reports within the existing 30 s age ceiling. Only P2 requires
      // <=2 A variation; native TOU demand may change before P3 starts.
      if (!h.latest.valid || !h.previous.valid || v.reported!=h.latest.reported ||
          v.value!=h.latest.value || h.previous.reported>=h.latest.reported ||
          w.age_s[i]<0 || w.age_s[i]+double(h.latest.reported-h.previous.reported)>=30 ||
          (!discharge && std::abs(h.latest.value-h.previous.value)>2)) return false;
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
    discharge_history_.observe(f,true);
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
  void invalidate() {present_=false;pending_.reset();baseline_={};discharge_history_={};}
  bool stable_baseline(const SourceWindow &w) const {return baseline_.ready(w);}
  bool stable_discharge(const SourceWindow &w) const {return discharge_history_.ready(w,true);}
  const Frame *pending_veto() const {return pending_?&*pending_:nullptr;}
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
  // The HA packet already contains the exact token of the heartbeat event
  // which generated all 27 rows. It is the coherent observation; the
  // separately delivered watchdog token is independent liveness, not a
  // second half which must arrive in lockstep. Its actual freshness remains
  // a mandatory native gate in Runtime (unchanged 15 s).
  bool snapshot_current(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return present_ && token_valid(heartbeat) && wall>=wall_at_receive_ &&
           mono>=received_ && double(initial_age_)+
           std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0)<12;
  }
  // Caller-owned scratch for status. Expire it before every attempt, including
  // early returns. The copied frame stays independent of future HA handovers.
  bool read_window(SourceWindow &out,int64_t wall,uint64_t mono,
                   const std::string &heartbeat) const {
    out.current=false;
    out.valid_until_ms=0;
    if(!snapshot_current(wall,mono,heartbeat) ||
       (highest_offered_>frame_.captured && !pending_)) return false;
    // A valid but future-UTC packet can wait; it cannot renew or replace the
    // prior coherent observation. A malformed/expired/regressed candidate
    // is not a transition to tolerate, even if an old frame remains stored.
    if(pending_) {
      if(wall<pending_wall_ || mono<pending_mono_ || mono-pending_mono_>=12000)
        return false;
      for(size_t i=0;i<roles.size();++i) {
        const auto &s=pending_->rows[i];const auto &role=roles[i];
        if(!sample_valid(role,s,pending_->captured) ||
           (role.kind!=2 && double(pending_->captured-s.reported)+(role.kind==1?s.value:0)>=30))
          return false;
      }
    }
    const auto elapsed=std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0);
    double remaining=12-initial_age_-elapsed;
    for(size_t i=0;i<roles.size();++i) {
      const auto a=age(i,wall,mono);
      if(a<0 || (roles[i].kind!=2 && a>=30)) return false;
      out.age_s[i]=a;
      if(roles[i].kind!=2) remaining=std::min(remaining,30-a);
    }
    const auto ms=std::floor(remaining*1000);
    if(!(ms>=1) || ms>12000) return false;
    const auto duration=uint64_t(ms);
    if(mono>std::numeric_limits<uint64_t>::max()-duration) return false;
    out.valid_until_ms=mono+duration;
    out.frame=frame_;
    // Current means the coherent accepted frame is still fresh, NOT that
    // a pending packet has been clock-validated. Never count that packet
    // as physical effect or permit its data to renew this window.
    out.current=true;
    return true;
  }
  std::optional<SourceWindow> source_window(int64_t wall,uint64_t mono,
                                            const std::string &heartbeat) const {
    std::optional<SourceWindow> w{std::in_place};
    if(!read_window(*w,wall,mono,heartbeat)) return std::nullopt;
    return w;
  }
  // Apply to a just-read window only. Pending packets may veto, never grant.
  bool qualifies(const SourceWindow &w,bool admission,bool require_baseline) const {
    if(!w.current || !pack_values_ok(w.frame,admission) ||
       (require_baseline && !baseline_values(w.frame))) return false;
    if(pending_ && (!pack_values_ok(*pending_,admission) ||
       (require_baseline && (!baseline_values(*pending_) ||
        std::abs(pending_->rows[0].value-w.frame.rows[0].value)>2 ||
        std::abs(pending_->rows[12].value-w.frame.rows[12].value)>2))))
      return false;
    return true;
  }
  std::optional<SourceWindow> qualified_window(int64_t wall,uint64_t mono,
      const std::string &heartbeat,bool admission,bool require_baseline) const {
    std::optional<SourceWindow> w{std::in_place};
    if(!read_window(*w,wall,mono,heartbeat) || !qualifies(*w,admission,require_baseline))
      return std::nullopt;
    return w;
  }
  bool complete(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return source_window(wall,mono,heartbeat).has_value();
  }
 private:
  StableBaseline baseline_{},discharge_history_{};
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
