// M1b isolated compile and POSIX PTY tests. No production include or API.
#pragma once
#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "ems_remote_transport_bench.h"
#include <memory>
#ifdef USE_ESP32
#include <esp_timer.h>
#include <esp_random.h>
#else
#include <chrono>
#endif

namespace ems_m1b {
using namespace ems_remote_fixture;
using Hub = esphome::modbus::ModbusClientHub;
using Device = esphome::modbus::ModbusClientDevice;
inline Time receiver_time() {
#ifdef USE_ESP32
  return static_cast<Time>(esp_timer_get_time()) / 1000;
#else
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
class Source final : public LocalSource {
 public:
  LocalView view{};
  LocalView sample() override {view.now=receiver_time(); return view;}
};

#ifdef USE_HOST
class Probe final : public Device {
 public:
  Probe(Hub *hub):Device(hub,126){}
  bool allow=true;
  unsigned sent=0, ack=0, missed=0, denied=0;
  std::array<uint8_t,16> response{};
  size_t count=0;
  bool authorize_before_wire(uint8_t, std::span<const uint8_t>, uint64_t) override {return allow;}
  void on_sent(uint8_t,std::span<const uint8_t>) override {++sent;}
  void on_not_sent(uint8_t,std::span<const uint8_t>) override {++denied;}
  bool on_no_response(uint8_t,std::span<const uint8_t>) override {++missed;return false;}
  void on_response(uint8_t,std::span<const uint8_t>,std::span<const uint8_t> r) override {
    ++ack;count=std::min(response.size(),r.size());std::copy_n(r.begin(),count,response.begin());
  }
  bool read(uint16_t reg) {
    const uint8_t pdu[]={3,uint8_t(reg>>8),uint8_t(reg),0,1};return queue_pdu(pdu);
  }
  bool write16(uint16_t reg,uint16_t val) {
    const uint8_t pdu[]={16,uint8_t(reg>>8),uint8_t(reg),0,1,2,uint8_t(val>>8),uint8_t(val)};
    return queue_pdu(pdu);
  }
};
#endif

class Runtime final : public esphome::Component {
 public:
  void set_hub(Hub *hub){hub_=hub;}
  float get_setup_priority() const override {return esphome::setup_priority::LATE;}
  void setup() override {
#ifdef USE_ESP32
    // Compile-only receiver clock and boot identity. No admission or writes.
    const Id boot=(Id(esp_random())<<32)|esp_random();
    remote_=std::make_unique<BenchRemoteDevice>(hub_,source_,boot,false);
    ESP_LOGI("m1b","ESP32 compile-only remote state=%d",int(remote_->state()));
#elif defined(USE_HOST)
    remote_=std::make_unique<BenchRemoteDevice>(hub_,source_,42,true);
    old_=std::make_unique<Probe>(hub_);
    legacy_=std::make_unique<Probe>(hub_);
    const Time t=receiver_time();
    auto &v=source_.view;
    v.context.scope={9,1,41,{1,2,3,4,5}};
    v.context.authorized=v.context.checks_ok=v.context.local_ok=v.context.owner_clear=true;
    v.context.native_baseline=v.context.transport_drained=true;v.context.mode=Mode::Native;
    v.context.policy_until=v.context.observations_until=v.safe_until=t+15000;
    v.limits={900,20,90};v.timing_proven=v.correlation_proven=true;v.bounded_completion_ms=50;
    // Synthetic local inputs exclusively for PTY, never a production limit model.
#endif
  }
  void loop() override {
#ifdef USE_HOST
    if (failed_ || done_) return;
    if (receiver_time()>=source_.view.safe_until) {fail("test deadline");return;}
    switch(step_) {
      case 0: {
        if (!remote_->confirm_native(true)) return fail("initial native evidence");
        auto ticket=remote_->issue();
        if (!ticket.valid() || !remote_->submit({{ticket,1},{1000,800,300,15,20,85}}))return fail("submit");
        // Expire the semantic revision AFTER queue acceptance, BEFORE actual UART.
        source_.view.context.scope.revisions[2]++;
        if (!legacy_->read(10))return fail("legacy read");
        ++step_;break;
      }
      case 1:
        if (legacy_->ack==0)break;
        if (remote_->state()!=State::FaultLocked || legacy_->count!=4 ||
            legacy_->response[2]!=0x12 || legacy_->response[3]!=0x34)return fail("denial/native read");
        if (!old_->read(12))return fail("old FC03");
        ++step_;break;
      case 2:
        if (old_->missed==0)break;
        if (old_->sent!=1 || !legacy_->read(13))return fail("timeout or retry");
        ++step_;break;
      case 3:
        if (legacy_->ack<2)break;
        // A valid but delayed FC03 for reg12 was sent by PTY peer only
        // after reg13 request; it must demonstrate the ambiguity, not safety.
        if (legacy_->count!=4 || legacy_->response[2]!=0x11 ||
            legacy_->response[3]!=0x11)return fail("FC03 ambiguity not reproduced");
        ESP_LOGI("m1b","EXPECTED AMBIGUITY FC03: late reply accepted for different read");
        if (!old_->write16(14,1))return fail("old FC16");
        ++step_;break;
      case 4:
        if (old_->missed<2)break;
        if (old_->sent!=2 || !legacy_->write16(14,2))return fail("old FC16 retried");
        ++step_;break;
      case 5:
        if (legacy_->ack<3)break;
        if (legacy_->count!=5 || legacy_->response[0]!=16 || legacy_->response[2]!=14 ||
            legacy_->response[4]!=1)return fail("FC16 ambiguity not reproduced");
        ESP_LOGI("m1b","EXPECTED AMBIGUITY FC16: old ACK accepted for different value");
        ESP_LOGI("m1b","M1B PTY PASS (negative proof, G1 remains NO-GO)");
        done_=true;break;
    }
#endif
  }
 private:
  Hub *hub_{nullptr};
  Source source_{};
  std::unique_ptr<BenchRemoteDevice> remote_;
#ifdef USE_HOST
  std::unique_ptr<Probe> old_,legacy_;
  unsigned step_{0};bool failed_{false},done_{false};
  void fail(const char *why){failed_=true;ESP_LOGE("m1b","M1B PTY FAIL: %s",why);}
#endif
};
} // namespace ems_m1b
