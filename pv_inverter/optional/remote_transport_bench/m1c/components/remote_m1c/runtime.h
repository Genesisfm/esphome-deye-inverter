// M1c host-only experiment. No production config, API or real slave.
#pragma once
#ifndef USE_HOST
#error "M1c fence runtime is an isolated host experiment"
#endif
#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "ems_remote_transport_bench.h"
#include <chrono>
#include <memory>

namespace ems_m1c {
using namespace ems_remote_fixture;
using Hub=esphome::modbus::ModbusClientHub;
using Device=esphome::modbus::ModbusClientDevice;
inline Time now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
class Source final : public LocalSource {
 public:
  LocalView view{};
  LocalView sample() override {view.now=now();return view;}
};
class Probe final : public Device {
 public:
  explicit Probe(Hub *hub):Device(hub,126){}
  unsigned sent=0,ack=0,missed=0;
  std::array<uint8_t,16> response{};
  size_t count=0;
  void on_sent(uint8_t,std::span<const uint8_t>) override {++sent;}
  bool on_no_response(uint8_t,std::span<const uint8_t>) override {++missed;return false;}
  void on_response(uint8_t,std::span<const uint8_t>,std::span<const uint8_t> r) override {
    ++ack;count=std::min(response.size(),r.size());std::copy_n(r.begin(),count,response.begin());
  }
  bool read(uint16_t reg) {
    const uint8_t p[]={3,uint8_t(reg>>8),uint8_t(reg),0,1};return queue_pdu(p);
  }
  bool write16(uint16_t reg,uint16_t val) {
    const uint8_t p[]={16,uint8_t(reg>>8),uint8_t(reg),0,1,2,uint8_t(val>>8),uint8_t(val)};
    return queue_pdu(p);
  }
  bool write6(uint16_t reg,uint16_t val) {
    const uint8_t p[]={6,uint8_t(reg>>8),uint8_t(reg),uint8_t(val>>8),uint8_t(val)};
    return queue_pdu(p);
  }
  bool has_read(uint16_t v) const {
    return count==4 && response[0]==3 && response[1]==2 &&
      response[2]==uint8_t(v>>8) && response[3]==uint8_t(v);
  }
};
class Runtime final : public esphome::Component {
 public:
  void set_hub(Hub *hub){hub_=hub;}
  float get_setup_priority() const override{return esphome::setup_priority::LATE;}
  void setup() override {
    // Synthetic 1200ms response horizon intentionally much larger than the
    // test first-byte timeout. No inference about actual Deye timing.
    if (!hub_->enable_bench_response_fence(1200)) {fail("enable synthetic fence");return;}
    remote_=std::make_unique<BenchRemoteDevice>(hub_,source_,42,true);
    old_=std::make_unique<Probe>(hub_);
    legacy_=std::make_unique<Probe>(hub_);
    auto &v=source_.view;const Time t=now();
    v.context.scope={9,1,41,{1,2,3,4,5}};
    v.context.authorized=v.context.checks_ok=v.context.local_ok=v.context.owner_clear=true;
    v.context.native_baseline=v.context.transport_drained=true;v.context.mode=Mode::Native;
    // All values are synthetic exclusively for PTY. Actual admission remains absent.
    v.context.policy_until=v.context.observations_until=v.safe_until=t+20000;
    v.limits={900,20,90};v.timing_proven=v.correlation_proven=true;v.bounded_completion_ms=50;
  }
  void loop() override {
    if (failed_ || done_)return;
    if (now()>=source_.view.safe_until)return fail("test deadline");
    switch(step_) {
      case 0: {
        if (!remote_->confirm_native(true))return fail("native");
        auto ticket=remote_->issue();
        if (!ticket.valid()||!remote_->submit({{ticket,1},{1000,800,300,15,20,85}}))return fail("submit");
        // Old F7/F8 pre-wire grant must still be invalidated while ready.
        source_.view.context.scope.revisions[2]++;
        if (!legacy_->read(10))return fail("read 10");
        ++step_;break;
      }
      case 1:
        if (!legacy_->ack)break;
        if (remote_->state()!=State::FaultLocked||!legacy_->has_read(0x1234))return fail("stale grant/native");
        if (!old_->read(12))return fail("old read");
        ++step_;break;
      case 2:
        if (old_->missed<1)break;
        if (old_->sent!=1 || !hub_->bench_fault_epoch() || !legacy_->read(13))return fail("FC03 timeout");
        ++step_;break;
      case 3:
        if (legacy_->ack<2)break;
        if (old_->ack || !legacy_->has_read(0x2222))return fail("late FC03 falsely accepted");
        ESP_LOGI("m1c","WITHIN BOUND FC03: only new response delivered");
        if (!old_->write16(14,1))return fail("old FC16");
        ++step_;break;
      case 4:
        if (old_->missed<2)break;
        if (old_->sent!=2||!legacy_->write16(14,2))return fail("FC16 timeout/retry");
        ++step_;break;
      case 5:
        if (legacy_->ack<3)break;
        if (old_->ack||legacy_->count!=5||legacy_->response[0]!=16||
            legacy_->response[2]!=14||legacy_->response[4]!=1)return fail("FC16");
        ESP_LOGI("m1c","WITHIN BOUND FC16: old ACK discarded while no newer request outstanding");
        if (!old_->write6(15,3))return fail("old FC06");
        ++step_;break;
      case 6:
        if (old_->missed<3)break;
        if (old_->sent!=3||old_->ack||!legacy_->read(16))return fail("wrong FC06 echo/retry");
        ++step_;break;
      case 7:
        if (legacy_->ack<4)break;
        if (!legacy_->has_read(0x3333))return fail("legacy recovery");
        ESP_LOGI("m1c","WRONG FC06 ECHO: rejected, fresh read preserved");
        if (!old_->read(19))return fail("in-flight cancel read");
        ++step_;break;
      case 8:
        if (old_->sent<4)break;
        old_->clear_tx_queue_for_device();
        if (!legacy_->read(20))return fail("legacy after silent cancel");
        ++step_;break;
      case 9:
        if (legacy_->ack<5)break;
        if (old_->ack||old_->missed!=3||!legacy_->has_read(0x4444))
          return fail("silent cancel fence/recovery");
        ESP_LOGI("m1c","IN-FLIGHT CANCEL: late shell response did not release drain early");
        if (!old_->read(17))return fail("old FC03 outside bound");
        ++step_;break;
      case 10:
        if (old_->missed<4)break;
        if (old_->sent!=5||!legacy_->read(18))return fail("timeout out-of-bound");
        ++step_;break;
      case 11:
        if (legacy_->ack<6)break;
        // Deliberately violate the declared hard bound: same-shape late
        // reply after newer request cannot be identified, even with fence.
        if (!legacy_->has_read(0x7777))return fail("negative proof absent");
        ESP_LOGI("m1c","OUT OF BOUND FC03: ambiguity remains if bound assumption violated");
        ESP_LOGI("m1c","M1C PTY PASS (conditional fence, G1 remains NO-GO)");
        done_=true;break;
    }
  }
 private:
  Hub *hub_{nullptr};
  Source source_{};
  std::unique_ptr<BenchRemoteDevice> remote_;
  std::unique_ptr<Probe> old_,legacy_;
  unsigned step_{0};
  bool failed_{false},done_{false};
  void fail(const char *why){failed_=true;ESP_LOGE("m1c","M1C PTY FAIL: %s",why);}
};
} // namespace ems_m1c
