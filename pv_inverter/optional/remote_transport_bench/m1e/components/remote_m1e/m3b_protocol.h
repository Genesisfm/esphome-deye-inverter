// #388 M3b: candidate map, not a confirmed Deye profile or an admission policy.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <optional>
#include <limits>
#include <span>
#include "ems_remote_guard_fixture.h"

namespace ems_m3b {
struct Plan {
  uint16_t watchdog{}, soc{}, magnitude{};
  bool valid() const { return watchdog>=10 && watchdog<=18000 && soc>0 && soc<=1000 &&
                             magnitude>0 && magnitude<=1200; }
  uint16_t charge_word() const { return uint16_t(0u-magnitude); }
};
// All three watt bounds are *already qualified DC* values. AC requests are
// deliberately absent. voltage_floor_v must cover the physical lease, not an
// optimistic instantaneous voltage. e.g. 15 W per LSB for the candidate 15K.
inline std::optional<Plan> encode(double dc_goal_w,double dc_grid_budget_w,double cap_a,
                                 double voltage_floor_v,double soc_pct,uint16_t watchdog) {
  for (auto v:{dc_goal_w,dc_grid_budget_w,cap_a,voltage_floor_v,soc_pct})
    if (!std::isfinite(v) || v<=0) return {};
  if (soc_pct>100 || !std::isfinite(cap_a*voltage_floor_v)) return {};
  const double watts=std::min({dc_goal_w,dc_grid_budget_w,cap_a*voltage_floor_v,18000.0});
  Plan p{watchdog,uint16_t(std::floor(soc_pct*10)),uint16_t(std::floor(watts/15))};
  return p.valid()?std::optional<Plan>(p):std::nullopt;
}
// P3 discharge candidate arithmetic only. Deliberately a distinct type:
 // the charge-only Envelope/Driver cannot accept this as a charge Plan.
 // The 15 W/LSB magnitude and positive-discharge convention are hypotheses
 // from the documented candidate map, not an installed physical profile.
struct DischargeCandidate {
  uint16_t magnitude{};
  uint16_t candidate_word() const { return magnitude; }
  unsigned requested_dc_w() const { return unsigned(magnitude)*15; }
};
// All energy and current inputs must already be qualified locally.
// sink_budget_dc_w is a conservative DC-equivalent permitted sink,
// incorporating net demand and export constraints, not a raw AC P1 value.
// The lower voltage bound must cover the whole authorized window.
inline std::optional<DischargeCandidate> encode_discharge_candidate(
    double dc_goal_w,double sink_budget_dc_w,double dcl_a,double native_discharge_cap_a,
    double voltage_floor_v,double current_soc_pct,double reserve_soc_pct) {
  for (auto v:{dc_goal_w,sink_budget_dc_w,dcl_a,native_discharge_cap_a,voltage_floor_v,
                current_soc_pct,reserve_soc_pct})
    if (!std::isfinite(v) || v<=0) return {};
  if (current_soc_pct>100 || reserve_soc_pct>=current_soc_pct ||
      !std::isfinite(std::min(dcl_a,native_discharge_cap_a)*voltage_floor_v)) return {};
  const double watts=std::min({500.0,dc_goal_w,sink_budget_dc_w,
                              std::min(dcl_a,native_discharge_cap_a)*voltage_floor_v});
  const auto magnitude=uint16_t(std::floor(watts/15));
  if (!magnitude) return {};
  return DischargeCandidate{magnitude};
}
// P3 receiver-side typed, one-shot time/identity contract. Separate from
// charge and P2 zero envelopes. No client-supplied transport or source grant.
struct DischargeRequest {
  ems_remote_fixture::Request identity{};
  uint32_t requested_discharge_mw{}, target_soc_milli_pct{};
  uint64_t started_ms{}, stop_by_ms{}, finish_by_ms{};
  bool valid() const {
    const auto &t=identity.ticket;
    return t.valid() && t.scope.valid() && identity.sequence==1 &&
      requested_discharge_mw>0 && requested_discharge_mw<=500000 &&
      requested_discharge_mw%1000==0 && target_soc_milli_pct>0 &&
      target_soc_milli_pct<=100000 && target_soc_milli_pct%100==0 &&
      started_ms<t.deadline && t.deadline<stop_by_ms &&
      stop_by_ms<finish_by_ms && finish_by_ms-started_ms<=300000;
  }
  bool matches(const DischargeRequest &r) const {
    return identity.ticket==r.identity.ticket && identity.sequence==r.identity.sequence &&
      requested_discharge_mw==r.requested_discharge_mw &&
      target_soc_milli_pct==r.target_soc_milli_pct &&
      started_ms==r.started_ms && stop_by_ms==r.stop_by_ms && finish_by_ms==r.finish_by_ms;
  }
  // The actual provider chooses the immutable entry deadline, including
  // enough time for a separate stop transaction and native read/confirmation.
  // A read/ACK cannot extend any of these absolute receiver clocks.
  bool entry_fits(uint64_t now,uint64_t completion) const {
    return valid() && now>=started_ms && now<identity.ticket.deadline &&
      completion>0 && completion<identity.ticket.deadline-now;
  }
  bool stop_fits(uint64_t now,uint64_t completion) const {
    return valid() && now>=started_ms && now<stop_by_ms &&
      completion>0 && completion<stop_by_ms-now;
  }
  bool confirmation_fits(uint64_t now) const {
    return valid() && now>=started_ms && now<finish_by_ms;
  }
};
// All values here are provider-owned qualified inputs, not a received
// command, stale diagnostic row, or guessed conversion of net AC to DC.
// Production providers must preserve the older direction/thermal/BMS/EV/
// phase/export checks; this structure's default is not an authority grant.
struct DischargeEvidence {
  ems_remote_fixture::Context context{};
  DischargeRequest bound{};
  double sink_dc_w{}, dcl_a{}, native_discharge_cap_a{}, voltage_floor_v{};
  double pack1_soc{}, pack2_soc{}, reserve_soc{};
  uint16_t watchdog{}, unchanged_soc_raw{};
  bool approved{}, correlated{}, current{}, defer_sink_until_zero{};
  // Enter at zero only. Under TOU the inverter itself may be feeding the
  // whole load. Its pre-entry P1 import is not the post-zero load budget.
  std::optional<DischargeCandidate> admission(const DischargeRequest &r,
                                              uint64_t now,uint64_t completion) const {
    if(!defer_sink_until_zero) return candidate(r,now,completion);
    auto upper=*this;
    upper.sink_dc_w=r.requested_discharge_mw/1000.0;
    return upper.candidate(r,now,completion); // staging ceiling only
  }
  std::optional<DischargeCandidate> candidate(const DischargeRequest &r,
                                               uint64_t now,uint64_t completion) const {
    if(now>=context.observations_until || completion>=context.observations_until-now) return {};
    return checked_limit(r,now,completion,sink_dc_w);
  }
  // The final FC03 after confirmed activation cannot set power. Keep the
  // current sample and every limit, but reserve the full response time
  // against the ticket and policy, not against a future measurement.
  bool watchdog_read_allowed(const DischargeRequest &r,uint64_t now,uint64_t completion,
                             uint16_t staged) const {
    if(context.mode!=ems_remote_fixture::Mode::Remote) return false;
    const auto upper=checked_limit(r,now,completion,
      defer_sink_until_zero?r.requested_discharge_mw/1000.0:sink_dc_w);
    return upper && upper->magnitude>=staged;
  }
 private:
  std::optional<DischargeCandidate> checked_limit(const DischargeRequest &r,
      uint64_t now,uint64_t completion,double budget) const {
    if(!approved || !correlated || !current || !bound.matches(r) ||
       !(context.scope==r.identity.ticket.scope) || !context.fresh(now) ||
       !context.transport_drained || !r.entry_fits(now,completion) ||
       completion>=context.policy_until-now ||
       watchdog<10 || watchdog>18000 ||
       uint64_t(watchdog)*1000>=r.finish_by_ms-r.stop_by_ms ||
       completion>=r.stop_by_ms-r.identity.ticket.deadline ||
       uint32_t(unchanged_soc_raw)*100!=r.target_soc_milli_pct ||
       !std::isfinite(pack1_soc) || !std::isfinite(pack2_soc) ||
       pack1_soc>100 || pack2_soc>100 || voltage_floor_v<16 || voltage_floor_v>70) return {};
    return encode_discharge_candidate(r.requested_discharge_mw/1000.0,budget,dcl_a,
      native_discharge_cap_a,voltage_floor_v,std::min(pack1_soc,pack2_soc),reserve_soc);
  }
};

// Operator admission window is only for initiating the one-shot entry.
inline bool physical_arm_open(uint64_t now,uint64_t arm_at) {
  return now>=arm_at && now-arm_at<30000;
}
// One absolute deadline for the complete physical P2a entry, not the
// age of a sensor packet. Reserve two watchdog intervals (activation
// verification and countdown), one final RTU completion and the existing
// 12 s source window for the fresh native/HMI evidence. The separately
// approved independent-stop margin is outside the original passive bound.
// Every queued frame still needs fresh source evidence and the full
// configured response reserve. No extension/retry after transmission.
inline uint64_t physical_entry_until(uint64_t passive_until,uint16_t watchdog,uint64_t completion) {
  constexpr uint64_t source_window_ms=12000;
  if(watchdog<10 || watchdog>18000 || !completion ||
     completion>std::numeric_limits<uint64_t>::max()-uint64_t(watchdog)*2000-source_window_ms)
    return 0;
  const auto reserve=uint64_t(watchdog)*2000+completion+source_window_ms;
  return passive_until>reserve?passive_until-reserve:0;
}
// No extension of the immutable receiver/source deadline. While a frame is
// already on the wire, merely observe its completion; do not reserve time for
// another frame. Every new queue/pre-wire decision still requires the bound.
inline bool zero_entry_completion_window(uint64_t now,uint64_t until,uint64_t bound) {
  return bound>0 && now<until;
}
// No timers grant write authority. Only the explicit arm can reserve
// one disable, subject to a separate immutable stop bound and current evidence.
// The stop-only permission is fixed at admission. Leave the last configured
// watchdog interval of the original passive bound for independent observation.
// This neither extends the entry ticket nor assumes a physical timer guarantee.
inline uint64_t physical_disable_until(uint64_t passive_until,uint16_t watchdog) {
  const auto reserve=uint64_t(watchdog)*1000;
  return watchdog>=10 && watchdog<=18000 && passive_until>reserve?passive_until-reserve:0;
}
struct ReturnCheck {
  enum class Step { Wait, Read, Disable, Confirm, Expired };
  bool explicit_exit{}, sent{}, acknowledged{}, already_native{};
  uint64_t read_at{}, request_id{}, first_native_at{}, last_active_at{};
  uint16_t mode{}, watchdog{}, reads{}, reads_before_off{};
  // Bounded FC03 cadence while the hardware still reports active. Avoid
  // a race with the 30 s freshness check while awaiting independent HMI.
  static constexpr uint64_t recheck_ms=5000, renew_evidence_ms=20000;
  Step next(uint64_t now,uint64_t last_activation_read,uint16_t configured_s,
            uint64_t until,uint64_t completion,bool zero) const {
    if(now>=until || !completion) return Step::Expired;
    if(first_native_at && now>=read_at && now-read_at<renew_evidence_ms) return Step::Confirm;
    if(completion>=until-now) return Step::Expired;
    if(first_native_at) return Step::Read;
    if(explicit_exit && !sent) {
      // Wait for effect evidence only for a bounded sampling interval.
      // An unproved zero effect must never prevent the authorized stop.
      const auto sample_ms=std::min(uint64_t(configured_s)*500,uint64_t(30000));
      if(!zero && (now<last_activation_read || now-last_activation_read<sample_ms)) return Step::Wait;
      if(!read_at || now<read_at || now-read_at>=renew_evidence_ms) return Step::Read;
      return Step::Disable;
    }
    if(!acknowledged && explicit_exit) return Step::Wait;
    if(!explicit_exit && (now<last_activation_read ||
         now-last_activation_read<uint64_t(configured_s)*1000)) return Step::Wait;
    if(!read_at || (acknowledged && reads==reads_before_off)) return Step::Read;
    return now>=read_at && now-read_at>=recheck_ms ? Step::Read : Step::Wait;
  }
  bool record(uint64_t t,uint64_t id,uint16_t raw,uint16_t wd) {
    if(!t || !id || id<=request_id || t<=read_at || raw>1 ||
       (first_native_at && raw!=0) || (sent && !acknowledged)) return false;
    read_at=t; request_id=id; mode=raw; watchdog=wd; ++reads;
    if(raw==1) last_active_at=t;
    if(!raw && !first_native_at) {
      first_native_at=t;
      already_native=explicit_exit && !sent;
    }
    return true;
  }
};
enum class Phase { Locked, Entry, ZeroObservation, ZeroHold, ZeroRefresh, Charge, Renew, EffectObservation,
                   Active, Exit, NativeObservation, ExpiryObservation, ExpiryObserved, Fault };
struct Op {
  uint16_t reg{}, value{};
  bool write{}, countdown{};
  std::array<uint8_t,8> pdu() const {
    return {uint8_t(write?16:3),uint8_t(reg>>8),uint8_t(reg),0,1,2,
            uint8_t(value>>8),uint8_t(value)};
  }
  size_t size() const { return write?8:5; }
  bool match_request(std::span<const uint8_t> in) const {
    const auto p=pdu(); return in.size()==size() && std::equal(in.begin(),in.end(),p.begin());
  }
  bool match_response(std::span<const uint8_t> in) const {
    if (write) {
      auto p=pdu(); return in.size()==5 && std::equal(in.begin(),in.end(),p.begin());
    }
    if (in.size()!=4 || in[0]!=3 || in[1]!=2) return false;
    const auto raw=uint16_t((uint16_t(in[2])<<8)|in[3]);
    return countdown?(raw>0 && raw<=value):raw==value;
  }
};
// No arbitrary register API. Entry activates only AFTER watchdog/side/mode/
// SOC/zero setpoint readbacks. Explicit physical observations are separate.
class Sequence {
 public:
  Phase phase() const {return phase_;}
  const Op *next() const {return index_<size_?&ops_[index_]:nullptr;}
  bool begin(const Plan &p) {
    if (phase_!=Phase::Locked || !p.valid() || discharge_used_) return false;
    return stage(p,false);
  }
  // Qualified entry uses the same Sequence and its one-shot operation order.
  bool begin_discharge_trial(const DischargeRequest &r,const DischargeEvidence &e,
                             uint64_t now,uint64_t completion) {
    if(e.context.mode!=ems_remote_fixture::Mode::Native || !e.context.native_baseline) return false;
    auto d=e.admission(r,now,completion);
    if(!d || !begin_discharge_candidate(*d,e.watchdog,e.unchanged_soc_raw)) return false;
    discharge_request_=r;return true;
  }
  bool discharge_watchdog_read() const {
    const auto *op=next();
    return discharge_candidate_ && discharge_request_ && phase_==Phase::Entry &&
           op && !op->write && op->reg==1101 && op->countdown;
  }
  // Same immutable envelope and current local admission must still qualify
  // before every new entry/nonzero frame. A reduced budget cannot enlarge the
  // setpoint or silently continue an over-budget candidate.
  bool discharge_entry_allowed(const DischargeEvidence &e,uint64_t now,uint64_t completion) const {
    if(!discharge_request_ || !discharge_candidate_ ||
       (phase_!=Phase::Entry && phase_!=Phase::Charge && phase_!=Phase::ZeroObservation &&
        phase_!=Phase::EffectObservation)) return false;
    // This step can only follow the matching FC03 1100=1. The very next
    // phase requalifies zero and the full write reserve independently.
    if(discharge_watchdog_read())
      return e.watchdog_read_allowed(*discharge_request_,now,completion,plan_.magnitude);
    auto d=(phase_==Phase::Entry || phase_==Phase::ZeroObservation)
      ? e.admission(*discharge_request_,now,completion)
      : e.candidate(*discharge_request_,now,completion);
    return d && d->magnitude>=plan_.magnitude;
  }
  // Bind the sole possible positive setpoint to a post-entry sample.
  // Never increase the staged maximum even if the DCL has risen.
  bool select_discharge(const DischargeEvidence &e,uint64_t now,uint64_t completion) {
    if(phase_!=Phase::ZeroObservation || !discharge_request_ ||
       e.context.mode!=ems_remote_fixture::Mode::Remote) return false;
    auto d=e.candidate(*discharge_request_,now,completion);
    if(!d) return false;
    plan_.magnitude=std::min(plan_.magnitude,d->magnitude);
    return zero_observed();
  }
  unsigned discharge_watts() const { return discharge_candidate_?unsigned(plan_.magnitude)*15:0; }
  // Reuse activation-last and unchanged native mode-2/SOC readbacks.
  // The actual nonzero mode-2 behavior must still be measured.
  bool begin_discharge_candidate(const DischargeCandidate &d,uint16_t watchdog,uint16_t unchanged_soc) {
    if (phase_!=Phase::Locked || discharge_used_ || !d.magnitude || d.requested_dc_w()>500)
      return false;
    const Plan p{watchdog,unchanged_soc,d.magnitude};
    if (!p.valid() || !stage(p,false,false,true)) return false;
    discharge_candidate_=discharge_used_=true;
    return true;
  }
  // P2 only: explicit zero-demand entry. The existing production encoder
  // still rejects zero. This sequence does not grant physical admission;
  // the qualified commissioning caller must provide independent evidence.
  bool begin_zero(uint16_t watchdog,uint16_t soc,bool physical=false) {
    if (phase_!=Phase::Locked || watchdog<10 || watchdog>18000 || !soc || soc>1000 || discharge_used_) return false;
    return stage(Plan{watchdog,soc,0},true,physical);
  }
  bool zero_observed() {
    if (phase_!=Phase::ZeroObservation) return false;
    if (zero_only_) { reset(Phase::ZeroHold); return true; }
    // Phase::Charge is the existing internal nonzero-setpoint phase.
    reset(Phase::Charge); pair(1109,discharge_candidate_?plan_.magnitude:plan_.charge_word()); return true;
  }
  // Optional single, separately observed refresh during a zero-only trial.
  // Never generated automatically by a poll or tick.
  bool refresh_zero_once() {
    if (phase_!=Phase::ZeroHold || !zero_only_ || refreshed_) return false;
    refreshed_=true; reset(Phase::ZeroRefresh);
    add({1101,plan_.watchdog,true,false}); read(1101,plan_.watchdog,true);
    return true;
  }
  // Retire the entry sequence. The driver owns the bounded return check.
  // This sequence cannot resume, refresh or start a generic exit.
  bool observe_expiry() {
    if ((phase_!=Phase::ZeroHold && phase_!=Phase::ZeroObservation) || !zero_only_ || refreshed_ || next()) return false;
    reset(Phase::ExpiryObservation); return true;
  }
  bool expiry_native_observed() {
    if (phase_!=Phase::ExpiryObservation || next()) return false;
    // Terminal result, not a new native write grant.
    reset(Phase::ExpiryObserved); return true;
  }
  bool effect_observed() {
    if (phase_!=Phase::EffectObservation) return false;
    reset(Phase::Active); return true;
  }
  bool renew(const Plan &p) {
    if (zero_only_ || discharge_candidate_ || phase_!=Phase::Active || !p.valid() || p.watchdog!=plan_.watchdog) return false;
    reset(Phase::Renew);
    if (p.soc!=plan_.soc) pair(1110,p.soc);
    if (p.magnitude!=plan_.magnitude) pair(1109,p.charge_word());
    add({1101,p.watchdog,true,false}); read(1101,p.watchdog,true);
    plan_=p; return true;
  }
  // Caller must prove no mode-on write was sent and the bus is drained.
  // Retire the staging plan; verify native mode using one read, no write.
  bool abort_discharge_before_activation() {
    if(!discharge_candidate_ || phase_!=Phase::Entry || !next() ||
       (next()->reg==1100 && !next()->write) || next()->countdown) return false;
    reset(Phase::Exit);read(1100,0);return true;
  }
  bool exit() {
    // Caller must independently authorize the exit contract and have a clean,
    // idle bus. Never insert an exit behind an ambiguous in-flight frame.
    if (phase_!=Phase::Active && phase_!=Phase::ZeroObservation &&
        phase_!=Phase::ZeroHold && phase_!=Phase::EffectObservation &&
        !(discharge_candidate_ && (phase_==Phase::Entry || phase_==Phase::Charge))) return false;
    reset(Phase::Exit); pair(1100,0); return true;
  }
  bool native_observed() {
    if (phase_!=Phase::NativeObservation) return false;
    reset(Phase::Locked); return true;
  }
  bool response(std::span<const uint8_t> request,std::span<const uint8_t> reply) {
    const auto *op=next();
    if (!op || !op->match_request(request) || !op->match_response(reply)) {
      fault(); return false;
    }
    if (++index_==size_) {
      switch (phase_) {
        case Phase::Entry: reset(Phase::ZeroObservation); break;
        case Phase::ZeroRefresh: reset(Phase::ZeroHold); break;
        case Phase::Charge: case Phase::Renew: reset(Phase::EffectObservation); break;
        case Phase::Exit: reset(Phase::NativeObservation); break;
        default: fault(); return false;
      }
    }
    return true;
  }
  void fault(){reset(Phase::Fault);}
 private:
  bool stage(const Plan &p,bool zero_only,bool physical=false,bool keep_profile=false) {
    plan_=p; zero_only_=zero_only; refreshed_=false; discharge_candidate_=false; reset(Phase::Entry);
    pair(1101,p.watchdog); pair(1104,1);
    // Own installation readback and community Power Control=2. P2a keeps
    // that setting and the existing SOC word untouched, independently reads
    // both before enabling. No assumption of verified mode-5/SOC behavior.
    if (physical || keep_profile) {read(1105,2);read(1110,p.soc);}
    else {pair(1105,5);pair(1110,p.soc);}
    pair(1109,0);
    // Physical P2: final write ACK ends entry authority. The identical
    // two FC03 verification reads are performed by the passive driver.
    if(physical) add({1100,1,true,false});
    else {pair(1100,1); read(1101,p.watchdog,true);}
    return true;
  }
  void reset(Phase phase){phase_=phase;size_=index_=0;}
  void add(Op op){ops_[size_++]=op;}
  void read(uint16_t r,uint16_t value,bool countdown=false){add({r,value,false,countdown});}
  void pair(uint16_t r,uint16_t v){add({r,v,true,false});read(r,v);}
  std::array<Op,16> ops_{};
  size_t index_{},size_{};
  Plan plan_{};
  std::optional<DischargeRequest> discharge_request_;
  bool zero_only_{}, refreshed_{}, discharge_candidate_{}, discharge_used_{};
  Phase phase_{Phase::Locked};
};
} // namespace ems_m3b
