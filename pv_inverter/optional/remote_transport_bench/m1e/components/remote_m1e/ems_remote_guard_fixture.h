// Offline-only Remote Mode admission model for EMS #388/F7A.
// No ESPHome include, bus access, payloads, timers, persistence or actuator.
// All decisions and physical observations below are synthetic until F8/F9.
#pragma once
#include <array>
#include <cstdint>
#include <limits>

namespace ems_remote_fixture {
using Time = std::uint64_t; // receiver monotonic milliseconds, NOT raw millis()
using Id = std::uint64_t;
struct Scope {
  Id owner{}, generation{}, session{};
  std::array<Id,5> revisions{};
  bool operator==(const Scope &r) const {
    return owner==r.owner && generation==r.generation &&
           session==r.session && revisions==r.revisions;
  }
  bool valid() const { return owner && generation && session; }
};
enum class Mode { Unknown, Native, Remote };
struct Context {
  Scope scope{};
  // The trusted adapter must supply the *current* authorized scope and bounded
  // deadlines in receiver time. A client/heartbeat cannot supply these booleans.
  bool authorized{}, checks_ok{}, local_ok{}, owner_clear{};
  bool native_baseline{}, transport_drained{};
  Mode mode{Mode::Unknown};
  Time policy_until{}, observations_until{};
  bool fresh(Time now) const {
    return authorized && checks_ok && local_ok && owner_clear && scope.valid()
      && mode!=Mode::Unknown && now<policy_until && now<observations_until;
  }
};
struct Ticket {
  Id boot{}, challenge{};
  Scope scope{};
  Time deadline{}; // receiver-issued; never a new TTL at receipt
  bool operator==(const Ticket &r) const {
    return boot==r.boot && challenge==r.challenge && scope==r.scope
      && deadline==r.deadline;
  }
  bool valid() const { return boot && challenge; }
};
struct Request { Ticket ticket{}; Id sequence{}; };
enum class State { Disabled, BootLocked, Native, Challenged, Queued,
                   ReadyToSend, Sent, Acked, RawVerified, Active, FaultLocked };
enum class Event { Sent, Ack, RawMatch, EffectMatch, NotSent, Timeout,
                   Error, CustomResponse, RawMismatch, EffectMismatch };

class Guard {
 public:
  // Unique, non-reused boot identity must be supplied by future receiver.
  explicit Guard(Id boot, bool simulation_enabled=false)
      : boot_(boot), state_(simulation_enabled && boot ? State::BootLocked
                                                       : State::Disabled),
        may_be_remote_(state_==State::BootLocked) {}
  State state() const { return state_; }
  // An unresolved physical state, never a command to set a register.
  bool needs_native_review() const { return may_be_remote_; }
  // Enforced by architecture as well: no implementation can send from F7A.
  static constexpr bool has_hardware_route = false;

  bool confirm_native(Time now, const Context &c, bool explicit_recovery) {
    if (!clock(now) || state_==State::Disabled || !explicit_recovery ||
        (state_!=State::BootLocked && state_!=State::FaultLocked) ||
        !c.local_ok || !c.owner_clear || !c.native_baseline ||
        !c.transport_drained || c.mode!=Mode::Native ||
        now>=c.observations_until) return false;
    // The calling fixture models a separately verified native physical
    // baseline AND drained transport; this is not inferred from one ACK.
    may_be_remote_=false;
    active_until_=0;
    ticket_={};
    sequence_=0;
    state_=State::Native;
    return true;
  }

  // Normally the current observation also bounds the ticket. An explicit
  // zero-only commissioning caller may choose a separate immutable maximum
  // transaction deadline, while every guard event still requires c.fresh().
  Ticket issue(Time now, const Context &c, Time commissioning_until=0,
               bool physical_zero_entry=false) {
    if (!tick(now,c) || (state_!=State::Native && state_!=State::Active))
      return {};
    // The caller supplies the bounded physical entry deadline, never a
    // refreshed ticket. The explicit physical commissioning path is only
    // eligible from Native, never renewal. All other callers keep 12 s.
    const Time max_commissioning_ms=physical_zero_entry?240000:12000;
    if (!c.fresh(now) || (physical_zero_entry &&
        (!commissioning_until || state_!=State::Native)) || (commissioning_until &&
        (commissioning_until<=now || commissioning_until-now>max_commissioning_ms))) return {};
    const Time bound=commissioning_until?commissioning_until:c.observations_until;
    const bool renewing=state_==State::Active;
    if (renewing) {
      // F7A intentionally holds one already-authorized revision scope.
      // Changed scope must exit and be separately reauthorized.
      if (!(scope_==c.scope) || c.mode!=Mode::Remote) return {};
    } else {
      if (c.mode!=Mode::Native || !c.native_baseline || !c.transport_drained) {
        may_be_remote_=true; fault(); return {};
      }
      if (c.scope.generation<=generation_floor_) return {};
      scope_=c.scope;
      generation_floor_=scope_.generation;
      sequence_=0;
    }
    if (challenge_==std::numeric_limits<Id>::max()) {
      fault(); return {};
    }
    ticket_={boot_,++challenge_,scope_,
             c.policy_until<bound ? c.policy_until : bound};
    state_=State::Challenged;
    return ticket_;
  }

  bool accept(Time now, const Context &c, const Request &request) {
    if (!tick(now,c) || state_!=State::Challenged ||
        !(request.ticket==ticket_) || !request.sequence ||
        request.sequence<=sequence_) return false;
    sequence_=request.sequence;
    state_=State::Queued;
    // Even queued work is treated as potentially reaching the bus until
    // verified drained. Nothing in this fixture actually enqueues a frame.
    may_be_remote_=true;
    return true;
  }

  bool before_send(Time now, const Context &c, const Ticket &t) {
    if (!tick(now,c) || state_!=State::Queued || !(ticket_==t)) return false;
    state_=State::ReadyToSend;
    return true; // mock eligibility only, not a transport authorization
  }

  bool event(Time now, const Context &c, const Ticket &t, Event event) {
    if (!tick(now,c) || !t.valid() || !(ticket_==t) ||
        state_==State::Native || state_==State::Active ||
        state_==State::Challenged) return false; // old/duplicate callback
    switch (event) {
      case Event::Sent:
        if (state_==State::ReadyToSend) { state_=State::Sent; return true; }
        break;
      case Event::Ack:
        if (state_==State::Sent) { state_=State::Acked; return true; }
        break;
      case Event::RawMatch:
        if (state_==State::Acked && c.mode==Mode::Remote) {
          state_=State::RawVerified; return true;
        }
        break;
      case Event::EffectMatch:
        if (state_==State::RawVerified && c.mode==Mode::Remote) {
          // A fresh raw read and a physical-effect observation are distinct
          // mock inputs. Neither an API ACK nor a stale value proves effect.
          active_until_=ticket_.deadline;
          ticket_={};
          state_=State::Active;
          return true;
        }
        break;
      default: break; // all negative transport/verification outcomes latch
    }
    fault();
    return false;
  }

  bool tick(Time now, const Context &c) {
    if (!clock(now) || state_==State::Disabled || state_==State::BootLocked ||
        state_==State::FaultLocked) return false;
    if (state_==State::Native) return true; // no effect on existing A
    if (!c.fresh(now) || !(c.scope==scope_) ||
        (active_until_ && now>=active_until_) ||
        (ticket_.valid() && now>=ticket_.deadline)) {
      fault(); return false;
    }
    // Before initial dispatch require known native baseline; while renewing,
    // require the already verified Remote mode. In-flight initial activation
    // can report either known mode until the correlated raw verification.
    if (active_until_) {
      if (c.mode!=Mode::Remote) { fault(); return false; }
    } else if (state_==State::Challenged || state_==State::Queued ||
               state_==State::ReadyToSend) {
      if (c.mode!=Mode::Native || !c.native_baseline) {
        fault(); return false;
      }
    }
    return true;
  }

  void stop() { if (state_!=State::Disabled) fault(); }
 private:
  bool clock(Time now) {
    if (seen_time_ && now<last_time_) {
      fault(); return false; // do not rebase on a clock regression
    }
    last_time_=now; seen_time_=true; return true;
  }
  void fault() {
    if (state_==State::Disabled) return;
    state_=State::FaultLocked;
    may_be_remote_=true;
    ticket_={};
    active_until_=0;
    // Preserve generation floor and unresolved physical status across faults.
  }
  Id boot_{}, generation_floor_{}, sequence_{}, challenge_{};
  State state_;
  Scope scope_{};
  Ticket ticket_{};
  Time active_until_{}, last_time_{};
  bool seen_time_{}, may_be_remote_{};
};
} // namespace ems_remote_fixture
