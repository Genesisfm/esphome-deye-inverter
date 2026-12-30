// Compiled only against exact M1c-patched 2026.12.2 in candidate CI.
// Real ModbusClientDevice; no action/config can install a trusted provider.
#pragma once
#include "esphome/core/defines.h"
// ESPHome's generated umbrella header includes component headers directly.
// Keep the entire fenced driver out of unpatched/observation-only builds.
#ifdef EMS_M3B_FENCED_DRIVER
#include "m3b_protocol.h"
#include "p3_physical.h"
#include "ems_remote_envelope_fixture.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/core/hal.h"
#include <functional>
namespace ems_m3b {
using namespace ems_remote_fixture;
struct Evidence {
  Context context{};
  Limits limits{};
  Time safe_until{}, completion_ms{}, exit_until{};
  // Separate qualified passive P2a bound. Zero selects P2b (refresh/exit).
  Time expiry_observe_until{}, expiry_mode_read_at{};
  // Provider-owned DC estimates and independent phase budget, not API AC watts.
  double dc_goal_w{}, dc_grid_budget_w{}, voltage_floor_v{};
  uint16_t watchdog{};
  bool profile_verified{}, correlated{}, exit_verified{}, zero_trial_authorized{};
  // Supervised acceptance cutoff only. Cannot satisfy the positive path.
  bool trial_transport_ready{}, observation_current{};
  // These are provider observations. Revoke cannot grant mode-off.
  bool explicit_exit{}, exit_inputs_ready{};
  uint64_t request_counter{}, mode_request{};
  // Independent physical event tied to immutable request after raw read. None
  // of these fields are derived from a write ACK or supplied by API clients.
  enum class Observation { None, Zero, Charge, Native, ExpiryNative };
  Observation observation{};
  Request observed_request{}, bounded_request{};
  Time observed_at{};
  const char *provider_reason{"NOT_REPORTED"};
};
class Driver final : private esphome::modbus::ModbusClientDevice {
 public:
  using Base=esphome::modbus::ModbusClientDevice;
  using Provider=std::function<Evidence()>;
  using DischargeProvider=std::function<DischargeRuntimeEvidence(const DischargeRequest &)>;
  Driver(esphome::modbus::ModbusClientHub *hub,uint8_t slave,Id boot,Provider provider={},
         bool probe_expiry=false,bool physical_zero=false)
      :Base(hub,slave),slave_(slave),guard_(boot,bool(provider)),provider_(std::move(provider)),
       probe_expiry_(probe_expiry),physical_zero_(physical_zero),p3_guard_(boot,true),boot_(boot) {}
  Phase phase() const {return sequence_.phase();}
  bool available() const {return bool(provider_);}
  // Attached only by the internal compiled and qualified P3 source. The
  // stock build cannot obtain one.
  void set_discharge_provider(DischargeProvider provider) {
    if(!p3_selected_ && sequence_.phase()==Phase::Locked &&
       (guard_.state()==State::BootLocked || guard_.state()==State::Native))
      p3_provider_=std::move(provider);
  }
  bool discharge_available() const {return bool(p3_provider_);}
  bool discharge_selected() const {return p3_selected_;}
  bool discharge_effect_seen() const {return p3_effect_seen_;}
  bool discharge_native_seen() const {return p3_native_seen_;}
  Time discharge_native_read_at() const {return p3_native_raw_at_;}
  Time discharge_activated_at() const {return p3_activated_;}
  Time discharge_output_at() const {return p3_output_at_;}
  uint64_t discharge_native_id() const {return p3_native_id_;}
  unsigned discharge_applied() const {return p3_output_at_?sequence_.discharge_watts():0;}
  double discharge_measured() const {return p3_measured_;}
  bool discharge_zero_seen() const {return p3_zero_seen_;}
  const std::optional<DischargeRequest> &discharge_request() const {return p3_request_;}
  // Proposed bound is created by the local provider/ARM, not by the API.
  Ticket issue_discharge(DischargeRequest r) {
    if(!p3_provider_ || p3_selected_ || pending_ || busy_ ||
       sequence_.phase()!=Phase::Locked || r.identity.ticket.boot!=boot_ ||
       (guard_.state()!=State::BootLocked && guard_.state()!=State::Native)) return {};
    // Exactly one challenge per fresh driver. Do not allow P2/charge to
    // reuse the same underlying Modbus writer after P3 admission.
    r.identity.ticket.challenge=1;
    const auto t=now();auto v=p3_provider_(r);
    if(!r.valid() || !v.entry.admission(r,t,v.completion_ms) ||
       v.entry.context.mode!=Mode::Native || !v.entry.context.native_baseline) return {};
    if(!p3_guard_.confirm_native(t,v.entry.context,true)) return {};
    const auto ticket=p3_guard_.issue(t,v.entry.context,r.identity.ticket.deadline,true);
    p3_selected_=true;
    if(!(ticket==r.identity.ticket)) {fault("P3_TICKET_MISMATCH");return {};}
    p3_request_=r;return ticket;
  }
  bool submit_discharge(const DischargeRequest &r) {
    if(!p3_selected_ || p3_submitted_ || !p3_request_ || !p3_request_->matches(r) ||
       !p3_provider_ || busy_ || sequence_.phase()!=Phase::Locked) return false;
    const auto t=now();auto v=p3_provider_(r);
    if(!v.entry.admission(r,t,v.completion_ms) ||
       !p3_guard_.accept(t,v.entry.context,r.identity)) return false;
    p3_submitted_=true;
    if(!sequence_.begin_discharge_trial(r,v.entry,t,v.completion_ms)) {
      fault("P3_ENTRY_NOT_QUALIFIED");return false;
    }
    first_=true;return true;
  }
  bool stop_discharge(const DischargeRequest &r) {
    if(!p3_selected_ || !p3_submitted_ || !p3_request_ ||
       !p3_request_->matches(r) || sequence_.phase()==Phase::Fault ||
       sequence_.phase()==Phase::Locked) return false;
    if(!p3_stop_reason_) p3_stop_reason_="P3_OPERATOR_STOP";
    p3_stop_requested_=true;return true;
  }
  const char *discharge_stop_reason() const {return p3_stop_reason_;}
  bool maintenance_idle() const {
    const bool done=p3_selected_ ? p3_submitted_ && p3_native_seen_ && phase()==Phase::Locked &&
                                  !p3_rechecking_ && !p3_retired_ :
                                  physical_zero_ && zero_ticket_ && phase()==Phase::ExpiryObserved;
    return done &&
           !pending_ && !busy_ && !wire_sent_ && !expiry_probe_pending_ && !sequence_.next();
  }
#ifdef USE_HOST
  // Host-only deterministic injection of the queue/pre-wire interleaving.
  bool host_entry_queued_not_sent() const {
    return sequence_.phase()==Phase::Entry && busy_ && !wire_sent_ && !handover_retired_;
  }
  unsigned host_handover_retire_count() const {return host_handover_retire_count_;}
#endif
  Time passive_expiry_until() const {return zero_ticket_?(expiry_until_?expiry_until_:issued_expiry_until_):0;}
  Time last_raw_read_at() const {return last_raw_;}
  Time disable_until() const {return disable_until_;}
  bool zero_effect_seen() const {return zero_effect_seen_;}
  const char *first_fault_reason() const {return first_fault_reason_;}
  const char *first_fault_provider_reason() const {return first_fault_provider_reason_;}
  Time first_fault_at() const {return first_fault_at_;}
  Time first_fault_deadline() const {return first_fault_deadline_;}
  Phase first_fault_phase() const {return first_fault_phase_;}
  uint16_t first_fault_reg() const {return first_fault_reg_;}
  Time activation_mode_read_at() const {return activation_mode_at_;}
  Time activation_countdown_read_at() const {return activation_countdown_at_;}
  uint16_t activation_countdown() const {return activation_watchdog_;}
  Time first_fault_source_until() const {return first_fault_source_until_;}
  Time first_fault_policy_until() const {return first_fault_policy_until_;}
  Time first_fault_completion_ms() const {return first_fault_completion_ms_;}
  bool first_fault_wire_sent() const {return first_fault_wire_sent_;}
  const ReturnCheck &result() const {return check_;}
  Time expiry_probe_read_at() const {return check_.read_at;}
  uint16_t expiry_probe_mode() const {return check_.mode;}
  uint16_t expiry_probe_watchdog() const {return check_.watchdog;}
  bool confirm_native() {
    auto v=sample(); auto t=now();
    return sequence_.phase()==Phase::Locked && (v.profile_verified || v.zero_trial_authorized) && v.correlated &&
           guard_.confirm_native(t,v.context,true);
  }
  Ticket issue() { return issue_kind(false); }
  Ticket issue_zero(const Scope &scope) { return issue_kind(true,&scope); }
  bool submit_zero(const Envelope &intent) {
    if(p3_selected_) return false;
    auto v=sample(); const auto t=now();
    if (!zero_ticket_ || !intent.intent.zero_only || busy_ || pending_ ||
        !v.zero_trial_authorized || !transport_ok(v,true) || !same(v.bounded_request,intent.request) ||
        !intent.intent.valid(v.limits) || (v.trial_transport_ready?
          (!v.context.fresh(t) || !request_fits(v,t,intent.request.ticket.deadline,0)):
          !fits(v,t,intent.request.ticket.deadline,0))) return false;
    // Absolute commissioning ceiling, not a watchdog timer setting.
    // The qualified provider must leave the independent stop margin.
    if (v.expiry_observe_until && (v.expiry_observe_until<=t ||
        v.expiry_observe_until-t>=300000)) return false;
    const auto soc=uint16_t(std::floor(intent.intent.target_soc*10));
    if (!soc || v.watchdog<10 || v.watchdog>18000) return false;
#ifndef USE_HOST
    // Both strategies retain the fixed passive ceiling and no refresh.
    // Even the latest possible entry/readback must leave the entire
    // proposed watchdog interval inside the independent observation bound.
    // This checks arithmetic, not the physical validity of watchdog units.
    if (!v.expiry_observe_until || v.expiry_observe_until!=issued_expiry_until_ ||
        v.watchdog!=issued_watchdog_ || v.expiry_observe_until<=intent.request.ticket.deadline ||
        uint64_t(v.watchdog)*1000>=v.expiry_observe_until-intent.request.ticket.deadline ||
        v.completion_ms>=v.expiry_observe_until-intent.request.ticket.deadline-uint64_t(v.watchdog)*1000)
      return false;
#endif
    if(physical_zero_ && (!v.expiry_observe_until || v.explicit_exit!=check_.explicit_exit)) return false;
    if (!guard_.accept(t,v.context,v.limits,intent)) return false;
    if (!sequence_.begin_zero(v.watchdog,soc,physical_zero_)) {fault();return false;}
    expiry_until_=v.expiry_observe_until;
    disable_until_=check_.explicit_exit?physical_disable_until(expiry_until_,v.watchdog):0;
    pending_=intent;plan_=Plan{v.watchdog,soc,0};first_=true;return true;
  }
  bool refresh_zero(const Request &r) {
    if(p3_selected_) return false;
    if (!zero_ticket_ || !pending_ || !same(r,pending_->request) || busy_ ||
        !still_valid(sample(),now(),0)) return false;
    return sequence_.refresh_zero_once();
  }
  bool submit(const Envelope &intent) {
    if(p3_selected_) return false;
    auto v=sample();const auto t=now();
    if (zero_ticket_ || intent.intent.zero_only || busy_ || pending_ || !v.profile_verified || !v.correlated ||
        !same(v.bounded_request,intent.request) || !intent.intent.valid(v.limits) || !fits(v,t,intent.request.ticket.deadline,0)) return false;
    auto p=encode(v.dc_goal_w,v.dc_grid_budget_w,
                  std::min(intent.intent.charge_current_a,v.limits.total_charge_a),
                  v.voltage_floor_v,std::min(intent.intent.target_soc,v.limits.target_soc),v.watchdog);
    if (!p || !guard_.accept(t,v.context,v.limits,intent)) return false;
    const bool ok=sequence_.phase()==Phase::Active?sequence_.renew(*p):sequence_.begin(*p);
    if (!ok) { fault();return false; }
    pending_=intent;plan_=*p;first_=true;return true;
  }
  void tick() {
    if(p3_selected_) {tick_discharge();return;}
    if (!provider_) return; // disabled path: no polling, no queue, no TX
    auto v=sample();const auto t=now();
    const auto phase=sequence_.phase();
    if (phase==Phase::Locked || phase==Phase::Fault || phase==Phase::ExpiryObserved) return;
    if (phase==Phase::ExpiryObservation) {
      // Passive evidence may arrive after the write lease ended. Do not
      // renew that lease or equate elapsed time / raw mode zero with TOU.
      if(t>=expiry_until_) {fault("RETURN_DEADLINE",&v);return;}
      if(!expiry_observation_ok(v,t)) {fault("RETURN_EVIDENCE_INVALID",&v);return;}
      if(busy_) return;
      // Physical entry is done at the correlated final FC16 ACK. Neither
      // FC03 below can issue or extend a write ticket. Both are required
      // before independent zero-current evidence may count.
      if(physical_zero_ && !activation_countdown_at_) {
        if(t>=activation_until_) {fault("ACTIVATION_READBACK_DEADLINE",&v);return;}
        queue_passive(v,t,activation_mode_at_?Probe::ActivationCountdown:Probe::ActivationMode);
        return;
      }
      if(physical_zero_ && !check_.first_native_at && v.observation_current &&
         observed(v,Evidence::Observation::Zero,t)) zero_effect_seen_=true;
      if(probe_expiry_) {
        using Step=ReturnCheck::Step;
        const auto step=check_.next(t,last_raw_,plan_.watchdog,
            std::min(expiry_until_,v.expiry_observe_until),v.completion_ms,zero_effect_seen_);
        // No new entry permission. Only the one typed OFF has its own fixed bound.
        if(check_.explicit_exit && !check_.sent && !check_.already_native &&
           !request_fits(v,t,disable_until_,0)) {
          fault("EXIT_STOP_WINDOW",&v);return;
        }
        if(step==Step::Expired) {fault("RETURN_WINDOW_EXHAUSTED",&v);return;}
        if(step==Step::Read) {queue_passive(v,t,Probe::Expiry);return;}
        if(step==Step::Disable) {
          if(!exit_context(v,t)) {fault("EXIT_PROOF_MISMATCH",&v);return;}
          if(exit_current(v,t)) queue_passive(v,t,Probe::Disable);
          return;
        }
        if(step!=Step::Confirm) return;
        if(physical_zero_ && (v.context.mode!=Mode::Native || !v.mode_request ||
           v.mode_request<check_.request_id)) {fault("RETURN_MONITOR_MISMATCH",&v);return;}
        if(physical_zero_ && v.mode_request!=check_.request_id) {
          // A separate manual FC03 also read zero. Re-establish the
          // driver's own association on the normal read-only cadence.
          return;
        }
      }
      const auto raw_at=probe_expiry_?check_.first_native_at:v.expiry_mode_read_at;
      if (
          (!physical_zero_ || ((zero_effect_seen_ || check_.explicit_exit) && v.observation_current && activation_countdown_at_)) &&
          (!probe_expiry_ || (raw_at && check_.mode==0)) &&
          v.observation==Evidence::Observation::ExpiryNative &&
          same(v.observed_request,pending_->request) &&
          raw_at>last_raw_ && raw_at<=v.observed_at &&
          v.observed_at<=t && v.context.mode==Mode::Native &&
          v.context.native_baseline && v.context.transport_drained) {
        // One final FC03 after HMI prevents a 30 s readback expiring
        // between a human confirmation and the next EMS cycle. Mode must
        // remain native, even if an earlier FC03 was already in flight.
        if(physical_zero_ && check_.read_at<=v.observed_at) {
          queue_passive(v,t,Probe::Expiry);return;
        }
        sequence_.expiry_native_observed();
        pending_.reset();
      }
      return;
    }
    if (phase==Phase::Exit || phase==Phase::NativeObservation) {
      if (!exit_ok(v,t)) {fault();return;}
      if (phase==Phase::NativeObservation && v.observation==Evidence::Observation::Native &&
          v.observed_at>last_raw_ && v.observed_at<=t && v.context.mode==Mode::Native &&
          v.context.native_baseline && v.context.transport_drained) {
        sequence_.native_observed(); return;
      }
    } else {
      if (!(zero_ticket_?v.zero_trial_authorized:v.profile_verified) || !transport_ok(v,zero_ticket_) ||
          !guard_.tick(t,v.context,v.limits)) {
        // Never introduce an automatic mode-off write during the expiry
        // observation. The commissioning observer must independently verify
        // native return or use the qualified independent stop.
        if (zero_ticket_) fault("ENTRY_GUARD_OR_EVIDENCE",&v); else revoke();
        return;
      }
      if (pending_) {
        const bool wait_source=zero_ticket_ && phase==Phase::Entry && !wire_sent_ &&
          v.trial_transport_ready && !fits(v,t,pending_->request.ticket.deadline,0);
        if (!still_valid(v,t,0,wire_sent_,wait_source)) {
          if (zero_ticket_) fault("ENTRY_WINDOW_OR_EVIDENCE",&v); else revoke();return;
        }
        // This is qualified but not enough remaining observation time for
        // another full transaction. Continue on a genuinely new frame only,
        // under the SAME fixed ticket; an expired/invalid source fails closed.
        if(wait_source) return;
        if (phase==Phase::ZeroObservation && observed(v,Evidence::Observation::Zero,t)) {
          sequence_.zero_observed();
          if (zero_ticket_ && expiry_until_) {
            if (!expiry_observation_ok(v,t) || !sequence_.observe_expiry()) {fault();return;}
            // Retire all write authority immediately for P2a. Keep only the
            // immutable request identity for the passive result.
            guard_.stop();
          }
        } else if (phase==Phase::EffectObservation && observed(v,Evidence::Observation::Charge,t)) {
          const auto &r=pending_->request;
          if (!guard_.event(t,v.context,v.limits,r.ticket,r.sequence,Event::RawMatch) ||
              !guard_.event(t,v.context,v.limits,r.ticket,r.sequence,Event::EffectMatch) ||
              !sequence_.effect_observed()) {fault();return;}
          pending_.reset();
        }
      }
    }
    if (!busy_ && sequence_.next()) {
      const auto &op=*sequence_.next();auto p=op.pdu();
      busy_=true;wire_sent_=false;
      if (!Base::queue_pdu(std::span<const uint8_t>(p.data(),op.size()))) fault("QUEUE_REJECTED",&v);
    }
  }
  void revoke() {
    if(p3_selected_) {
      if(!p3_stop_reason_) p3_stop_reason_="P3_OPERATOR_STOP";
      p3_stop_requested_=true;return;
    }
    // Even a completed supervised observation can still have a durable
    // owner if the EMS lost the result. A local revoke cancels that proof.
    if (sequence_.phase()==Phase::Exit || sequence_.phase()==Phase::NativeObservation ||
        (sequence_.phase()==Phase::ExpiryObserved && !physical_zero_)) return;
    auto v=sample();
    guard_.stop();
    // Only clean/idle independently qualified exit, never queue it behind
    // an unverified command. Otherwise stop refresh and rely on proven expiry.
    if (!physical_zero_ && !busy_ && exit_ok(v,now()) && sequence_.exit()) {pending_.reset();return;}
    fault("REVOKED_LOCAL_ONLY",&v);
  }
 private:
  bool p3_stop_ok(const DischargeRuntimeEvidence &v,Time t,uint64_t wire_us=0) const {
    // Separate stop authority: a loss of entry power budget is not a reason
    // to refuse a locally verified safe mode-off. Unknown wire outcome is.
    const auto &c=v.entry.context;
    return p3_request_ && v.entry.bound.matches(*p3_request_) &&
      v.stop_authorized && v.entry.correlated &&
      c.scope==p3_request_->identity.ticket.scope && c.transport_drained &&
      c.mode!=Mode::Unknown && t<v.stop_until &&
      v.completion_ms>wire_us/1000+(wire_us%1000!=0) &&
      p3_request_->stop_fits(t,v.completion_ms) && v.completion_ms<v.stop_until-t;
  }
  bool p3_native_abort_ok(const DischargeRuntimeEvidence &v,Time t,uint64_t wire_us=0) const {
    const auto &c=v.entry.context;
    return !p3_activation_sent_ && p3_request_ && v.entry.bound.matches(*p3_request_) &&
      v.entry.correlated && c.scope==p3_request_->identity.ticket.scope &&
      c.transport_drained && c.mode==Mode::Native &&
      v.completion_ms>wire_us/1000+(wire_us%1000!=0) &&
      p3_request_->stop_fits(t,v.completion_ms);
  }
  bool p3_exit_ok(const DischargeRuntimeEvidence &v,Time t,uint64_t wire_us=0) const {
    const auto *op=sequence_.next();
    if(p3_native_abort_) return op && !op->write && op->reg==1100 && op->value==0 &&
      p3_native_abort_ok(v,t,wire_us);
    return p3_stop_ok(v,t,wire_us);
  }
  // Identical decision in the loop and just before a queued frame goes
  // on the wire. Retiring a never-sent read does not repeat a transaction.
  bool p3_can_wait(const DischargeRuntimeEvidence &v,Time t) const {
    if(p3_stop_requested_ || p3_output_at_ || !v.wait_for_sample ||
       !p3_request_->entry_fits(t,v.completion_ms) ||
       (p3_activated_ && t>=p3_activated_+45000)) return false;
    const auto phase=sequence_.phase();
    if(phase==Phase::ZeroObservation || phase==Phase::Charge) return true;
    if(phase!=Phase::Entry) return false;
    if(!p3_activation_sent_) return true;
    return sequence_.discharge_watchdog_read() && p3_activated_ &&
      v.entry.correlated && v.entry.bound.matches(*p3_request_) &&
      v.entry.context.mode==Mode::Remote && v.entry.context.transport_drained &&
      v.entry.context.scope==p3_request_->identity.ticket.scope;
  }
  void p3_record_stop(const DischargeRuntimeEvidence &v,Time t) {
    if(p3_stop_reason_) return;
    if(v.blocker) p3_stop_reason_=v.blocker;
    else if(!p3_request_->entry_fits(t,v.completion_ms)) p3_stop_reason_="P3_ENTRY_DEADLINE";
    else if(p3_activated_ && t>=p3_activated_+45000) p3_stop_reason_="P3_OBSERVATION_TIMEOUT";
    else if(sequence_.discharge_watchdog_read()) p3_stop_reason_="P3_WATCHDOG_READ_DENIED";
    else if(sequence_.phase()==Phase::Entry) p3_stop_reason_="P3_ENTRY_LIMIT";
    else if(sequence_.phase()==Phase::ZeroObservation) p3_stop_reason_="P3_ZERO_LIMIT";
    else if(sequence_.phase()==Phase::Charge) p3_stop_reason_="P3_SETPOINT_LIMIT";
    else p3_stop_reason_="P3_EFFECT_LIMIT";
  }
  void tick_discharge() {
    if(!p3_submitted_ || !p3_request_ || !p3_provider_) return;
    auto phase=sequence_.phase();
    if(phase==Phase::Locked || phase==Phase::Fault) return;
    const auto t=now();auto v=p3_provider_(*p3_request_);
    if(!p3_request_->confirmation_fits(t)) {fault("P3_RETURN_DEADLINE");return;}
    if(phase==Phase::NativeObservation) {
      if(busy_) return;
      if(v.entry.correlated && v.entry.context.mode==Mode::Remote) {
        fault("P3_NATIVE_RELAPSE");return;
      }
      // Renew only the read evidence while the operator checks the HMI.
      // No new write, ticket or extension of the original 300 s bound.
      if(p3_native_raw_at_ && t>=std::max(p3_native_raw_at_,p3_rechecked_at_)+20000 &&
         v.entry.correlated && v.completion_ms && v.completion_ms<p3_request_->finish_by_ms-t) {
        const auto p=p3_read_native_.pdu();
        busy_=p3_rechecking_=true;wire_sent_=false;
        if(!Base::queue_pdu(std::span<const uint8_t>(p.data(),p3_read_native_.size())))
          fault("P3_NATIVE_RECHECK_QUEUE");
        return;
      }
      if(v.native_verified && v.entry.correlated && v.entry.current &&
         v.entry.bound.matches(*p3_request_) && v.entry.context.mode==Mode::Native &&
         v.entry.context.transport_drained && v.entry.context.local_ok &&
         v.entry.context.native_baseline && v.entry.context.scope==p3_request_->identity.ticket.scope &&
         t<v.entry.context.observations_until && v.observed_at>last_raw_ && v.observed_at<=t &&
         sequence_.native_observed()) p3_native_seen_=true;
      return;
    }
    const auto *step=sequence_.next();
    // Complete the paired read even if a stop arrives between an ACK
    // and its FC03. This grants no permission for a further setpoint.
    const bool drain=step && !step->write && ((step->reg==1100 && p3_activation_ack_) ||
                     (step->reg==1109 && p3_output_at_));
    if(phase==Phase::Exit && p3_probe_after_ && t<p3_probe_after_) return;
    if(phase!=Phase::Exit && !drain) {
      if((p3_activated_ && t>=p3_activated_+45000) ||
         (p3_output_at_ && t>=p3_output_at_+20000)) {
        if(!p3_stop_reason_) p3_stop_reason_="P3_OBSERVATION_TIMEOUT";
        p3_stop_requested_=true;
      }
      if(phase==Phase::ZeroObservation && p3_sink_wait_.expired(t,p3_activated_,
          p3_request_->identity.ticket.deadline,v.completion_ms)) {
        if(!p3_stop_reason_) p3_stop_reason_="P3_NO_MEASURABLE_SINK";
        p3_stop_requested_=true;
      }
      const bool at_effect=phase==Phase::EffectObservation;
      if(at_effect && !p3_stop_requested_ && v.pair_in_transit &&
         t<p3_last_pair_until_ && t<p3_request_->identity.ticket.deadline) {
        if(!p3_handover_at_) p3_handover_at_=t;
        if(t-p3_handover_at_<1000) return; // observation only, no new frame
      } else p3_handover_at_=0;
      if(v.entry.current && (phase==Phase::Charge || at_effect))
        p3_last_pair_until_=v.entry.context.observations_until;
      if(at_effect && v.entry.current && v.observed_at>last_raw_)
        p3_measured_=v.measured_discharge_w;
      const bool valid=(at_effect?v.continuation_ok:sequence_.discharge_entry_allowed(v.entry,t,v.completion_ms)) &&
                       p3_guard_.tick(t,v.entry.context);
      if(!valid || p3_stop_requested_) {
        if(busy_) return; // callback must drain the actual outstanding frame
        // A short handover can wait at zero. No new frame is sent and
        // the original deadlines continue. Never wait under positive load.
        if(p3_can_wait(v,t)) return;
        p3_record_stop(v,t);
        p3_guard_.stop();
        if(phase==Phase::Entry && !p3_activation_sent_) {
          if(!p3_native_abort_ok(v,t) || !sequence_.abort_discharge_before_activation()) {
            fault("P3_PREACTIVATION_NATIVE_UNCONFIRMED");return;
          }
          p3_native_abort_=true;
        } else if(!p3_stop_ok(v,t) || v.entry.context.mode!=Mode::Remote ||
                  !sequence_.exit()) {fault("P3_STOP_NOT_ADMITTED");return;}
        phase=sequence_.phase();
      } else if(phase==Phase::ZeroObservation && v.zero_verified &&
                v.observed_at>last_raw_ && v.observed_at<=t) {
        p3_zero_seen_=true;
        if(p3_sink_wait_.waiting(t,v)) return;
        if(!sequence_.select_discharge(v.entry,t,v.completion_ms)) {
          p3_stop_reason_="P3_NO_MEASURABLE_SINK";
          p3_stop_requested_=true;return;
        }
      } else if(phase==Phase::EffectObservation && v.effect_verified &&
                v.observed_at>last_raw_ && v.observed_at<=t &&
                std::isfinite(v.measured_discharge_w) && v.measured_discharge_w>0 &&
                v.measured_discharge_w<=p3_request_->requested_discharge_mw/1000.0) {
        const auto &r=p3_request_->identity;
        if(!p3_guard_.event(t,v.entry.context,r.ticket,Event::RawMatch) ||
           !p3_guard_.event(t,v.entry.context,r.ticket,Event::EffectMatch) ||
           !sequence_.effect_observed()) {fault("P3_EFFECT_SEQUENCE");return;}
        p3_effect_seen_=true;p3_measured_=v.measured_discharge_w;
        p3_stop_reason_="P3_EFFECT_OBSERVED";
        // First commissioning proof stops after an independent effect
        // observation, not after an unnecessary five-minute hold.
        p3_stop_requested_=true;return;
      }
    }
    if(busy_ || !sequence_.next()) return;
    if(sequence_.phase()==Phase::Exit && !p3_exit_ok(v,t)) {fault("P3_STOP_WINDOW");return;}
    const auto &op=*sequence_.next();auto p=op.pdu();
    busy_=true;wire_sent_=false;
    if(!Base::queue_pdu(std::span<const uint8_t>(p.data(),op.size()))) fault("P3_QUEUE_REJECTED");
  }
  bool p3_before_wire(uint8_t addr,std::span<const uint8_t> pdu,uint64_t wire_us) {
    if(!p3_request_ || !p3_provider_ || !p3_submitted_) return false;
    auto v=p3_provider_(*p3_request_);const auto t=now();const auto *op=sequence_.next();
    if(p3_rechecking_) return busy_ && !wire_sent_ && addr==slave_ &&
      sequence_.phase()==Phase::NativeObservation && v.entry.correlated &&
      p3_read_native_.match_request(pdu) && p3_request_->confirmation_fits(t) &&
      v.completion_ms>wire_us/1000+(wire_us%1000!=0) &&
      v.completion_ms<p3_request_->finish_by_ms-t;
    bool ok=busy_ && !wire_sent_ && addr==slave_ && op && op->match_request(pdu);
    if(ok && !op->write && sequence_.phase()!=Phase::Exit &&
       ((op->reg==1100 && p3_activation_ack_) || (op->reg==1109 && p3_output_at_))) {
      return v.entry.correlated && v.entry.bound.matches(*p3_request_) &&
             v.completion_ms>wire_us/1000+(wire_us%1000!=0) &&
             p3_request_->stop_fits(t,v.completion_ms);
    }
    if(sequence_.phase()==Phase::Exit) ok=ok && p3_exit_ok(v,t,wire_us) &&
      (!op->write || v.entry.context.mode==Mode::Remote);
    else {
      if(ok && (p3_stop_requested_ || !sequence_.discharge_entry_allowed(v.entry,t,v.completion_ms) ||
         (p3_activated_ && t>=p3_activated_+45000))) {
        // The hub will retire this unsent frame. Only its exact callback
        // may release busy_ and allow the stop-only path to proceed.
        p3_retired_=true;
        if(!p3_can_wait(v,t)) {
          p3_record_stop(v,t);
          p3_stop_requested_=true;
        }
        return false;
      }
      ok=ok && v.completion_ms>wire_us/1000+(wire_us%1000!=0) && p3_guard_.tick(t,v.entry.context);
      if(ok && first_) ok=p3_guard_.before_send(t,v.entry.context,p3_request_->identity.ticket);
    }
    if(!ok) {remember_fault("P3_PRE_WIRE_DENIED");p3_guard_.stop();sequence_.fault();}
    return ok;
  }
  void p3_sent(uint8_t addr,std::span<const uint8_t> request) {
    if(p3_rechecking_ && busy_ && addr==slave_ && p3_read_native_.match_request(request)) {
      wire_sent_=true;return;
    }
    const auto *op=sequence_.next();
    if(!p3_request_ || !busy_ || addr!=slave_ || !op || !op->match_request(request)) {
      fault("P3_SENT_CORRELATION");return;
    }
    wire_sent_=true;
    if(op->write && op->reg==1100 && op->value==1) p3_activation_sent_=true;
    if(op->write && op->reg==1109 && op->value) p3_output_at_=now();
    if(first_ && sequence_.phase()!=Phase::Exit) {
      auto v=p3_provider_(*p3_request_);
      if(!p3_guard_.event(now(),v.entry.context,p3_request_->identity.ticket,Event::Sent))
        fault("P3_SENT_GUARD");
    }
  }
  void p3_response(uint8_t addr,std::span<const uint8_t> request,std::span<const uint8_t> response) {
    if(!p3_request_ || !p3_provider_) {fault("P3_RESPONSE_IDENTITY");return;}
    const auto t=now();auto v=p3_provider_(*p3_request_);const auto *op=sequence_.next();
    if(p3_rechecking_) {
      if(!busy_ || !wire_sent_ || addr!=slave_ || !v.entry.correlated ||
         !p3_read_native_.match_request(request) || !p3_read_native_.match_response(response) ||
         !p3_request_->confirmation_fits(t) || v.request_counter<=p3_native_id_) {
        fault("P3_NATIVE_RECHECK_INVALID");return;
      }
      p3_rechecked_at_=t;p3_rechecking_=busy_=wire_sent_=false;return;
    }
    const bool exiting=sequence_.phase()==Phase::Exit;
    // Already sent transactions do not need a second completion reserve.
    const bool qualified=(exiting || (op && !op->write && (p3_activation_ack_ || p3_output_at_)))?
      (v.entry.bound.matches(*p3_request_) && v.entry.correlated && t<p3_request_->stop_by_ms):
      (v.entry.bound.matches(*p3_request_) && v.entry.correlated && t<p3_request_->identity.ticket.deadline);
    if(!busy_ || !wire_sent_ || addr!=slave_ || !op || !qualified) {fault("P3_RESPONSE_EVIDENCE");return;}
    const bool read=!op->write;
    const auto reg=op->reg;
    if(exiting && read && op->match_request(request) && response.size()==4 &&
       response[0]==3 && response[1]==2 && response[2]==0 && response[3]==1) {
      if(p3_native_abort_) {fault("P3_PREACTIVATION_NATIVE_MISMATCH");return;}
      // Mode-off was acknowledged. A delayed transition only permits
      // bounded FC03 re-observation, never a repeated FC16.
      p3_probe_after_=t+5000;busy_=wire_sent_=false;return;
    }
    const bool countdown=op->countdown;
    if(!sequence_.response(request,response)) {fault("P3_RESPONSE_MISMATCH");return;}
    if(reg==1100 && !exiting) {
      if(read) p3_activated_=activation_mode_at_=t;
      else p3_activation_ack_=true;
    }
    if(read && countdown && reg==1101 && p3_activated_) {
      activation_watchdog_=uint16_t((uint16_t(response[2])<<8)|response[3]);
      activation_countdown_at_=t;
    }
    if(first_ && !exiting) {
      if(read || !p3_guard_.event(t,v.entry.context,p3_request_->identity.ticket,Event::Ack)) {
        fault("P3_ACK_GUARD");return;
      }
      first_=false;
    }
    if(read) {
      last_raw_=t;
      if(exiting) {p3_native_raw_at_=t;p3_native_id_=v.request_counter;}
    }
    busy_=wire_sent_=false;
  }
  Ticket issue_kind(bool zero,const Scope *scope=nullptr) {
    if(p3_selected_) return {};
    auto v=sample();
    if (!(zero?v.zero_trial_authorized:v.profile_verified) || !transport_ok(v,zero) || busy_ || pending_ ||
        (zero && (!scope || !(v.context.scope==*scope) || sequence_.phase()!=Phase::Locked))) return {};
    const auto t=now();
#ifndef USE_HOST
    if (zero && (v.watchdog<10 || v.watchdog>18000 || !v.expiry_observe_until ||
                 v.expiry_observe_until<=t || v.expiry_observe_until-t>=300000)) return {};
#endif
    // Only the first qualified zero admission may confirm a boot baseline.
    // Never use prepare as automatic recovery from an uncertain/faulted trial.
    if (zero && guard_.state()==State::BootLocked &&
        (!v.context.fresh(t) || !guard_.confirm_native(t,v.context,true))) return {};
    // Source freshness and the full entry transaction are different clocks.
    // Physical P2a uses one immutable entry deadline from the already-fixed
    // passive endpoint. The original 30 s operator arm is still enforced at
    // prepare and submit by Runtime. Nonphysical and normal routes retain
    // their previous ticket budget. No new or extended ticket after submit.
    Time commissioning_until=0;
    const bool physical_entry=zero && physical_zero_ && v.trial_transport_ready;
    if(zero && v.trial_transport_ready) {
      if(physical_entry)
        commissioning_until=std::min(v.context.policy_until,
                                      physical_entry_until(v.expiry_observe_until,v.watchdog,v.completion_ms));
      else {
        if(t>std::numeric_limits<Time>::max()-12000) return {};
        commissioning_until=std::min(v.context.policy_until,t+12000);
      }
      if(!v.context.fresh(t) || !request_fits(v,t,commissioning_until,0)) return {};
    }
    auto ticket=guard_.issue(t,v.context,v.limits,commissioning_until,physical_entry);
#ifndef USE_HOST
    if (ticket.valid() && zero) {
      if (v.expiry_observe_until<=ticket.deadline ||
          uint64_t(v.watchdog)*1000>=v.expiry_observe_until-ticket.deadline ||
          v.completion_ms>=v.expiry_observe_until-ticket.deadline-uint64_t(v.watchdog)*1000) {
        guard_.stop(); return {};
      }
      issued_expiry_until_=v.expiry_observe_until;
      issued_watchdog_=v.watchdog;
    }
#endif
    if (ticket.valid()) {
      zero_ticket_=zero;
      check_.explicit_exit=zero && physical_zero_ && probe_expiry_ && v.explicit_exit;
    }
    return ticket;
  }
  static bool transport_ok(const Evidence &v,bool zero) {
#ifdef USE_HOST
    return v.correlated;
#else
    return zero ? v.trial_transport_ready : v.correlated;
#endif
  }
  static bool same(const Request &a,const Request &b){return a.ticket==b.ticket && a.sequence==b.sequence;}
  static Time now(){return esphome::millis_64();}
  Evidence sample(){return provider_?provider_():Evidence{};}
  bool request_fits(const Evidence &v,Time t,Time deadline,uint64_t wire_us) const {
    const auto until=std::min({deadline,v.safe_until,v.context.policy_until});
    return v.completion_ms>wire_us/1000+(wire_us%1000!=0) &&
           t<until && v.completion_ms<until-t;
  }
  bool fits(const Evidence &v,Time t,Time deadline,uint64_t wire_us) const {
    return request_fits(v,t,deadline,wire_us) && t<v.context.observations_until &&
           v.completion_ms<v.context.observations_until-t;
  }
  bool still_valid(const Evidence &v,Time t,uint64_t wire_us,bool on_wire=false,
                   bool allow_source_wait=false) {
    if (!pending_ || !(zero_ticket_?v.zero_trial_authorized:v.profile_verified) || !transport_ok(v,zero_ticket_) || !same(v.bounded_request,pending_->request)) return false;
    const auto deadline=pending_->request.ticket.deadline;
    // The full completion reserve is mandatory at queue and pre-wire. For an
    // already sent P2 entry frame, require the same absolute deadlines and every
    // other guard; its already-started transaction needs no second reserve.
    const bool completion_only=zero_ticket_ && sequence_.phase()==Phase::Entry && on_wire;
    const auto until=std::min({deadline,v.safe_until,v.context.policy_until,v.context.observations_until});
    const bool source_wait=allow_source_wait && zero_ticket_ && v.trial_transport_ready &&
      sequence_.phase()==Phase::Entry && !on_wire && v.context.fresh(t) &&
      request_fits(v,t,deadline,wire_us);
    if (!(completion_only?zero_entry_completion_window(t,until,v.completion_ms):
          (fits(v,t,deadline,wire_us) || source_wait)) ||
        !guard_.tick(t,v.context,v.limits)) return false;
    if (zero_ticket_) {
      const auto phase=sequence_.phase();
      return pending_->intent.zero_only && pending_->intent.valid(v.limits) &&
             v.watchdog==plan_.watchdog && plan_.magnitude==0 &&
             uint16_t(std::floor(pending_->intent.target_soc*10))==plan_.soc &&
             ((phase!=Phase::ZeroHold && phase!=Phase::ZeroRefresh) || v.context.mode==Mode::Remote);
    }
    auto p=encode(v.dc_goal_w,v.dc_grid_budget_w,
                  std::min(pending_->intent.charge_current_a,v.limits.total_charge_a),
                  v.voltage_floor_v,std::min(pending_->intent.target_soc,v.limits.target_soc),v.watchdog);
    return p && p->watchdog==plan_.watchdog && p->magnitude>=plan_.magnitude && p->soc>=plan_.soc;
  }
  bool observed(const Evidence &v,Evidence::Observation kind,Time t) const {
    if (!pending_ || v.context.mode!=Mode::Remote || v.observation!=kind ||
        v.observed_at<=last_raw_ || v.observed_at>t) return false;
    const auto &r=pending_->request;
    return v.observed_request.ticket==r.ticket && v.observed_request.sequence==r.sequence;
  }
  bool expiry_observation_ok(const Evidence &v,Time t) const {
    // Both original and current qualified bounds apply; no extension.
    return zero_ticket_ && pending_ && (!busy_ || expiry_probe_pending_) && !sequence_.next() &&
           expiry_until_ && t<std::min(expiry_until_,v.expiry_observe_until) &&
           v.zero_trial_authorized && transport_ok(v,true) && v.context.checks_ok &&
           (!physical_zero_ || v.explicit_exit==check_.explicit_exit) &&
           v.context.local_ok && v.context.owner_clear &&
           v.context.scope==pending_->request.ticket.scope &&
           same(v.bounded_request,pending_->request) &&
           t<v.context.observations_until;
  }
  // Reuse the fenced queue and fixed Op encoding. No API register/value.
  enum class Probe { None, ActivationMode, ActivationCountdown, Expiry, Disable };
  static constexpr Op disable_{1100,0,true,false};
  bool exit_context(const Evidence &v,Time t) const {
    return physical_zero_ && check_.explicit_exit && !check_.sent && !check_.already_native &&
      check_.read_at && check_.mode==1 && t>=check_.read_at &&
      t-check_.read_at<30000 && check_.request_id && check_.request_id==v.mode_request &&
      v.context.mode==Mode::Remote && pending_ && pending_->intent.zero_only &&
      v.context.authorized && v.context.transport_drained && v.watchdog==plan_.watchdog &&
      v.expiry_observe_until==expiry_until_ && request_fits(v,t,disable_until_,0);
  }
  bool exit_current(const Evidence &v,Time t) const {
    return v.exit_inputs_ready && v.observation_current;
  }
  static constexpr std::array<uint8_t,5> probe_pdu(Probe p) {
    switch(p) {
      case Probe::ActivationMode: return {3,0x04,0x4c,0,1};
      case Probe::ActivationCountdown: return {3,0x04,0x4d,0,1};
      case Probe::Expiry: return {3,0x04,0x4c,0,2};
      default: return {};
    }
  }
  bool passive_probe_matches(uint8_t addr,std::span<const uint8_t> in) const {
    if(probe_==Probe::Disable) return addr==slave_ && disable_.match_request(in);
    const auto p=probe_pdu(probe_);
    return probe_!=Probe::None && addr==slave_ && in.size()==p.size() &&
           std::equal(in.begin(),in.end(),p.begin());
  }
  Time probe_until(const Evidence &v,Probe p) const {
    const auto bound=std::min(expiry_until_,v.expiry_observe_until);
    if(p==Probe::Disable || (p==Probe::Expiry && check_.explicit_exit && !check_.sent && !check_.already_native))
      return pending_?std::min(bound,disable_until_):0;
    return p==Probe::Expiry?bound:std::min(bound,activation_until_);
  }
  bool probe_request_fits(const Evidence &v,Time t,uint64_t wire_us,Probe p) const {
    const auto until=probe_until(v,p);
    return p!=Probe::None && expiry_observation_ok(v,t) && t<until &&
           v.completion_ms>wire_us/1000+(wire_us%1000!=0) && v.completion_ms<until-t;
  }
  bool probe_fits(const Evidence &v,Time t,uint64_t wire_us,Probe p) const {
    return probe_request_fits(v,t,wire_us,p) &&
           (p!=Probe::Disable || (exit_context(v,t) && exit_current(v,t))) &&
           t<v.context.observations_until &&
           v.completion_ms<v.context.observations_until-t;
  }
  void queue_passive(const Evidence &v,Time t,Probe p) {
    if(!probe_fits(v,t,0,p)) {
      // Wait only on a still valid, short source; never extend the passive
      // or activation verification deadlines. No request was transmitted.
      if(v.trial_transport_ready && probe_request_fits(v,t,0,p)) return;
      fault("PASSIVE_PROBE_WINDOW",&v);return;
    }
    probe_=p;expiry_probe_pending_=busy_=true;wire_sent_=false;
    if(p==Probe::Disable) {
      const auto off=disable_.pdu();
      if(!Base::queue_pdu(std::span<const uint8_t>(off))) fault("EXIT_QUEUE",&v);
      return;
    }
    const auto data=probe_pdu(p);
    if(!Base::queue_pdu(std::span<const uint8_t>(data))) fault("PASSIVE_PROBE_QUEUE",&v);
  }
  bool exit_ok(const Evidence &v,Time t) const {
    return (zero_ticket_?v.zero_trial_authorized:v.profile_verified) && v.exit_verified && v.correlated &&
           v.completion_ms>0 && t<v.exit_until && v.completion_ms<v.exit_until-t;
  }
  bool authorize_before_wire(uint8_t addr,std::span<const uint8_t> pdu,uint64_t wire_us) override {
    if(p3_selected_) return p3_before_wire(addr,pdu,wire_us);
    auto v=sample();const auto t=now();const auto *op=sequence_.next();
    if (expiry_probe_pending_ && sequence_.phase()==Phase::ExpiryObservation) {
      const bool correlated=busy_ && !wire_sent_ && passive_probe_matches(addr,pdu);
      const bool ok=correlated && probe_fits(v,t,wire_us,probe_);
      if(!ok && correlated && v.trial_transport_ready &&
         (probe_!=Probe::Disable || exit_context(v,t)) &&
         probe_request_fits(v,t,wire_us,probe_)) {
        handover_retired_=true;return false; // exact never-sent callback required
      }
      if (!ok) {remember_fault("PASSIVE_PROBE_DENIED",&v);guard_.stop();sequence_.fault();pending_.reset();expiry_probe_pending_=false;}
      return ok;
    }
    bool ok=busy_ && addr==slave_ && op && op->match_request(pdu);
    if (ok && pending_ && zero_ticket_ && v.trial_transport_ready && !wire_sent_ &&
        !fits(v,t,pending_->request.ticket.deadline,wire_us) &&
        still_valid(v,t,wire_us,false,true)) {
      // The hub retires a denied READY entry without transmitting it. Only
      // its exact on_not_sent callback can resume the same unsent step.
      // No queue mutation, new ticket, retry of a sent frame or lease refresh.
      handover_retired_=true;return false;
    }
    if (sequence_.phase()==Phase::Exit)
      ok=ok && exit_ok(v,t) && v.completion_ms>wire_us/1000+(wire_us%1000!=0);
    else {
      ok=ok && still_valid(v,t,wire_us);
      if (ok && first_) ok=guard_.before_send(t,v.context,v.limits,*pending_);
    }
    // Never mutate hub queue from pre-wire hook; denied frame retired by hub.
    if (!ok) {remember_fault("PRE_WIRE_DENIED",&v);guard_.stop();sequence_.fault();pending_.reset();}
    return ok;
  }
  void on_sent(uint8_t addr,std::span<const uint8_t> request) override {
    if(p3_selected_) {p3_sent(addr,request);return;}
    auto v=sample();const auto *op=sequence_.next();
    if (expiry_probe_pending_ && sequence_.phase()==Phase::ExpiryObservation) {
      if (!busy_ || !passive_probe_matches(addr,request)) {fault("PASSIVE_SENT_CORRELATION",&v);return;}
      if(probe_==Probe::Disable) {
        check_.sent=true;check_.reads_before_off=check_.reads;
      }
      wire_sent_=true;return;
    }
    if (!busy_ || addr!=slave_ || !op || !op->match_request(request)) {fault("SENT_CORRELATION",&v);return;}
    wire_sent_=true;
    if (first_ && sequence_.phase()!=Phase::Exit) {
      if (!pending_ || !guard_.event(now(),v.context,v.limits,pending_->request.ticket,
                                    pending_->request.sequence,Event::Sent)) fault();
    }
  }
  void on_response(uint8_t addr,std::span<const uint8_t> request,std::span<const uint8_t> response) override {
    if(p3_selected_) {p3_response(addr,request,response);return;}
    auto v=sample();const auto t=now();const auto *op=sequence_.next();
    if (expiry_probe_pending_ && sequence_.phase()==Phase::ExpiryObservation) {
      const auto p=probe_;
      if (!busy_ || !wire_sent_ || !passive_probe_matches(addr,request) ||
          !expiry_observation_ok(v,t) || t>=probe_until(v,p)) {
        fault("RETURN_CORRELATION_OR_DEADLINE",&v);return;
      }
      if(p==Probe::Disable) {
        if(!check_.sent || check_.acknowledged || !disable_.match_response(response)) {
          fault("EXIT_ACK_UNCONFIRMED",&v);return;
        }
        check_.acknowledged=true;
        probe_=Probe::None;expiry_probe_pending_=busy_=wire_sent_=false;
        return;
      }
      if(response.size()!=(p==Probe::Expiry?6u:4u) || response[0]!=3 ||
          response[1]!=(p==Probe::Expiry?4:2)) {fault("PASSIVE_PROBE_RESPONSE",&v);return;}
      const uint16_t raw=uint16_t(response[2])<<8|response[3];
      if(p==Probe::ActivationMode) {
        if(raw!=1) {fault("ACTIVATION_MODE_MISMATCH",&v);return;}
        activation_mode_at_=t;
      } else if(p==Probe::ActivationCountdown) {
        if(!activation_mode_at_ || !raw || raw>plan_.watchdog) {
          fault("ACTIVATION_WATCHDOG_MISMATCH",&v);return;
        }
        activation_watchdog_=raw;activation_countdown_at_=last_raw_=t;
      } else {
        // The monitor increments the counter on TX. Its matched words
        // are published after this callback and checked on the next tick.
        if(!check_.record(t,v.request_counter,raw,uint16_t(response[4])<<8|response[5])) {
          fault("RETURN_MODE_OR_ID_MISMATCH",&v);return;
        }
      }
      probe_=Probe::None;expiry_probe_pending_=busy_=wire_sent_=false;
      return;
    }
    const bool exiting=sequence_.phase()==Phase::Exit;
    if (!busy_ || addr!=slave_ || !op || (exiting?!exit_ok(v,t):!still_valid(v,t,0,wire_sent_))) {fault("RESPONSE_EVIDENCE_OR_CORRELATION",&v);return;}
    const bool read=!op->write;
    const auto reg=op->reg;const auto phase=sequence_.phase();
    if (!sequence_.response(request,response)) {remember_fault("RESPONSE_MISMATCH",&v,reg,phase);fault();return;}
    if (first_ && !exiting) {
      if (read || !pending_ || !guard_.event(t,v.context,v.limits,pending_->request.ticket,
                                           pending_->request.sequence,Event::Ack)) {fault();return;}
      first_=false; // first ACK only, not sequence/raw/effect completion
    }
    if (read) last_raw_=t;
    busy_=wire_sent_=false;
    if (physical_zero_ && zero_ticket_ && expiry_until_ &&
        sequence_.phase()==Phase::ZeroObservation) {
      // Exact final activation write ACK, NOT a raw/effect confirmation.
      // Entry authority ends here. Independent activation FC03s
      // must finish before the candidate watchdog interval and original bound.
      if(!sequence_.observe_expiry()) {fault();return;}
      activation_until_=std::min(expiry_until_,t+uint64_t(plan_.watchdog)*1000);
      guard_.stop();
    }
  }
  void on_not_sent(uint8_t addr,std::span<const uint8_t> request) override {
    if(p3_selected_) {
      const auto *step=sequence_.next();
      if(p3_retired_ && busy_ && !wire_sent_ && addr==slave_ && step && step->match_request(request)) {
#ifdef USE_HOST
        ++host_handover_retire_count_;
#endif
        p3_retired_=busy_=false;return;
      }
      fault("P3_NOT_SENT");return;
    }
    const auto *op=sequence_.next();
    if(handover_retired_ && busy_ && !wire_sent_ && pending_ && zero_ticket_ &&
       expiry_probe_pending_ && sequence_.phase()==Phase::ExpiryObservation &&
       passive_probe_matches(addr,request)) {
      probe_=Probe::None;handover_retired_=busy_=expiry_probe_pending_=false;
      return;
    }
    if(handover_retired_ && busy_ && !wire_sent_ && pending_ && zero_ticket_ &&
       sequence_.phase()==Phase::Entry && addr==slave_ && op && op->match_request(request)) {
      handover_retired_=busy_=false;
#ifdef USE_HOST
      ++host_handover_retire_count_;
#endif
      return;
    }
    fault("NOT_SENT");
  }
  bool on_no_response(uint8_t,std::span<const uint8_t>) override {fault("NO_RESPONSE");return false;}
  void on_error(uint8_t,std::span<const uint8_t>,esphome::modbus::ExceptionCode) override {fault("MODBUS_EXCEPTION");}
  // Sticky per-driver first failure. Later EMS revoke cannot replace it.
  void remember_fault(const char *reason,const Evidence *v=nullptr,uint16_t reg=0,Phase prior=Phase::Fault) {
    if (first_fault_reason_) return;
    first_fault_reason_=reason; first_fault_at_=now();
    first_fault_phase_=prior==Phase::Fault?sequence_.phase():prior;
    first_fault_reg_=reg?reg:(sequence_.next()?sequence_.next()->reg:
        (probe_==Probe::ActivationCountdown?1101:probe_==Probe::None?0:1100));
    first_fault_deadline_=p3_request_?p3_request_->identity.ticket.deadline:
      (pending_?pending_->request.ticket.deadline:0);
    first_fault_provider_reason_=v?v->provider_reason:"NOT_SAMPLED";
    first_fault_source_until_=v?v->context.observations_until:0;
    first_fault_policy_until_=v?v->context.policy_until:0;
    first_fault_completion_ms_=v?v->completion_ms:0;first_fault_wire_sent_=wire_sent_;
  }
  void fault(const char *reason="DRIVER_FAULT",const Evidence *v=nullptr){
    remember_fault(reason,v);if(p3_selected_) p3_guard_.stop();guard_.stop();sequence_.fault();pending_.reset();busy_=wire_sent_=expiry_probe_pending_=handover_retired_=false;Base::clear_tx_queue_for_device();
  }
  uint8_t slave_;
  EnvelopeFixture guard_;
  Provider provider_;
  Sequence sequence_;
  Plan plan_{};
  std::optional<Envelope> pending_;
  Time last_raw_{}, expiry_until_{}, issued_expiry_until_{}, disable_until_{};
  uint16_t issued_watchdog_{};
  bool busy_{},wire_sent_{},first_{},zero_ticket_{},zero_effect_seen_{};
  bool probe_expiry_{},physical_zero_{},expiry_probe_pending_{},handover_retired_{};
  Probe probe_{Probe::None};
  Time activation_until_{},activation_mode_at_{},activation_countdown_at_{};
  uint16_t activation_watchdog_{};
#ifdef USE_HOST
  unsigned host_handover_retire_count_{};
#endif
  ReturnCheck check_{};
  Guard p3_guard_;
  Id boot_{};
  DischargeProvider p3_provider_;
  std::optional<DischargeRequest> p3_request_;
  Time p3_native_raw_at_{},p3_activated_{},p3_output_at_{},p3_probe_after_{};
  uint64_t p3_native_id_{};
  double p3_measured_{};
  SinkWait p3_sink_wait_{};
  const char *p3_stop_reason_{};
  static constexpr Op p3_read_native_{1100,0,false,false};
  Time p3_rechecked_at_{},p3_last_pair_until_{},p3_handover_at_{};
  bool p3_rechecking_{},p3_activation_ack_{},p3_retired_{},p3_activation_sent_{},p3_native_abort_{};
  bool p3_selected_{},p3_submitted_{},p3_stop_requested_{},p3_effect_seen_{},p3_native_seen_{},p3_zero_seen_{};
  const char *first_fault_reason_{},*first_fault_provider_reason_{};
  Time first_fault_at_{},first_fault_deadline_{},first_fault_source_until_{},first_fault_policy_until_{},
       first_fault_completion_ms_{};
  bool first_fault_wire_sent_{};
  Phase first_fault_phase_{Phase::Locked};
  uint16_t first_fault_reg_{};
};
} // namespace ems_m3b

#endif // EMS_M3B_FENCED_DRIVER
