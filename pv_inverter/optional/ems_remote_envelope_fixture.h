// F8 offline envelope adapter for the already-tested F7A Guard.
// No ESPHome/API/Modbus integration, encoding, scheduling or hardware action.
#pragma once
#include "ems_remote_guard_fixture.h"
#include <cmath>
#include <optional>

namespace ems_remote_fixture {
struct Limits {
  double grid_budget_w{}, total_charge_a{}, target_soc{};
  bool valid() const {
    return positive(grid_budget_w) && positive(total_charge_a)
      && positive(target_soc) && target_soc<=100;
  }
  static bool positive(double v) { return std::isfinite(v) && v>0; }
};
struct Intent {
  double requested_grid_w{}, grid_start_budget_w{}, requested_solar_charge_w{},
         charge_current_a{}, total_charge_ceiling_a{}, target_soc{};
  bool zero_only{};
  bool valid(const Limits &limits) const {
    // Separate commissioning intent. Never accepted by the normal writer.
    if (zero_only) return limits.valid() && requested_grid_w==0 &&
      grid_start_budget_w==0 && requested_solar_charge_w==0 &&
      charge_current_a==0 && total_charge_ceiling_a==0 &&
      Limits::positive(target_soc) && target_soc<=limits.target_soc;
    return limits.valid() && Limits::positive(requested_grid_w)
      && Limits::positive(grid_start_budget_w) && std::isfinite(requested_solar_charge_w)
      && requested_solar_charge_w>=0 && Limits::positive(charge_current_a)
      && Limits::positive(total_charge_ceiling_a) && Limits::positive(target_soc)
      && grid_start_budget_w<=requested_grid_w && grid_start_budget_w<=limits.grid_budget_w
      && charge_current_a<=total_charge_ceiling_a && total_charge_ceiling_a<=limits.total_charge_a
      && target_soc<=limits.target_soc;
  }
  bool operator==(const Intent &r) const {
    return requested_grid_w==r.requested_grid_w && grid_start_budget_w==r.grid_start_budget_w
      && requested_solar_charge_w==r.requested_solar_charge_w
      && charge_current_a==r.charge_current_a && total_charge_ceiling_a==r.total_charge_ceiling_a
      && target_soc==r.target_soc && zero_only==r.zero_only;
  }
};
struct Envelope {
  Request request{};
  Intent intent{};
  bool operator==(const Envelope &r) const {
    return request.ticket==r.request.ticket && request.sequence==r.request.sequence
      && intent==r.intent;
  }
};

class EnvelopeFixture {
 public:
  explicit EnvelopeFixture(Id boot, bool simulation_enabled=false)
      : guard_(boot, simulation_enabled) {}
  static constexpr bool has_hardware_route=false;
  State state() const { return guard_.state(); }
  bool needs_native_review() const { return guard_.needs_native_review(); }
  bool confirm_native(Time now, const Context &c, bool explicit_recovery) {
    if (!guard_.confirm_native(now,c,explicit_recovery)) return false;
    pending_.reset(); applied_.reset();
    return true;
  }
  Ticket issue(Time now, const Context &c, const Limits &limits, Time commissioning_until=0,
               bool physical_zero_entry=false) {
    if (!tick(now,c,limits) || !limits.valid()) return {};
    return guard_.issue(now,c,commissioning_until,physical_zero_entry);
  }
  bool accept(Time now, const Context &c, const Limits &limits, const Envelope &envelope) {
    if (!tick(now,c,limits) || pending_ || !envelope.intent.valid(limits)) return false;
    if (!guard_.accept(now,c,envelope.request)) return false;
    pending_=envelope; // the immutable accepted mock intent
    return true;
  }
  bool before_send(Time now, const Context &c, const Limits &limits, const Envelope &envelope) {
    if (!tick(now,c,limits) || !pending_) return false;
    if (!(pending_->request.ticket==envelope.request.ticket)) return false;
    if (!(*pending_==envelope)) { stop(); return false; }
    return guard_.before_send(now,c,envelope.request.ticket);
  }
  bool event(Time now, const Context &c, const Limits &limits,
             const Ticket &ticket, Id sequence, Event event) {
    if (!tick(now,c,limits) || !pending_ || !(pending_->request.ticket==ticket)
        || pending_->request.sequence!=sequence) return false;
    if (!guard_.event(now,c,ticket,event)) {
      if (guard_.state()==State::FaultLocked) clear();
      return false;
    }
    if (guard_.state()==State::Active) {
      applied_=pending_->intent; // mock effect completed, not a physical value
      pending_.reset();
    }
    return true;
  }
  bool tick(Time now, const Context &c, const Limits &limits) {
    if (!guard_.tick(now,c)) { clear(); return false; }
    // A lower current ceiling invalidates even the *old* active mock
    // envelope during renewal; a lower pending cap cannot be bypassed.
    if ((pending_ && !pending_->intent.valid(limits))
        || (applied_ && !applied_->valid(limits))) {
      stop(); return false;
    }
    return true;
  }
  void stop() { guard_.stop(); clear(); }
 private:
  void clear() { pending_.reset(); applied_.reset(); }
  Guard guard_;
  std::optional<Envelope> pending_;
  std::optional<Intent> applied_;
};
} // namespace ems_remote_fixture
