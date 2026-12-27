// M1 candidate adapter: intentionally bench-only and absent from every YAML.
// Real ModbusClientDevice interface requires the pinned M1 hub patch.
// No Deye register encoder, HA service, production permission or implicit recovery.
#pragma once
#ifndef EMS_REMOTE_TRANSPORT_BENCH
#error "Remote transport is only available to the isolated test build"
#endif
#include "ems_remote_envelope_fixture.h"
#include "esphome/components/modbus/modbus.h"
#include <algorithm>
#include <array>
#include <span>

namespace ems_remote_fixture {
struct LocalView {
  Time now{}; // monotonic ms, sampled at the receiver (esp_timer_get_time / 1000 on ESP)
  Context context{};
  Limits limits{};
  // Absolute safe receiver deadline and worst-case total TX through autonomous
  // return to safe state, including watchdog, scheduling, physical response and margins.
  Time safe_until{}, bounded_completion_ms{};
  bool timing_proven{};
  // Bench input only: true if an independent bus observer can exclude stale replies.
  bool correlation_proven{};
};
class LocalSource {
 public:
  virtual ~LocalSource() = default;
  virtual LocalView sample() = 0; // nonblocking, same loop thread, not supplied by API caller
};

class BenchRemoteDevice final : private esphome::modbus::ModbusClientDevice {
 public:
  using Base = esphome::modbus::ModbusClientDevice;
  static constexpr uint8_t bench_address = 126; // dummy slave only, NOT Deye
  explicit BenchRemoteDevice(esphome::modbus::ModbusClientHub *hub, LocalSource &source,
                             Id boot, bool simulation_enabled=false)
      : Base(hub, bench_address), source_(source), envelope_(boot, simulation_enabled) {}
  State state() const { return envelope_.state(); }
  bool confirm_native(bool explicit_recovery) {
    auto v=source_.sample();
    if (!v.correlation_proven || !v.context.transport_drained) return false;
    if (!envelope_.confirm_native(v.now,v.context,explicit_recovery)) return false;
    queued_.reset(); applied_until_=0; uncertain_=false;
    return true;
  }
  Ticket issue() {
    auto v=source_.sample();
    if (uncertain_ || queued_ || !v.correlation_proven || !v.timing_proven) return {};
    return envelope_.issue(v.now,v.context,v.limits);
  }
  // Test-only fixed PDU for a dummy slave/register, never an inverter write map.
  bool submit(const Envelope &intent) {
    auto v=source_.sample();
    if (uncertain_ || queued_ || !v.correlation_proven || !v.timing_proven ||
        !envelope_.accept(v.now,v.context,v.limits,intent)) return false;
    queued_=intent;
    if (!Base::queue_pdu(pdu_)) {
      latch(); return false;
    }
    return true;
  }
  void revoke() { latch(); }
  void tick() {
    auto v=source_.sample();
    if (!envelope_.tick(v.now,v.context,v.limits) || !v.correlation_proven ||
        !v.timing_proven || (applied_until_ && !fits(v,applied_until_,0))) {
      if (queued_ || applied_until_) latch();
    }
  }
  // These are independent bench observation events, not API/HA optimism, and
  // cannot succeed without the receiver's current correlation evidence.
  bool observe(const Ticket &ticket, Id sequence, Event e) {
    auto v=source_.sample();
    if (e!=Event::RawMatch && e!=Event::EffectMatch) return false;
    if (uncertain_ || !queued_ || !v.correlation_proven ||
        !(queued_->request.ticket==ticket) || queued_->request.sequence!=sequence)
      return false;
    if (!envelope_.event(v.now,v.context,v.limits,ticket,sequence,e)) {
      latch(); return false;
    }
    if (envelope_.state()==State::Active) {
      applied_until_=ticket.deadline; queued_.reset();
    }
    return true;
  }
 private:
  static bool matches(uint8_t address, std::span<const uint8_t> pdu) {
    return address==bench_address && pdu.size()==pdu_.size() &&
      std::equal(pdu.begin(),pdu.end(),pdu_.begin());
  }
  bool fits(const LocalView &v, Time deadline, uint64_t wire_us) const {
    // All terms are receiver absolute times. Strict inequality and subtraction
    // avoid overflow; rounded-up physical wire minimum must fit the supplied bound.
    Time until=std::min({deadline,v.safe_until,v.context.policy_until,v.context.observations_until});
    if (applied_until_) until=std::min(until,applied_until_);
    const Time wire_ms=wire_us/1000+(wire_us%1000!=0);
    return v.timing_proven && v.bounded_completion_ms>wire_ms &&
      v.now<until && v.bounded_completion_ms<until-v.now;
  }
  bool authorize_before_wire(uint8_t address, std::span<const uint8_t> pdu,
                             uint64_t wire_us) override {
    auto v=source_.sample();
    // No queue mutation/cancel in this hook: denied entry retired by hub.
    if (uncertain_ || !queued_ || !matches(address,pdu) || !v.correlation_proven ||
        !fits(v,queued_->request.ticket.deadline,wire_us) ||
        !envelope_.before_send(v.now,v.context,v.limits,*queued_)) {
      envelope_.stop(); uncertain_=true; return false;
    }
    return true;
  }
  void on_sent(uint8_t address, std::span<const uint8_t> request) override {
    if (!matches(address,request) || !event(Event::Sent)) latch();
  }
  void on_response(uint8_t address, std::span<const uint8_t> request,
                   std::span<const uint8_t> response) override {
    // Dummy FC06 only: ACK must echo the actual request. NOT raw verification.
    if (!matches(address,request) || !matches(address,response) || !event(Event::Ack)) latch();
  }
  void on_not_sent(uint8_t, std::span<const uint8_t>) override { latch(); }
  bool on_no_response(uint8_t, std::span<const uint8_t>) override { latch(); return false; }
  void on_error(uint8_t, std::span<const uint8_t>, esphome::modbus::ExceptionCode) override { latch(); }
  bool event(Event event) {
    auto v=source_.sample();
    return !uncertain_ && queued_ && v.correlation_proven &&
      envelope_.event(v.now,v.context,v.limits,queued_->request.ticket,queued_->request.sequence,event);
  }
  void latch() {
    envelope_.stop(); queued_.reset(); uncertain_=true;
    Base::clear_tx_queue_for_device(); // silent, no callback as cancellation evidence
  }
  LocalSource &source_;
  EnvelopeFixture envelope_;
  std::optional<Envelope> queued_;
  Time applied_until_{};
  bool uncertain_{};
  inline static constexpr std::array<uint8_t,5> pdu_{6,0,1,0,1}; // dummy-only
};
} // namespace ems_remote_fixture
