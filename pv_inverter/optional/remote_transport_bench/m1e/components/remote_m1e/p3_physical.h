// Same physical qualification logic in the device and in the recorded-input
// tests. No transport, user API parameters or synthetic power authority here.
#pragma once
#include "m3b_protocol.h"
#include "p3_observation.h"
namespace ems_m3b {
using namespace ems_remote_fixture;
// P3 provider is an internal trusted source, not a native API argument.
// Positive DC is discharge. Effect and native observations must be actual,
// fresh, independently received measurements, never a successful write ACK.
struct DischargeRuntimeEvidence {
  DischargeEvidence entry{};
  Time completion_ms{}, observed_at{}, stop_until{};
  bool zero_verified{}, effect_verified{}, stop_authorized{}, native_verified{}, continuation_ok{};
  double measured_discharge_w{};
  uint64_t request_counter{};
  bool wait_for_sample{},pair_in_transit{};
  const char *blocker{};  // static reason for this sample, latched only on a real stop
  std::array<int64_t,5> phase_report{};
};

// The first post-entry JK zero can precede the P1 meter update.
// No polling, grant, retry or new lease. Reserve the write/read pair
// within the existing 30 s mode observation and the entry window.
struct SinkWait {
  Time since{};
  std::array<int64_t,5> reports{};
  bool expired(Time t,Time activated,Time deadline,Time completion) const {
    return since && (t<since || t-since>=12000 || !activated || t<activated ||
      t-activated>=30000 || t>=deadline || !completion ||
      completion>=(30000-(t-activated))/2 || completion>=(deadline-t)/2);
  }
  bool waiting(Time t,const DischargeRuntimeEvidence &v) {
    if(!since && v.entry.defer_sink_until_zero && v.entry.sink_dc_w==0) {
      since=t;reports=v.phase_report;
    }
    if(!since) return false;
    for(size_t p=0;p<reports.size();++p)
      if(v.phase_report[p]<=reports[p]) return true;
    return v.entry.sink_dc_w==0;
  }
};

struct TrialInput {
  Phase phase;
  Time now,completion,activated_at,output_at,last_raw,native_read_at,native_at;
  uint64_t native_id;
  unsigned applied;
  uint16_t soc;
  bool cancelled;
};

inline DischargeRuntimeEvidence physical_discharge_evidence(
  const DischargeRequest &r,const TrialInput &i,const ems_p2::NativeInputs &n,
  const ems_p2::Receiver &p2,const ems_p3::Receiver &extra,const char *&outcome) {
    using P=Phase;
    DischargeRuntimeEvidence v{};
    const auto t=i.now;
    const auto phase=i.phase;
    const auto fresh_word=[](const ems_p2::NativeInputs &a,size_t index,Time now) {
      const auto stamp=a.remote[3*index+1];
      return stamp && now>=stamp-1 && now-(stamp-1)<30000 && a.remote[3*index+2];
    };
    const auto near_zero=[](const ems_p2::SourceWindow &w) {
      return ems_p2::near_zero_current(w.frame.rows[0].value) &&
             ems_p2::near_zero_current(w.frame.rows[12].value);
    };
    auto &e=v.entry;auto &c=e.context;
    e.bound=r;c.scope=r.identity.ticket.scope;c.policy_until=r.finish_by_ms;
    e.correlated=n.bus[8] && !n.bus[2] && !n.bus[3] && !n.bus[4];
    c.transport_drained=e.correlated;
    c.mode=(!n.remote[1] || !n.remote[2])?Mode::Unknown:
      n.remote[0]==0?Mode::Native:n.remote[0]==1?Mode::Remote:Mode::Unknown;
    v.request_counter=n.bus[0];
    v.completion_ms=i.completion;
    v.stop_until=r.stop_by_ms;
    // The activation FC03 and clean transport permit only the matching
    // mode-off and verification reads, also after heartbeat or source loss.
    v.stop_authorized=e.correlated && i.activated_at &&
      t<r.stop_by_ms && c.mode!=Mode::Unknown;
    if(!e.correlated || !r.confirmation_fits(t)) {
      v.blocker=!e.correlated?"P3_BUS_NOT_CORRELATED":"P3_RETURN_DEADLINE";return v;
    }
    if(const auto *block=ems_p2::native_gate_reason(n)) {v.blocker=outcome=block;return v;}
    const bool native_stage=phase==P::NativeObservation;
    const bool baseline=phase==P::Locked || (phase==P::Entry && !i.activated_at);
    if(phase==P::Locked && (!fresh_word(n,0,t) || c.mode!=Mode::Native ||
       !fresh_word(n,3,t) || n.remote[9]!=2 ||
       !fresh_word(n,6,t) || n.remote[18]!=i.soc)) return v;
    const bool verifying=phase==P::Entry && i.activated_at;
    const bool remote=c.mode==Mode::Remote && fresh_word(n,0,t) && i.activated_at;
    if(verifying && !remote) {v.blocker=outcome="P3_MODE_NOT_CONFIRMED";return v;}
    auto w=p2.source_window(n.wall,t,n.heartbeat);
    if(!w) {
      // The driver may wait only before activation has been sent, within
      // the original entry deadline. No source means no wire admission.
      v.wait_for_sample=phase==P::Entry && !i.activated_at && c.mode==Mode::Native;
      v.blocker="P3_SOURCE_NOT_CURRENT";outcome="P3_WAIT_FOR_MATCHING_JK_P1";return v;
    }
    if(!p2.qualifies(*w,!native_stage,false)) {
      v.blocker=outcome="P3_JK_P1_OR_BASELINE_NOT_QUALIFIED";return v;
    }
    if(baseline) {
      if(const auto *why=ems_p3::baseline(n,p2,*w,t,phase==P::Locked)) {v.blocker=outcome=why;return v;}
    }
    const auto o=extra.observe(*w,n.wall,t);
    if(!o) {
      // No new power grant. Allow an asynchronous sensor handover at
      // zero only. Under load missing evidence requests mode-off.
      v.blocker="P3_JK_P1_NOT_MATCHED";
      // After FC03 1100=1 we may only wait for the missing companion.
      // A stale mode, failed P2 check or mismatched newer P3 cannot wait.
      v.wait_for_sample=!i.cancelled && !i.output_at &&
        (verifying?extra.waiting_for_pair(*w):extra.present());
      v.pair_in_transit=phase==P::EffectObservation && !i.cancelled &&
        extra.waiting_for_pair(*w) && c.mode==Mode::Remote &&
        std::min(n.dcl,n.cap109)*40>=i.applied &&
        w->frame.rows[0].value<=1 && w->frame.rows[12].value<=1 &&
        -(w->frame.rows[0].value+w->frame.rows[12].value)*40<=500;
      if(!native_stage) outcome="P3_WAIT_FOR_MATCHING_JK_P1";
      return v;
    }
    if(!native_stage) {
      if(const auto *block=ems_p3::limits(*o)) {v.blocker=outcome=block;return v;}
    }
    c.authorized=!i.cancelled;c.checks_ok=c.local_ok=c.owner_clear=true;
    c.native_baseline=baseline ||
      (native_stage && i.native_read_at && i.native_id &&
       fresh_word(n,0,t) && c.mode==Mode::Native &&
       n.remote[2]>=i.native_id && n.bus[21]<i.native_id &&
       n.remote[1]-1+1000>=i.native_read_at);
    c.observations_until=o->valid_until_ms;
    e.approved=!i.cancelled;e.current=true;e.defer_sink_until_zero=true;
    e.pack1_soc=o->pack1_soc;e.pack2_soc=o->pack2_soc;e.reserve_soc=30;
    e.dcl_a=n.dcl;e.native_discharge_cap_a=n.cap109;e.voltage_floor_v=40;
    e.watchdog=60;e.unchanged_soc_raw=i.soc;
    v.measured_discharge_w=o->discharge_w;
    v.observed_at=std::min(o->sample_at_ms,o->phase_at_ms);
    const bool post=v.observed_at>i.last_raw;
    // At the watchdog read a short but current window is sufficient. Any
    // other denial at that step is a real veto, not a short-window wait.
    v.wait_for_sample=!verifying && o->valid_until_ms<=t+v.completion_ms;
    if(phase==P::ZeroObservation || phase==P::Charge) {
      if(!remote) {
        v.blocker="P3_MODE_NOT_CONFIRMED";e.approved=false;v.wait_for_sample=false;return v;
      }
      const bool at_zero=near_zero(*w) && post && !p2.pending();
      v.zero_verified=at_zero;
      v.phase_report=o->phase_report;
      e.sink_dc_w=at_zero?ems_p3::sink(*o):0.;
      if(phase==P::Charge && !at_zero) {
        v.blocker="P3_ZERO_NO_LONGER_VERIFIED";
        v.wait_for_sample=p2.pending() && near_zero(*w);
        e.approved=false;
      }
      outcome=!at_zero?"P3_WAIT_ZERO":e.sink_dc_w>0?"P3_ZERO_OBSERVED":"P3_NO_MEASURABLE_SINK";
    }
    if(phase==P::EffectObservation) {
      const auto watts=i.applied;
      const bool bounded=remote && watts>0 && watts<=std::min(n.dcl,n.cap109)*40 &&
        o->net_import_w>0 && o->pack1_current<=1 && o->pack2_current<=1 &&
        o->discharge_w<=500 && o->discharge_w>=-(o->pack1_voltage+o->pack2_voltage);
      v.continuation_ok=bounded && !i.cancelled;
      if(!bounded) v.blocker="P3_POWER_OR_DIRECTION_LIMIT";
      v.effect_verified=bounded && post && !p2.pending() && ems_p3::measured_effect(*o,watts);
      outcome=!bounded?"P3_POWER_OR_DIRECTION_LIMIT":
        v.effect_verified?"P3_EFFECT_OBSERVED":"P3_WAIT_EFFECT";
    }
    if(phase==P::Entry) outcome=verifying?"P3_VERIFY_WATCHDOG":"P3_ENTRY_QUALIFIED";
    if(i.cancelled) v.blocker="P3_OPERATOR_STOP";
    if(native_stage) {
      v.native_verified=c.native_baseline && i.native_at && !p2.pending();
      v.observed_at=i.native_at;
    }
    return v;
  }
} // namespace ems_m3b
