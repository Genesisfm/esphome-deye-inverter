// Actual native API boundary. Only USE_HOST builds can construct the dummy
// Modbus backend. ESP32 trials require the optional fenced package and a local arm.
#pragma once
#include "esphome/core/component.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/components/json/json_util.h"
#include "ems_remote_envelope_fixture.h"
#include "p2_observation.h"
#include "p3_observation.h"
#ifdef EMS_M3B_FENCED_DRIVER
#include "m3b_driver.h"
#endif
#include <functional>
#include <memory>
#include <string>
#include <ctime>
#include <string_view>
#ifdef USE_HOST
#include "ems_remote_transport_bench.h"
#include <random>
#include <cstdlib>
#else
#include <esp_random.h>
#ifdef EMS_M3B_FENCED_DRIVER
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif
#endif

namespace ems_m1e {
using namespace ems_remote_fixture;
using Hub=esphome::modbus::ModbusClientHub;

// Canonical unsigned decimal identity; never parse via float, signed int32,
// c_str()/strtoull, locale or a client-provided TTL.
template<class S> bool decode_id(const S &text, Id &out, bool nonzero=true) {
  if (text.size()==0 || text.size()>20 || (text.size()>1 && text[0]=='0')) return false;
  Id v=0;
  for (size_t i=0;i<text.size();++i) {
    const char c=text[i];
    if (c<'0'||c>'9') return false;
    const Id digit=Id(c-'0');
    if (v>(UINT64_MAX-digit)/10) return false;
    v=v*10+digit;
  }
  if (nonzero && !v) return false;
  out=v;
  return true;
}
template<class S,class V> bool decode_scope(const S &owner,const S &generation,const S &session,
                                           const V &revisions,Scope &out) {
  if (revisions.size()!=5 || !decode_id(owner,out.owner) ||
      !decode_id(generation,out.generation) || !decode_id(session,out.session)) return false;
  for (size_t i=0;i<5;++i) if (!decode_id(revisions[i],out.revisions[i],false)) return false;
  return out.valid();
}
inline bool decode_intent(int32_t grid_mw,int32_t budget_mw,int32_t solar_mw,
                          int32_t charge_ma,int32_t ceiling_ma,int32_t soc_milli_pct,Intent &out) {
  // Native API int is int32. Units are semantic milli-units, NOT Modbus scale.
  if (grid_mw<=0 || budget_mw<=0 || budget_mw>grid_mw || solar_mw<0 ||
      charge_ma<=0 || ceiling_ma<charge_ma || soc_milli_pct<=0 || soc_milli_pct>100000) return false;
  out={grid_mw/1000.0,budget_mw/1000.0,solar_mw/1000.0,charge_ma/1000.0,
       ceiling_ma/1000.0,soc_milli_pct/1000.0};
  return true;
}
inline const char *state_name(State s) {
  switch(s) {
    case State::Disabled:return "DISABLED";
    case State::BootLocked:return "BOOT_LOCKED";
    case State::Native:return "NATIVE";
    case State::Challenged:return "CHALLENGED";
    case State::Queued:return "QUEUED";
    case State::ReadyToSend:return "READY_TO_SEND";
    case State::Sent:return "SENT";
    case State::Acked:return "ACKED";
    case State::RawVerified:return "RAW_VERIFIED";
    case State::Active:return "ACTIVE";
    case State::FaultLocked:return "FAULT_LOCKED";
  }
  return "UNKNOWN";
}
#ifdef USE_HOST
// Local dummy evidence exists exclusively on the isolated PTY host build.
// No configuration or API variable can create the same source on ESP32.
class Source final : public LocalSource {
 public:
  Hub *hub{};
  uint64_t epoch{};
  LocalView view{};
  LocalView sample() override {
    view.now=esphome::millis_64();
    if (hub->bench_fault_epoch()!=epoch) view.correlation_proven=false;
    return view;
  }
};
#endif

// Native read-only inputs from the existing watchdog/monitor/cap sensors.
using P2NativeInputs=ems_p2::NativeInputs;
class Runtime final : public esphome::Component {
 public:
  void set_hub(Hub *hub){ hub_=hub; }
  void set_local_evidence(std::function<void(JsonObject,bool)> cb){ local_evidence_=std::move(cb); }
#ifdef USE_HOST
  // Isolated native API/PTY integration uses the same packet decoder and
  // source selector as ESP32. No test heartbeat setter on a physical build.
  void host_p2_heartbeat(const std::string &value){host_p2_token_=value;}
  const std::string &host_p2_heartbeat() const {return host_p2_token_;}
#endif
#if !defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
  // Explicit optional commissioning package, never ordinary firmware.
  void set_p2_native_inputs(std::function<P2NativeInputs()> cb){p2_inputs_=std::move(cb);}
  bool p2_begin_preflight(bool explicit_exit=false,bool discharge=false) {
    using P=ems_m3b::Phase;
    // A duplicate button press must not mutate strategy, ARMED or CANCELLED.
    if (p2_armed_ || p2_cancelled_ || p2_preflight_.begun) return false;
    if (!candidate_ || !candidate_->available() || !p2_inputs_ ||
        candidate_->phase()!=P::Locked || !p2_transport_ready() ||
        (discharge && !candidate_->discharge_available())) {
      p2_arm_reason_="PROVIDER_OR_TRANSPORT_NOT_READY";return false;
    }
    // Read-only preflight requires clean transport and explicit HMI action.
    // Source/limits are validated atomically before ARM, not at the instant
    // these three non-actuating reads are queued.
    const auto t=esphome::millis_64();const auto n=p2_inputs_();
    if(const auto *block=p2_prearm_gate(n,t,discharge)) {
      if(!discharge || !ems_p3::preflight_waitable(block,p3_source_.present())) {
        p2_preflight_block_=block;p2_arm_reason_=block;return false;
      }
    }
    if(!p2_preflight_.begin(t,n.bus[0],discharge?20000:ems_p2::NativePreflight::timeout_ms)) return false;
    p3_mode_=discharge;
    p2_explicit_=explicit_exit; // immutable until a failed read-only batch is reset
    p2_preflight_block_="NONE";p2_arm_reason_="PREFLIGHT_READING";return true;
  }
  void p2_preflight_read(size_t i,uint16_t raw) {p2_preflight_.receive(i,raw);}
  void p2_preflight_fail(const char *reason) {
    if(p2_preflight_.active){p2_preflight_.stop();p2_arm_reason_=reason;}
  }
  bool p2_preflight_done() {
    using P=ems_m3b::Phase;
    if(!p2_preflight_.active) return true;
    const auto t=esphome::millis_64();
    if(t<p2_preflight_.started || t-p2_preflight_.started>=p2_preflight_.budget_ms) {
      p2_preflight_fail(p2_preflight_.mask==7?"PREFLIGHT_SOURCE_OR_LIMIT_TIMEOUT":
                                              "PREFLIGHT_TIMEOUT_OR_UNCORRELATED");
      return true;
    }
    if(p2_armed_ || p2_cancelled_ || !candidate_ || !candidate_->available() ||
       !p2_inputs_ || candidate_->phase()!=P::Locked || !p2_transport_ready()) {
      p2_preflight_fail("PROVIDER_OR_TRANSPORT_NOT_READY");return true;
    }
    const auto n=p2_inputs_();
    if(!p2_preflight_.ready(t,n.remote)) {
      p2_preflight_block_="PREFLIGHT_CORRELATION_WAIT";return false;
    }
    // The same three correlated reads stay valid for the fixed preflight
    // bound (10 s P2, 20 s P3 for two nominal JK reports). Arm once, in this very event-loop evaluation, only with
    // the current coherent source and complete local safety context.
    if(!fresh_word(n,0,t) || n.remote[0]!=0) {p2_preflight_fail("READ_1100_NATIVE_FIRST");return true;}
    if(!fresh_word(n,3,t) || n.remote[9]!=2) {p2_preflight_fail("READ_1105_POWER_MODE_FIRST");return true;}
    if(!fresh_word(n,6,t) || !n.remote[18] || n.remote[18]>1000) {p2_preflight_fail("READ_1110_SOC_FIRST");return true;}
    if(const auto *block=p2_prearm_gate(n,t,p3_mode_)) {
      p2_preflight_block_=block;
      p2_arm_reason_=p3_mode_?"P3_WAITING_FOR_MEASUREMENTS":"PREFLIGHT_WAIT_FOR_FULL_CURRENT_BASELINE";
      return false;
    }
    const Id session=(Id(esp_random())<<32)|Id(esp_random());
    if(!session) {p2_preflight_fail("PREFLIGHT_SESSION_UNAVAILABLE");return true;}
    if(!p2_preflight_.consume(t,n.remote,true)) return false;
    p2_scope_={boot_,1,session,{}};
    p2_soc_=uint16_t(n.remote[18]);
    p2_armed_=true;p2_arm_at_=t;p2_expiry_=t+(p3_mode_?300000:240000);p2_arm_reason_="ARMED";
    p2_preflight_block_="NONE";
    return true;
  }
  void p2_finish_preflight() {
    // wait_until may time out. Never consume a completed batch on a source
    // handover before the bounded condition has had a chance to arm.
    if(p2_preflight_.active) p2_preflight_fail(p2_preflight_.mask==7?
      "PREFLIGHT_SOURCE_OR_LIMIT_TIMEOUT":"PREFLIGHT_TIMEOUT_OR_UNCORRELATED");
  }
  void p2_reset_preflight() {
    // No reset of an accepted/issued command, armed session, cancellation,
    // uncertain transport or partial read-only batch. No queue clearing.
    if(!p2_preflight_.reset_completed(p2_reset_permitted())) {
      p2_reset_reason_="RESET_DENIED";return;
    }
    p3_mode_=p2_explicit_=false;p2_reset_reason_="RESET_DONE";p2_arm_reason_="NOT_ARMED";
    p2_preflight_block_="NONE";
  }
  template<class S> bool p2_begin_restart(const S &expected_boot,const S &expected_session) {
    Id boot{},session{};
    if(!p2_inputs_ || !decode_id(expected_boot,boot) || !decode_id(expected_session,session))
      return false;
    const auto now=esphome::millis_64();const auto n=p2_inputs_();
    return restart_.begin(now,n,boot_,p2_scope_.session,boot,session,p2_restart_permitted(n,now));
  }
  void p2_restart_read(uint16_t raw) {
    if(restart_.active && p2_inputs_)
      restart_.response(esphome::millis_64(),p2_inputs_(),raw);
  }
  void p2_restart_fail() {restart_.fail("RESTART_READ_FAILED");}
  void p2_confirm_native() {
    using P=ems_m3b::Phase;
    if(p3_mode_) {
      if(!p3_bound_ || !candidate_ || !p2_inputs_ || p2_native_at_ ||
         candidate_->phase()!=P::NativeObservation) return;
      const auto t=esphome::millis_64();
      const auto v=p3_sample(*p3_bound_);
      if(v.entry.current && v.entry.correlated && v.entry.context.native_baseline &&
         v.entry.context.local_ok && t>candidate_->discharge_native_read_at() &&
         p3_bound_->confirmation_fits(t)) p2_native_at_=t;
      return;
    }
    // Independent HMI confirmation after a verified native read.
    // No new write/refresh permission, no replay, no automatic inference.
    if (!candidate_ || !p2_inputs_ || p2_native_at_ ||
        candidate_->phase()!=P::ExpiryObservation ||
        (!candidate_->zero_effect_seen() && !candidate_->result().explicit_exit) || !candidate_->expiry_probe_read_at() ||
        candidate_->expiry_probe_mode()!=0) return;
    const auto t=esphome::millis_64();
    const auto n=p2_inputs_();const auto w=p2_.qualified_window(n.wall,t,n.heartbeat,false,false);
    if (t>=p2_expiry_ || !w || !native_ok(n) ||
        !fresh_word(n,0,t) || n.remote[0]!=0 ||
        n.remote[2]!=candidate_->result().request_id ||
        n.remote[1]-1+1000<candidate_->expiry_probe_read_at()) return;
    p2_native_at_=t;
  }
  void p2_cancel() {
    p2_cancelled_=true;p2_preflight_.stop();p2_arm_reason_="CANCELLED";
    if(candidate_ && candidate_->available()) candidate_->revoke();
  }
#endif
  float get_setup_priority() const override { return esphome::setup_priority::LATE; }
  void setup() override {
#ifdef USE_HOST
    std::random_device random;
    boot_=(Id(random())<<32)|Id(random());
    if (!boot_) return;
    source_.hub=hub_;
    // Slow and missing-reply scenarios use the deployed default-like
    // serial timing, not the fast isolated fixture's 300/30 ms settings.
    const char *test_timing=std::getenv("EMS_P2_EXPIRY_CASE");
    const bool slow_test=test_timing &&
      (std::string_view(test_timing)=="physical_slow" || std::string_view(test_timing)=="physical_timeout");
    if(slow_test) {hub_->set_send_wait_time(2000);hub_->set_turnaround_time(600);}
    if (!hub_->enable_bench_response_fence(slow_test?2000:1200)) return;
    source_.epoch=hub_->bench_fault_epoch();
    auto &v=source_.view;const auto t=esphome::millis_64();
    v.context.scope={9,1,41,{1,2,3,4,5}};
    v.context.authorized=v.context.checks_ok=v.context.local_ok=v.context.owner_clear=true;
    v.context.native_baseline=v.context.transport_drained=true;v.context.mode=Mode::Native;
    // All times/caps here are dummy PTY settings, not Deye policy.
    v.context.policy_until=v.context.observations_until=v.safe_until=t+(slow_test?180000:60000);
    v.limits={900,20,90};v.timing_proven=v.correlation_proven=true;v.bounded_completion_ms=50;
#ifdef EMS_M3B_FENCED_DRIVER
    // Isolated host only. Dummy PTY, synthetic bounds and physical events.
    const char *expiry_case=std::getenv("EMS_P2_EXPIRY_CASE");
    candidate_=std::make_unique<ems_m3b::Driver>(hub_,126,boot_,[this]{return candidate_evidence();},
                   expiry_case && (std::string_view(expiry_case)=="verified" ||
                     std::string_view(expiry_case).starts_with("physical")),
                   expiry_case && std::string_view(expiry_case).starts_with("physical"));
    if (!candidate_->confirm_native()) candidate_->revoke();
    if(std::getenv("EMS_P3_DISCHARGE_CASE"))
      candidate_->set_discharge_provider([this](const ems_m3b::DischargeRequest &r){return host_discharge_evidence(r);});
#else
    device_=std::make_unique<BenchRemoteDevice>(hub_,source_,boot_,true);
    if (!device_->confirm_native(true)) device_->revoke();
#endif
#else
    boot_=(Id(esp_random())<<32)|Id(esp_random());
    // No production route. The optional physical commissioning package
    // provides the read-only local sensors used by the one-shot trials.
#ifdef EMS_M3B_FENCED_DRIVER
    if(boot_ && p2_inputs_ && hub_->enable_p2_trial_response_fence()) {
      candidate_=std::make_unique<ems_m3b::Driver>(hub_,1,boot_,[this]{auto e=p2_sample();e.provider_reason=p2_sample_reason_;return e;},true,true);
      candidate_->set_discharge_provider([this](const ems_m3b::DischargeRequest &r){return p3_sample(r);});
    } else candidate_=std::make_unique<ems_m3b::Driver>(hub_,1,boot_);
#endif
#endif
  }
  void loop() override {
    // Buffer is local observation-only. Check its UTC catch-up at most 10 Hz.
    if(p2_.pending()) {
      const auto now=esphome::millis_64();
      if(now>=p2_next_check_) {
        p2_next_check_=now+100;
        if(const auto *reason=p2_.poll(int64_t(std::time(nullptr)),now)) {
          p2_reason_=reason;
          if(std::string_view(reason)=="ACCEPTED_AFTER_CLOCK_CATCHUP") ++p2_accepted_count_;
        }
      }
    }
#ifdef USE_HOST
#ifdef EMS_M3B_FENCED_DRIVER
    if (candidate_) candidate_->tick();
#else
    if (device_) device_->tick();
#endif
#elif defined(EMS_M3B_FENCED_DRIVER)
    if (candidate_) candidate_->tick();
    // Never reboot inside a parser callback. Wait for the matching monitor
    // publication and an idle wire, and recheck all local conditions.
    if(restart_.active && p2_inputs_) {
      const auto now=esphome::millis_64();const auto n=p2_inputs_();
      if(restart_.consume(now,n,p2_restart_permitted(n,now),hub_ && hub_->tx_buffer_empty()))
        esphome::App.safe_reboot();
    }
#endif
  }
  void observe_p2(const std::string &packet,int64_t wall) {
    ++p2_rx_count_; p2_packet_bytes_=packet.size(); p2_rx_wall_=wall;
    p2_capture_=0; p2_row_count_=0; p2_bad_row_=-1;
    // Keep diagnostics distinct from authority. Do not relax any age check.
    p2_reason_="WALL_INVALID";
    if(wall<=0) {p2_.invalidate();return;}
    p2_reason_="PACKET_SIZE";
    if(packet.size()>8192 || packet.size()<=3) {p2_.invalidate();return;}
    p2_reason_="PREFIX";
    if(!packet.starts_with("P2:")) {p2_.invalidate();return;}
    p2_reason_="JSON_PARSE";
    ems_p2::Frame frame{};
    bool parsed=esphome::json::parse_json(packet.substr(3),[&](JsonObject root) {
      p2_reason_="SCHEMA";
      if (!root["v"].is<int>() || root["v"].as<int>()!=1 ||
          !root["captured"].is<int64_t>() || !root["token"].is<const char*>()) return false;
      frame.token=root["token"].as<std::string>();
      frame.captured=root["captured"].as<int64_t>(); p2_capture_=frame.captured;
      auto rows=root["rows"].as<JsonArray>(); p2_row_count_=rows.size();
      p2_reason_="ROW_COUNT";
      if(rows.size()!=ems_p2::roles.size()) return false;
      p2_reason_="ROW_FORMAT";
      for(size_t i=0;i<ems_p2::roles.size();++i) {
        auto row=rows[i].as<JsonArray>(); const auto &role=ems_p2::roles[i];
        if(row.size()!=4 || row[0].as<std::string>()!=role.name) {p2_bad_row_=int(i);return false;}
        auto unit=row[3].as<std::string>();
        bool units=unit==role.unit || (std::string(role.unit)=="°C" && (unit=="C" || unit=="℃"));
        auto &s=frame.rows[i];
        s.valid=units && row[1].is<double>() && !row[1].is<bool>() && row[2].is<int64_t>();
        s.value=row[1].as<double>(); s.reported=row[2].as<int64_t>();
      }
      return true;
    });
    if(!parsed) {p2_.invalidate();return;}
    if(!ems_p2::token_valid(frame.token)) {p2_reason_="TOKEN";p2_.invalidate();return;}
    // Queue only an observation; never mark future UTC evidence as current.
    p2_reason_=p2_.offer(frame,wall,esphome::millis_64());
    if(std::string_view(p2_reason_)=="ACCEPTED") ++p2_accepted_count_;
  }
  void observe_p3(const std::string &packet,int64_t wall) {
    p3_source_reason_="P3_PACKET_INVALID";
    if(wall<=0 || packet.size()<=3 || packet.size()>4096 || !packet.starts_with("P3:")) {
      p3_source_.invalidate();return;
    }
    ems_p3::Frame frame{};
    const auto parsed=esphome::json::parse_json(packet.substr(3),[&](JsonObject root) {
      if(root["v"].is<int>() && root["v"].as<int>()==1) {
        p3_source_reason_="P3_MEETPAKKET_UPDATE_REQUIRED";return false;
      }
      if(!root["v"].is<int>() || root["v"].as<int>()!=2 ||
         !root["captured"].is<int64_t>() || !root["token"].is<const char*>()) return false;
      frame.token=root["token"].as<std::string>();frame.captured=root["captured"].as<int64_t>();
      auto rows=root["rows"].as<JsonArray>();
      if(rows.size()!=ems_p3::roles.size()) return false;
      for(size_t i=0;i<ems_p3::roles.size();++i) {
        const auto &role=ems_p3::roles[i];auto row=rows[i].as<JsonArray>();
        if(row.size()!=4 || row[0].as<std::string>()!=role.name ||
            !row[1].is<double>() || row[1].is<bool>() || !row[2].is<int64_t>()) return false;
        const auto unit=row[3].as<std::string>();auto value=row[1].as<double>();
        if(unit=="mV" && (i==1 || i==3)) value/=1000.;
        else if(unit=="kW" && i>=4) value*=1000.;
        else if(unit!=role.unit) return false;
        frame.rows[i]={value,row[2].as<int64_t>(),true};
      }
      return true;
    });
    if(!parsed) {p3_source_.invalidate();return;}
    if(p3_source_.offer(frame,wall,esphome::millis_64())) p3_source_reason_="P3_RECEIVED";
    else p3_source_reason_="P3_REJECTED_OR_DUPLICATE";
  }
  // Same event-loop source used by future trusted provider, not a JSON
  // round trip or an API-supplied authorization boolean.
  std::optional<ems_p2::SourceWindow> p2_source_window(int64_t wall,const std::string &heartbeat) const {
    return p2_.source_window(wall,esphome::millis_64(),heartbeat);
  }
  void append_p2(JsonObject root,int64_t wall,const std::string &heartbeat,bool detailed=false) {
    auto o=root["p2_observations"].to<JsonObject>();
    const auto now=esphome::millis_64();
    o["source"]="HA_EXISTING_HEARTBEAT_TRIGGER";
    o["hardware_control"]=false;
    o["authority_verified"]=false;
    o["received"]=p2_.present();
    o["waiting_for_clock"]=p2_.pending();
    o["rx_count"]=p2_rx_count_;
    o["accepted_count"]=p2_accepted_count_;
    o["last_reason"]=p2_reason_;
    o["last_packet_bytes"]=p2_packet_bytes_;
    o["last_rx_wall_s"]=p2_rx_wall_;
    o["last_capture_s"]=p2_capture_;
    o["receiver_wall_s"]=wall;
    o["last_row_count"]=p2_row_count_;
    o["last_bad_row"]=p2_bad_row_;
    const bool current=p2_.read_window(report_window_,wall,now,heartbeat);
    o["snapshot_complete_current"]=current;
    // Informational ordering/clock state; not a new authorization flag.
    o["source_handover"]=p2_.pending() || (p2_.present() && heartbeat!=p2_.frame().token);
    // Diagnostic-only upper bound. Never grants a driver ticket.
    if(current) o["source_window_until_ms"]=std::to_string(report_window_.valid_until_ms);
    if(!p2_.present()) return;
    o["captured_epoch_s"]=p2_.frame().captured;
    if(!detailed) return;
    auto rows=o["rows"].to<JsonObject>();
    for(size_t i=0;i<ems_p2::roles.size();++i) {
      const auto &role=ems_p2::roles[i]; const auto &s=p2_.frame().rows[i];
      auto row=rows[role.name].to<JsonObject>();
      auto age=p2_.age(i,wall,now);
      row["reported_epoch_s"]=s.reported;
      row["age_s"]=age;
      if(age>=0) row["value"]=s.value;
      row["source_valid"]=age>=0 && (role.kind==2 || age<30);
    }
  }
  // Keep the control response below the native API response boundary, even
  // if future diagnostic fields are added. Never return partial JSON/evidence.
  void bound_status(JsonObject root) {
    if (measureJson(root) <= 4096) return;
    root.clear();
    root["version"]=1;
    root["accepted"]=false;
    root["reason"]="STATUS_SIZE_LIMIT";
    root["boot"]=std::to_string(boot_);
    root["live_authorized"]=false;
    root["physical_native_verified"]=false;
    root["physical_effect_verified"]=false;
  }
  void status(JsonObject root) {
    reply(root,true,"STATUS");
    if (local_evidence_) {
      auto local=root["local_observations"].to<JsonObject>();
      local_evidence_(local,false);
    }
    bound_status(root);
  }
  void p2_diagnostics(JsonObject root) {
    root["version"]=1;
    root["accepted"]=true;
    root["reason"]="P2_DIAGNOSTICS";
#if !defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
    // Minimum unused stack on the calling task since boot. Diagnostic only.
    root["task_stack_low_water"]=uxTaskGetStackHighWaterMark(nullptr);
    root["loop_stack_configured"]=ESPHOME_LOOP_TASK_STACK_SIZE;
#endif
    root["boot"]=std::to_string(boot_);
    root["receiver_now_ms"]=std::to_string(esphome::millis_64());
    root["live_authorized"]=false;
    root["physical_native_verified"]=false;
    root["physical_effect_verified"]=false;
    if (local_evidence_) {
      auto local=root["local_observations"].to<JsonObject>();
      local_evidence_(local,true);
    }
    bound_status(root);
  }
  // Separate P3 API; no direction alias to the P2 or grid-charge actions.
  void discharge_status(JsonObject root) {
    reply(root,true,"STATUS");
#ifdef EMS_M3B_FENCED_DRIVER
    root["p3_provider"]=candidate_ && candidate_->discharge_available();
    if(candidate_ && candidate_->discharge_stop_reason())
      root["p3_stop_reason"]=candidate_->discharge_stop_reason();
    root["p3_zero_observed"]=candidate_ && candidate_->discharge_zero_seen();
    root["p3_applied_w"]=candidate_?candidate_->discharge_applied():0;
    root["p3_measured_w"]=candidate_?candidate_->discharge_measured():0.;
    root["p3_exit_read_at_ms"]=std::to_string(candidate_?candidate_->discharge_native_read_at():0);
    root["p3_exit_request"]=std::to_string(candidate_?candidate_->discharge_native_id():0);
    root["p3_effect_observed"]=candidate_ && candidate_->discharge_effect_seen();
    root["p3_native_observed"]=candidate_ && candidate_->discharge_native_seen();
    if(candidate_ && candidate_->discharge_request()) {
      const auto &r=*candidate_->discharge_request();
      root["p3_started_ms"]=std::to_string(r.started_ms);
      root["p3_stop_by_ms"]=std::to_string(r.stop_by_ms);
      root["p3_finish_by_ms"]=std::to_string(r.finish_by_ms);
    }
#else
    root["p3_provider"]=false;
#endif
#if !defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
    append_discharge_status(root);
#endif
    // Keep this separate from P2's 4096-byte status.
    bound_status(root);
  }
  template<class S,class V> void prepare_discharge(JsonObject root,const S &owner,const S &gen,
                                                   const S &session,const V &revisions) {
    Scope scope{};
    if(!decode_scope(owner,gen,session,revisions,scope)) return reply(root,false,"INVALID_SCOPE");
#if defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
    if(!candidate_ || !candidate_->discharge_available() || !(scope==source_.sample().context.scope))
      return reply(root,false,"P3_PROVIDER_NOT_QUALIFIED");
    const auto t=esphome::millis_64();
    // Only the isolated host provider creates this synthetic arm/budget.
    ems_m3b::DischargeRequest proposed{{{boot_,1,scope,t+30000},1},
        500000,80000,t,t+45000,t+60000};
    auto ticket=candidate_->issue_discharge(proposed);
    reply_ticket(root,ticket);
    if(ticket.valid()) {
      root["p3_started_ms"]=std::to_string(proposed.started_ms);
      root["p3_stop_by_ms"]=std::to_string(proposed.stop_by_ms);
      root["p3_finish_by_ms"]=std::to_string(proposed.finish_by_ms);
      root["requested_discharge_mw"]=proposed.requested_discharge_mw;
      root["target_soc_milli_pct"]=proposed.target_soc_milli_pct;
    }
#else
#ifdef EMS_M3B_FENCED_DRIVER
    const auto t=esphome::millis_64();
    if(!candidate_ || !candidate_->discharge_available() || !p3_mode_ || !p2_armed_ ||
       p2_cancelled_ || p2_issued_ || !ems_m3b::physical_arm_open(t,p2_arm_at_) ||
       scope.owner!=boot_ || scope.generation!=p2_scope_.generation || scope.session!=p2_scope_.session)
      return reply(root,false,"P3_ARM_OR_SCOPE_REQUIRED");
    p2_scope_=scope;
    p3_bound_=ems_m3b::DischargeRequest{{{boot_,1,scope,p2_arm_at_+120000},1},
      500000,uint32_t(p2_soc_)*100,p2_arm_at_,p2_arm_at_+200000,p2_expiry_};
    const auto ticket=candidate_->issue_discharge(*p3_bound_);
    if(!ticket.valid()) {
      p3_bound_.reset();
      return reply(root,false,p2_prepare_reason_="P3_EVIDENCE_NOT_READY");
    }
    p2_issued_=true;p2_prepare_reason_="TICKET_ISSUED";
    reply_ticket(root,ticket);
    root["p3_started_ms"]=std::to_string(p3_bound_->started_ms);
    root["p3_stop_by_ms"]=std::to_string(p3_bound_->stop_by_ms);
    root["p3_finish_by_ms"]=std::to_string(p3_bound_->finish_by_ms);
    root["requested_discharge_mw"]=p3_bound_->requested_discharge_mw;
    root["target_soc_milli_pct"]=p3_bound_->target_soc_milli_pct;
#else
    reply(root,false,"P3_PROVIDER_NOT_QUALIFIED");
#endif
#endif
  }
  template<class S,class V> void submit_discharge(JsonObject root,const S &boot,const S &challenge,
       const S &deadline,const S &sequence,const S &owner,const S &gen,const S &session,
       const V &revisions,int32_t discharge_mw,int32_t soc,const S &started,
       const S &stop_by,const S &finish_by,bool stop=false) {
#ifdef EMS_M3B_FENCED_DRIVER
    ems_m3b::DischargeRequest r{};auto &t=r.identity.ticket;
    if(!decode_id(boot,t.boot) || t.boot!=boot_ || !decode_id(challenge,t.challenge) ||
       !decode_id(deadline,t.deadline) || !decode_id(sequence,r.identity.sequence) ||
       !decode_scope(owner,gen,session,revisions,t.scope) || discharge_mw<=0 || soc<=0 ||
       !decode_id(started,r.started_ms,false) || !decode_id(stop_by,r.stop_by_ms) ||
       !decode_id(finish_by,r.finish_by_ms))
      return reply(root,false,"P3_INVALID_ENVELOPE");
    r.requested_discharge_mw=uint32_t(discharge_mw);r.target_soc_milli_pct=uint32_t(soc);
#ifndef USE_HOST
    if(!p3_mode_ || !p3_bound_ || !p3_bound_->matches(r) ||
       (!stop && (p2_cancelled_ || !ems_m3b::physical_arm_open(esphome::millis_64(),p2_arm_at_))))
      return reply(root,false,"P3_NOT_ADMITTED");
#endif
    if(!r.valid() || !candidate_ || !candidate_->discharge_available() ||
       !(stop?candidate_->stop_discharge(r):candidate_->submit_discharge(r)))
      return reply(root,false,"P3_NOT_ADMITTED");
    if(!stop) accepted_request_=r.identity;
    reply(root,true,stop?"STOP_REQUESTED":"QUEUED");
    root["sequence"]=std::to_string(r.identity.sequence);
    root["challenge"]=std::to_string(t.challenge);
#else
    reply(root,false,"P3_PROVIDER_NOT_QUALIFIED");
#endif
  }
  template<class S,class V> void prepare(JsonObject root,const S &owner,const S &gen,
                                       const S &session,const V &revisions,bool zero=false) {
    Scope scope{};
    if (!decode_scope(owner,gen,session,revisions,scope)) return reply(root,false,"INVALID_SCOPE");
#ifdef USE_HOST
    if (!zero && !(scope==source_.sample().context.scope)) return reply(root,false,"SCOPE_NOT_AUTHORIZED");
#ifdef EMS_M3B_FENCED_DRIVER
    auto ticket=candidate_?(zero?candidate_->issue_zero(scope):candidate_->issue()):Ticket{};
#else
    auto ticket=(!zero && device_)?device_->issue():Ticket{};
#endif
    reply_ticket(root,ticket);
#elif defined(EMS_M3B_FENCED_DRIVER)
    if (p3_mode_ || !zero || !candidate_ || !candidate_->available())
      return reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
    const auto now=esphome::millis_64();
    if (!p2_armed_ || p2_cancelled_ || p2_issued_ || !ems_m3b::physical_arm_open(now,p2_arm_at_) ||
        scope.owner!=p2_scope_.owner || scope.generation!=p2_scope_.generation ||
        scope.session!=p2_scope_.session)
      return reply(root,false,p2_prepare_reason_="P2_ARM_OR_SCOPE_REQUIRED");
    // Only the existing EMS owner supplies its five revisions. The receiver
    // independently supplies the one-time boot/session and all physical data.
    p2_issued_=true;
    p2_scope_=scope;
    auto ticket=candidate_->issue_zero(scope);
    p2_prepare_reason_=ticket.valid()?"TICKET_ISSUED":p2_sample_reason_;
    if(ticket.valid()) p2_bound_={ticket,1};
    reply_ticket(root,ticket);
#else
    reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
#endif
  }
  template<class S,class V> void submit(JsonObject root,const S &boot,const S &challenge,
       const S &deadline,const S &sequence,const S &owner,const S &gen,const S &session,
       const V &revisions,int32_t grid_mw,int32_t budget_mw,int32_t solar_mw,
       int32_t charge_ma,int32_t ceiling_ma,int32_t soc_milli_pct,bool zero=false) {
    Envelope e{};
    auto &t=e.request.ticket;
    if (!decode_id(boot,t.boot) || t.boot!=boot_ || !decode_id(challenge,t.challenge) ||
        !decode_id(deadline,t.deadline) || !decode_id(sequence,e.request.sequence) ||
        !decode_scope(owner,gen,session,revisions,t.scope))
      return reply(root,false,"INVALID_ENVELOPE");
    if (zero) {
      if (grid_mw || budget_mw || solar_mw || charge_ma || ceiling_ma ||
          soc_milli_pct<=0 || soc_milli_pct>100000) return reply(root,false,"INVALID_ENVELOPE");
      e.intent={0,0,0,0,0,soc_milli_pct/1000.0,true};
    } else if (!decode_intent(grid_mw,budget_mw,solar_mw,charge_ma,ceiling_ma,soc_milli_pct,e.intent))
      return reply(root,false,"INVALID_ENVELOPE");
#ifdef USE_HOST
#ifdef EMS_M3B_FENCED_DRIVER
    const auto old=candidate_request_;
    candidate_request_=e.request;
    if (!candidate_ || !(zero?candidate_->submit_zero(e):candidate_->submit(e))) {candidate_request_=old; return reply(root,false,"NOT_ADMITTED");}
#else
    if (zero || !device_ || !device_->submit(e)) return reply(root,false,"NOT_ADMITTED");
#endif
#elif defined(EMS_M3B_FENCED_DRIVER)
    if (p3_mode_ || !zero || !candidate_ || !candidate_->available())
      return reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
    // The local provider must already bind the exact durable owner request.
    // Unlike the dummy path, never seed provider evidence from the API.
    // The operator's one-shot ARM is only for admission, not for the
    // duration of the already accepted multiframe transaction.
    const auto now=esphome::millis_64();
    if (!p2_armed_ || !p2_issued_ || p2_cancelled_ || !ems_m3b::physical_arm_open(now,p2_arm_at_) ||
        uint32_t(soc_milli_pct)!=uint32_t(p2_soc_)*100 || !candidate_->submit_zero(e)) return reply(root,false,"NOT_ADMITTED");
#else
    return reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
#endif
    // Accepted means queued ONLY; status may later be ACKED.
    accepted_request_=e.request;
    reply(root,true,"QUEUED");
    root["sequence"]=std::to_string(e.request.sequence);
    root["challenge"]=std::to_string(t.challenge);
  }
  template<class S> void refresh_zero(JsonObject root,const S &boot,const S &challenge,const S &sequence) {
    Id b{},c{},n{};
    if (!decode_id(boot,b) || b!=boot_ || !decode_id(challenge,c) || !decode_id(sequence,n))
      return reply(root,false,"INVALID_ENVELOPE");
#if defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
    if (!candidate_ || candidate_request_.ticket.challenge!=c || candidate_request_.sequence!=n ||
        !candidate_->refresh_zero(candidate_request_)) return reply(root,false,"NOT_ADMITTED");
    reply(root,true,"QUEUED");
#elif defined(EMS_M3B_FENCED_DRIVER)
    // Initial physical P2a exercise must expire without any refresh.
    // The existing host-only P2b test remains available separately.
    return reply(root,false,"PHYSICAL_REFRESH_NOT_AUTHORIZED");
#else
    reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
#endif
  }
  template<class S> void revoke(JsonObject root,const S &boot) {
    Id val{};
    if (!decode_id(boot,val) || val!=boot_) return reply(root,false,"INVALID_BOOT");
#ifdef USE_HOST
#ifdef EMS_M3B_FENCED_DRIVER
    if (candidate_) candidate_->revoke();
#else
    if (device_) device_->revoke();
#endif
    reply(root,true,"REVOKED_LOCAL_ONLY");
#elif defined(EMS_M3B_FENCED_DRIVER)
    // Negative only, exact boot, local provider required. No positive API
    // admission or claim that the hardware is back in native mode.
    if (!candidate_ || !candidate_->available()) return reply(root,false,"NO_REMOTE_ROUTE");
    p2_cancel();
    reply(root,true,"REVOKED_LOCAL_ONLY");
#else
    reply(root,false,"NO_REMOTE_ROUTE");
#endif
  }
 private:
  void reply_ticket(JsonObject root,const Ticket &ticket) {
    if (!ticket.valid()) return reply(root,false,"NOT_ADMITTED");
    reply(root,true,"TICKET_ISSUED");
    root["challenge"]=std::to_string(ticket.challenge);
    root["deadline"]=std::to_string(ticket.deadline);
    root["owner"]=std::to_string(ticket.scope.owner);
    root["generation"]=std::to_string(ticket.scope.generation);
    root["session"]=std::to_string(ticket.scope.session);
    auto rev=root["revisions"].to<JsonArray>();
    for(auto val:ticket.scope.revisions) rev.add(std::to_string(val));
  }
  // Release the common response frame before allocating the P3 presentation frame.
  [[gnu::noinline]] void reply(JsonObject root,bool accepted,const char *reason) {
    root["version"]=1;
    root["p3_status_supported"]=true;
    root["accepted"]=accepted; // semantic response, transport success is not effect
    root["reason"]=reason;
    root["boot"]=std::to_string(boot_);
    root["receiver_now_ms"]=std::to_string(esphome::millis_64());
    root["live_authorized"]=false;
    root["physical_native_verified"]=false;
    root["physical_effect_verified"]=false;
#ifdef USE_HOST
    root["backend"]="DUMMY_PTY";
    root["synthetic"]=true;
#ifdef EMS_M3B_FENCED_DRIVER
    root["state"]=candidate_?candidate_phase(candidate_->phase()):"DISABLED";
    if(candidate_) root["host_handover_retire_count"]=candidate_->host_handover_retire_count();
#else
    root["state"]=device_?state_name(device_->state()):"DISABLED";
#endif
    root["bus_fault_epoch"]=std::to_string(hub_->bench_fault_epoch());

#else
    #ifdef EMS_M3B_FENCED_DRIVER
    root["backend"]="CANDIDATE_DRIVER_LOCKED";
    root["candidate_provider_installed"]=candidate_ && candidate_->available();
    if (candidate_ && candidate_->available()) {
      auto arm=root["p2_arm"].to<JsonObject>();
      const auto t=esphome::millis_64();
      arm["exit_strategy"]=p3_mode_?"DISCHARGE":p2_explicit_?"EXPLICIT":"WATCHDOG";
      arm["reason"]=p2_arm_reason_;
      arm["prepare_reason"]=p2_prepare_reason_;
      arm["preflight_mask"]=p2_preflight_.mask;
      arm["preflight_blocker"]=p2_preflight_block_;
      arm["reset_reason"]=p2_reset_reason_;
      arm["restart_supported"]=true;
      arm["restart_ready"]=false;
      arm["restart_reason"]=restart_.reason;
      arm["reset_available"]=p2_preflight_.begun && !p2_preflight_.active &&
                             p2_preflight_.mask==7 && p2_reset_permitted();
      auto readiness=arm["readiness"].to<JsonObject>();
      const auto n=p2_inputs_?p2_inputs_():P2NativeInputs{};
      const auto *ready_reason=p2_readiness_reason(n,t,false);
      readiness["ready"]=ready_reason==nullptr;
      readiness["reason"]=ready_reason?ready_reason:"READY";
      if(p2_inputs_) {
        arm["restart_ready"]=restart_.ready(n,p2_restart_permitted(n,t));
        readiness["cap108_a"]=n.cap108;readiness["cap109_a"]=n.cap109;readiness["cap128_a"]=n.cap128;
        readiness["bus_unpaired"]=std::to_string(n.bus[2]);
        readiness["bus_exceptions"]=std::to_string(n.bus[3]);
        readiness["bus_mismatch"]=std::to_string(n.bus[4]);
      }
      arm["armed"]=p2_armed_ && !p2_cancelled_ && !p2_issued_ && ems_m3b::physical_arm_open(t,p2_arm_at_);
      arm["owner"]=std::to_string(p2_scope_.owner);
      arm["generation"]=std::to_string(p2_scope_.generation);
      arm["session"]=std::to_string(p2_scope_.session);
      arm["target_soc_milli_pct"]=uint32_t(p2_soc_)*100;
      arm["remaining_ms"]=std::to_string(p2_expiry_>t?p2_expiry_-t:0);
      arm["transport_trial_ready"]=p2_transport_ready();
      arm["zero_effect_observed"]=candidate_->zero_effect_seen();
      arm["operator_native_confirmation"]=p2_native_at_!=0;
      if(p3_mode_) arm["p3_return_confirmed"]=candidate_->discharge_native_seen();
      if (candidate_->first_fault_reason()) {
        auto fault=root["p2_first_fault"].to<JsonObject>();
        fault["reason"]=candidate_->first_fault_reason();
        fault["provider_reason"]=candidate_->first_fault_provider_reason();
        fault["receiver_at_ms"]=std::to_string(candidate_->first_fault_at());
        fault["ticket_deadline_ms"]=std::to_string(candidate_->first_fault_deadline());
        fault["phase"]=candidate_phase(candidate_->first_fault_phase());
        fault["register"]=candidate_->first_fault_reg();
        fault["source_until_ms"]=std::to_string(candidate_->first_fault_source_until());
        fault["policy_until_ms"]=std::to_string(candidate_->first_fault_policy_until());
        fault["completion_ms"]=std::to_string(candidate_->first_fault_completion_ms());
        fault["wire_sent"]=candidate_->first_fault_wire_sent();
      }
      root["bus_fault_epoch"]=std::to_string(hub_->p2_trial_fault_epoch());
    }
    #else
    root["backend"]="NO_VERIFIED_WRITER";
    #endif
    root["synthetic"]=false;
#ifdef EMS_M3B_FENCED_DRIVER
    root["state"]=(candidate_ && candidate_->available()) ?
        (candidate_->phase()==ems_m3b::Phase::Locked ? "BOOT_LOCKED" : candidate_phase(candidate_->phase())) : "DISABLED";
#else
    root["state"]="DISABLED";
#endif
#endif
#ifdef EMS_M3B_FENCED_DRIVER
    if(candidate_ && candidate_->discharge_selected() && candidate_->phase()==ems_m3b::Phase::Charge)
      root["state"]="DISCHARGE";
    if(candidate_ && candidate_->result().explicit_exit) {
      using P=ems_m3b::Phase;
      if(candidate_->phase()==P::ExpiryObservation) root["state"]="EXIT_OBSERVATION";
      if(candidate_->phase()==P::ExpiryObserved) root["state"]="EXIT_OBSERVED";
    }
    if(candidate_ && candidate_->passive_expiry_until())
      root["passive_expiry_until_ms"]=std::to_string(candidate_->passive_expiry_until());
    if(candidate_ && candidate_->disable_until())
      root["exit_write_until_ms"]=std::to_string(candidate_->disable_until());
    if(candidate_ && candidate_->activation_mode_read_at()) {
      auto probe=root["activation_probe"].to<JsonObject>();
      probe["mode_read_at_ms"]=std::to_string(candidate_->activation_mode_read_at());
      probe["reg1100_raw"]=1;
      probe["watchdog_read_verified"]=candidate_->activation_countdown_read_at()!=0;
      if(candidate_->activation_countdown_read_at()) {
        probe["watchdog_read_at_ms"]=std::to_string(candidate_->activation_countdown_read_at());
        probe["reg1101_raw"]=candidate_->activation_countdown();
      }
      probe["physical_effect_verified"]=false;
    }
    if(candidate_ && candidate_->expiry_probe_read_at()) {
      const auto &check=candidate_->result();
      auto probe=root[check.explicit_exit?"exit_probe":"expiry_probe"].to<JsonObject>();
      probe["associated_request"]=std::to_string(check.request_id);
      probe["reads"]=check.reads;
      if(check.first_native_at) {
        probe["first_zero_ms"]=std::to_string(check.first_native_at);
        probe["last_one_ms"]=std::to_string(check.last_active_at?check.last_active_at:candidate_->activation_mode_read_at());
      }
      if(check.explicit_exit) {
        probe["zero_effect_observed"]=candidate_->zero_effect_seen();
      probe["acknowledged"]=check.acknowledged;
        probe["already_native"]=check.already_native;
        probe["sent"]=check.sent;
      }
      probe["receiver_read_at_ms"]=std::to_string(candidate_->expiry_probe_read_at());
      probe["reg1100_raw"]=candidate_->expiry_probe_mode();
      probe["reg1101_raw"]=candidate_->expiry_probe_watchdog();
      probe["physical_effect_verified"]=false;
    }
#endif
    if (accepted_request_) {
      const auto &r=*accepted_request_;
      auto receipt=root["last_accepted"].to<JsonObject>();
      receipt["boot"]=std::to_string(r.ticket.boot);
      receipt["challenge"]=std::to_string(r.ticket.challenge);
      receipt["sequence"]=std::to_string(r.sequence);
      receipt["deadline"]=std::to_string(r.ticket.deadline);
      receipt["owner"]=std::to_string(r.ticket.scope.owner);
      receipt["generation"]=std::to_string(r.ticket.scope.generation);
      receipt["session"]=std::to_string(r.ticket.scope.session);
      auto rev=receipt["revisions"].to<JsonArray>();
      for(auto val:r.ticket.scope.revisions) rev.add(std::to_string(val));
      receipt["state_is_observation_not_event_time"]=true;
    }
  }
#ifdef EMS_M3B_FENCED_DRIVER
  static const char *candidate_phase(ems_m3b::Phase p) {
    using P=ems_m3b::Phase;
    switch(p){
      case P::Locked:return "NATIVE";
      case P::Entry:return "ENTRY";
      case P::ZeroObservation:return "ZERO_OBSERVATION";
      case P::ZeroHold:return "ZERO_HOLD";
      case P::ZeroRefresh:return "ZERO_REFRESH";
      case P::Charge:return "CHARGE";
      case P::Renew:return "RENEW";
      case P::EffectObservation:return "EFFECT_OBSERVATION";
      case P::Active:return "ACTIVE";
      case P::Exit:return "EXIT";
      case P::NativeObservation:return "NATIVE_OBSERVATION";
      case P::ExpiryObservation:return "EXPIRY_OBSERVATION";
      case P::ExpiryObserved:return "EXPIRY_OBSERVED";
      case P::Fault:return "FAULT_LOCKED";
    }
    return "UNKNOWN";
  }
  #endif
#if defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
  ems_m3b::DischargeRuntimeEvidence host_discharge_evidence(const ems_m3b::DischargeRequest &r) {
    using P=ems_m3b::Phase;
    auto local=source_.sample();const auto t=local.now;
    const auto phase=candidate_->phase();
    if(phase!=candidate_last_phase_) {candidate_last_phase_=phase;candidate_phase_at_=t;}
    ems_m3b::DischargeRuntimeEvidence v{};
    auto &e=v.entry;
    e.context=local.context;e.bound=r;
    const bool verifying=phase==P::Entry && candidate_->discharge_activated_at();
    e.context.mode=(phase==P::Locked || (phase==P::Entry && !verifying) ||
                    phase==P::NativeObservation)?Mode::Native:Mode::Remote;
    e.context.policy_until=e.context.observations_until=r.finish_by_ms;
    e.approved=e.current=e.correlated=local.correlation_proven;
    e.sink_dc_w=600;e.dcl_a=e.native_discharge_cap_a=120;
    e.voltage_floor_v=50;e.pack1_soc=45;e.pack2_soc=44;e.reserve_soc=30;
    e.watchdog=10;e.unchanged_soc_raw=800;v.completion_ms=600;
    v.stop_authorized=e.correlated;v.stop_until=r.stop_by_ms;
    v.continuation_ok=e.correlated;
    const auto test=std::string_view(std::getenv("EMS_P3_DISCHARGE_CASE"));
    // PTY only: force a short observation at both admission points, a
    // missing P3 companion exactly at the wire, or a real post-mode veto.
    if(verifying && test=="shortread")
      e.context.observations_until=t+v.completion_ms-1;
    if(verifying && test=="readgap" && !candidate_->host_handover_retire_count() &&
       candidate_->host_entry_queued_not_sent()) {
      e.current=false;v.wait_for_sample=true;v.blocker="P3_JK_P1_NOT_MATCHED";
    }
    if(verifying && test=="readlimit") {
      e.current=false;v.blocker="P3_PACK_RESERVE";
    }
    if(test=="preactivation") {
      // Inject loss only after the first native staging pair has drained.
      if(phase==P::Entry && candidate_->last_raw_read_at()) {
        e.current=false;e.context.local_ok=false;v.stop_authorized=false;
      }
      if(phase==P::Exit) {e.context.mode=Mode::Native;v.stop_authorized=false;}
    }
    if(test=="delayed" && phase==P::ZeroObservation) {
      e.defer_sink_until_zero=true;
      const bool early=t<candidate_phase_at_+750;
      e.sink_dc_w=early?0:600;
      v.phase_report.fill(early?100:101);
    }
    if(test=="loss" && phase==P::EffectObservation) {
      e.current=false;e.context.local_ok=false;v.continuation_ok=false;
    }
    if(test=="stop" && phase==P::ZeroObservation) return v;
    if(t>candidate_phase_at_+150) {
      v.observed_at=t;
      v.zero_verified=phase==P::ZeroObservation;
      v.effect_verified=phase==P::EffectObservation;
      v.measured_discharge_w=v.effect_verified?495:0;
      v.native_verified=phase==P::NativeObservation;
    }
    return v;
  }
  ems_m3b::Evidence candidate_evidence(){
    using P=ems_m3b::Phase;using O=ems_m3b::Evidence::Observation;
    auto v=source_.sample();const auto t=v.now;
    auto p=candidate_?candidate_->phase():P::Locked;
    if(p!=candidate_last_phase_){candidate_last_phase_=p;candidate_phase_at_=t;}
    ems_m3b::Evidence e{};
    e.context=v.context;e.limits=v.limits;e.safe_until=v.safe_until;
    e.completion_ms=12000;e.exit_until=v.safe_until;
    e.dc_goal_w=e.dc_grid_budget_w=600;e.voltage_floor_v=50;e.watchdog=10;
    e.profile_verified=e.exit_verified=e.zero_trial_authorized=true;e.correlated=v.correlation_proven;
    e.bounded_request=candidate_request_;
    // P3 isolated PTY: fixed candidate DC ceiling and injected stop/loss.
    // This entire provider is compiled only for USE_HOST.
    if (const char *trial=std::getenv("EMS_P3_500_CASE")) {
      e.dc_goal_w=e.dc_grid_budget_w=500;
      e.limits.total_charge_a=10;
      if (p==P::Active && t>candidate_phase_at_+3000) {
        if (std::string_view(trial)=="loss") return {};
        if (std::string_view(trial)=="deadline") e.context.authorized=false;
      }
    }
    // Test-only provider for autonomous expiry. No physical source mapping.
    const char *expiry_case=std::getenv("EMS_P2_EXPIRY_CASE");
    const bool physical=expiry_case && std::string_view(expiry_case).starts_with("physical");
    e.explicit_exit=physical && std::string_view(expiry_case).starts_with("physical_exit");
    e.request_counter=candidate_?candidate_->result().request_id+1:1;
    e.mode_request=candidate_?candidate_->result().request_id:0;
    e.exit_inputs_ready=e.explicit_exit;
    if(e.explicit_exit && candidate_ && candidate_->result().read_at &&
       std::string_view(expiry_case)=="physical_exit_gap" &&
       t<candidate_->result().read_at+1500) e.exit_inputs_ready=false;
    if(expiry_case && (candidate_request_.sequence || physical)) {
      if(!candidate_expiry_until_) candidate_expiry_until_=t+
          (physical?240000:std::string_view(expiry_case)=="verified"?30000:10000);
      e.expiry_observe_until=candidate_expiry_until_;
    }
    if(physical) {
      e.trial_transport_ready=true;e.observation_current=true;
      e.completion_ms=3000; // same reserve as field hypothesis; dummy timing only
    }
    e.context.mode=(p==P::Locked||p==P::Entry||p==P::NativeObservation)?Mode::Native:Mode::Remote;
    if(const char *scenario=std::getenv("EMS_P2_HANDOVER_CASE");
       (scenario || physical) && (p!=P::Locked || p2_.present())) {
      // Only a test can force token delivery at this exact instruction boundary.
      // The packet still arrives through the actual HA native API/decoder.
      if(scenario && std::string_view(scenario)=="prewire" && !host_p2_queue_gap_injected_ &&
         candidate_ && candidate_->host_entry_queued_not_sent()) {
        host_p2_token_=std::string(32,'b');host_p2_queue_gap_injected_=true;
        host_p2_short_until_=t+450; // immutable test-only shortened observation
      }
      // The real packet decoder and production qualification are shared.
      // Only unrelated hardware inputs and precise deadline injection are dummy.
      const auto wall=int64_t(std::time(nullptr));
      const auto w=p2_.qualified_window(wall,t,host_p2_token_,p!=P::ExpiryObservation,
                                        p==P::Locked || p==P::Entry);
      if(!w) {
        ems_m3b::Evidence invalid{};invalid.provider_reason="P2_SOURCE_OR_PACK_INVALID";
        return invalid;
      }
      e.context.observations_until=std::min(e.context.observations_until,w->valid_until_ms);
      if(host_p2_short_until_ && w->frame.token!=std::string(32,'b'))
        e.context.observations_until=std::min(e.context.observations_until,host_p2_short_until_);
      e.observation_current=w->current && !p2_.pending();e.trial_transport_ready=true;
      e.provider_reason="P2_CURRENT";
      e.completion_ms=physical?3000:600; // isolated host reserve, not a physical bound
    }
    // Explicit synthetic event, delayed after raw observation. Never built into ESP32.
    if(t>candidate_phase_at_+150){
      if(p==P::ZeroObservation)e.observation=O::Zero;
      if(p==P::EffectObservation)e.observation=O::Charge;
      if(p==P::NativeObservation)e.observation=O::Native;
      e.observed_at=t;e.observed_request=candidate_request_;
    }
    if(expiry_case && p==P::ExpiryObservation) {
      // Only the explicit case retains the bounded stop-only permission.
      if(!e.explicit_exit || candidate_->result().sent) {e.safe_until=t;e.context.policy_until=t;}
      if(std::string_view(expiry_case)=="physical_exit_loss" && candidate_->result().read_at)
        return {}; // simulate loss of the qualified local provider prior to disable
      if(std::string_view(expiry_case)=="verified" || physical) {
        if(physical && candidate_->activation_countdown_read_at() &&
           t>candidate_->activation_countdown_read_at()+150 &&
           std::string_view(expiry_case)!="physical_exit_nozero") {
          e.observation=O::Zero;e.observed_at=t;e.observed_request=candidate_request_;
        }
        // Host case: actual fixed FC03 response, then explicitly synthetic
        // physical evidence. Do not equate the response with physical proof.
        if(const auto read=candidate_->result().first_native_at) {
          e.context.mode=Mode::Native;
          e.expiry_mode_read_at=read;
          if(t>read+150 && std::string_view(expiry_case)!="physical_exit_no_hmi") {
            e.observation=O::ExpiryNative;
            e.observed_at=read+150;
            e.observed_request=candidate_request_;
          }
        }
      } else {
        if(t>candidate_phase_at_+150) {
          e.context.mode=Mode::Native;
          e.expiry_mode_read_at=candidate_phase_at_+150;
        }
        if(t>candidate_phase_at_+1500 && std::string_view(expiry_case)!="raw_only") {
          e.observation=O::ExpiryNative;
          e.observed_at=candidate_phase_at_+1500;
          e.observed_request=candidate_request_;
          if(std::string_view(expiry_case)=="foreign") ++e.observed_request.sequence;
        }
      }
    }
    return e;
  }
  Request candidate_request_{};
  ems_m3b::Phase candidate_last_phase_{ems_m3b::Phase::Locked};
  Time candidate_phase_at_{}, candidate_expiry_until_{};
  bool host_p2_queue_gap_injected_{};
  Time host_p2_short_until_{};
#endif
  #ifdef EMS_M3B_FENCED_DRIVER
  std::unique_ptr<ems_m3b::Driver> candidate_;
#ifndef USE_HOST
  std::function<P2NativeInputs()> p2_inputs_;
  Scope p2_scope_{};
  Request p2_bound_{};
  Time p2_arm_at_{},p2_expiry_{},p2_native_at_{};
  uint16_t p2_soc_{};
  bool p3_mode_{};
  const char *p3_outcome_{"P3_PENDING"};
  std::optional<ems_m3b::DischargeRequest> p3_bound_;
  bool p2_armed_{},p2_issued_{},p2_cancelled_{},p2_explicit_{};
  const char *p2_arm_reason_{"NOT_ARMED"};
  const char *p2_prepare_reason_{"NOT_REQUESTED"},*p2_sample_reason_{"NOT_SAMPLED"};
  const char *p2_preflight_block_{"NONE"},*p2_reset_reason_{"NOT_REQUESTED"};
  ems_p2::NativePreflight p2_preflight_;
  ems_p2::RestartProbe restart_;
  bool p2_restart_permitted(const P2NativeInputs &n,Time now) const {
    // EMS also checks its durable owner, trial result and operator consent.
    // The local proof is mandatory even if called directly over the API.
    if(!p2_armed_ || !p2_issued_ || p2_cancelled_ || p2_preflight_.active ||
       !accepted_request_ || !p2_native_at_ || !p2_transport_ready() ||
       !candidate_->maintenance_idle() || candidate_->first_fault_reason() ||
       !boot_ || p2_scope_.owner!=boot_ || p2_scope_.generation!=1 || !p2_scope_.session ||
       accepted_request_->ticket.boot!=boot_ || !(accepted_request_->ticket.scope==p2_scope_))
      return false;
    if(p3_mode_) {
      const auto &request=candidate_->discharge_request();
      const auto id=candidate_->discharge_native_id();
      const auto read=candidate_->discharge_native_read_at();
      if(!p3_bound_ || !request || !request->matches(*p3_bound_) ||
         !(accepted_request_->ticket==request->identity.ticket) ||
         accepted_request_->sequence!=request->identity.sequence ||
         !candidate_->discharge_native_seen() || !read || read>=p2_native_at_ ||
         p2_native_at_>now || !id || n.remote[2]<id || n.remote[0]!=0 || !native_ok(n)) return false;
      const auto w=p2_.qualified_window(n.wall,now,n.heartbeat,true,false);
      return w && ems_p3::restart_load_ok(w->frame,p2_.pending_veto(),n);
    }
    if(!candidate_->zero_effect_seen() || !(accepted_request_->ticket==p2_bound_.ticket) ||
       accepted_request_->sequence!=p2_bound_.sequence) return false;
    const auto &r=candidate_->result();
    return r.explicit_exit==p2_explicit_ && r.first_native_at && r.first_native_at<=p2_native_at_ &&
           r.read_at>p2_native_at_ && r.read_at<=now && r.mode==0 && r.request_id &&
           n.remote[2]>=r.request_id && n.remote[0]==0 && !r.already_native &&
           r.sent==p2_explicit_ && r.acknowledged==p2_explicit_ && !p2_prearm_gate(n,now);
  }
  bool p2_transport_ready() const {
    // Real configured timeout and error epoch, no assertion that a late
    // identical Modbus reply is impossible. Physical P2a only.
    return candidate_ && candidate_->available() && hub_->p2_trial_completion_ms()>0 &&
           hub_->p2_trial_fault_epoch()==0;
  }
  static bool fresh_word(const P2NativeInputs &n,size_t index,Time t) {
    const auto stamp=n.remote[3*index+1];
    return stamp && t>=stamp-1 && t-(stamp-1)<30000 && n.remote[3*index+2];
  }
  static bool native_ok(const P2NativeInputs &n) {return !ems_p2::native_gate_reason(n);}
  // Control paths own their window. Reporting uses a separate preallocated
  // window and cannot extend, replace or consume control evidence.
  const char *p2_prearm_gate(const P2NativeInputs &n,Time t,bool discharge=false) const {
    ems_p2::SourceWindow w{};
    return check_prearm(n,t,discharge,w);
  }
  const char *check_prearm(const P2NativeInputs &n,Time t,bool discharge,ems_p2::SourceWindow &w) const {
    if(const auto *reason=ems_p2::native_gate_reason(n)) return reason;
    if(!p2_.read_window(w,n.wall,t,n.heartbeat)) return "P2_SOURCE_NOT_CURRENT";
    if(discharge) return p3_gate(n,t,w);
    if(!p2_.qualifies(w,true,true)) return "P2_PACK_P1_OR_BASELINE_LIMIT";
    if(!p2_.stable_baseline(w)) return "P2_BASELINE_NEEDS_TWO_STABLE_REPORTS";
    return nullptr;
  }
  const char *p2_readiness_reason(const P2NativeInputs &n,Time t,bool discharge) {
    using P=ems_m3b::Phase;
    if(p2_armed_ || p2_cancelled_ || p2_issued_ || accepted_request_) return "ARM_OR_COMMAND_ALREADY_USED";
    if(!candidate_ || !candidate_->available() || !p2_inputs_ ||
       candidate_->phase()!=P::Locked || !p2_transport_ready()) return "PROVIDER_OR_TRANSPORT_NOT_READY";
    if(p2_preflight_.begun) return p2_preflight_.active?"PREFLIGHT_RUNNING":"PREFLIGHT_RESET_REQUIRED";
    return check_prearm(n,t,discharge,report_window_);
  }
  [[gnu::noinline]] void append_discharge_status(JsonObject root) {
    root["p3_native_at_ms"]=std::to_string(p2_native_at_);
    const auto now=esphome::millis_64();
    const auto n=p2_inputs_?p2_inputs_():P2NativeInputs{};
    const char *why=p2_readiness_reason(n,now,true);
    root["p3_dynamic_baseline"]=true;
    root["p3_total_net_budget"]=true;
    root["p3_preflight_wait_supported"]=true;
    root["p3_ready"]=!why;
    root["p3_reason"]=p3_mode_ && p2_issued_?p3_outcome_:(why?why:"READY");
    auto measurement=root["p3_measurements"].to<JsonObject>();
    measurement["received"]=p3_source_.present();
    measurement["reason"]=p3_source_reason_;
    measurement["ready"]=false;
    if(p2_inputs_) {
      const auto t=esphome::millis_64();
      auto &w=report_window_;
      if(p2_.read_window(w,n.wall,t,n.heartbeat) && p2_.qualifies(w,false,false)) {
        if(!p2_issued_) {
          const auto transfer=ems_p3::transfer(n,w.frame,t);
          if(transfer.until>t) {
            auto out=measurement["output_a"].to<JsonArray>();
            auto projected=measurement["transfer_a"].to<JsonArray>();
            for(auto a:transfer.output) out.add(a);
            for(auto a:transfer.projected) projected.add(a);
            measurement["output_age_ms"]=12000-(transfer.until-t);
          }
          // During the handoff to prepare, advertise only the real
          // remaining entry budget. The provider rechecks before writing.
          if(p3_mode_ && p2_armed_ && (!ems_p2::pack_values_ok(w.frame,true) ||
             ems_p3::baseline(n,p2_,w,t,true))) w.valid_until_ms=t;
        }
        if(auto o=p3_source_.observe(w,n.wall,t)) {
          measurement["ready"]=true;
          measurement["pack1_soc"]=o->pack1_soc;measurement["pack2_soc"]=o->pack2_soc;
          measurement["pack1_voltage"]=o->pack1_voltage;measurement["pack2_voltage"]=o->pack2_voltage;
          measurement["pack1_current"]=o->pack1_current;measurement["pack2_current"]=o->pack2_current;
          measurement["discharge_w"]=o->discharge_w;
          measurement["minimum_phase_import_w"]=o->minimum_import_w;
          measurement["net_import_w"]=o->net_import_w;
          auto imports=measurement["phase_import_w"].to<JsonArray>();
          for(auto watts:o->phase_import_w) imports.add(watts);
          measurement["observed_at_ms"]=std::to_string(o->sample_at_ms);
          measurement["valid_until_ms"]=std::to_string(o->valid_until_ms);
        }
      }
      if(fresh_word(n,0,t)) {
        auto mode=root["p3_native_read"].to<JsonObject>();
        mode["raw"]=n.remote[0];mode["read_at_ms"]=std::to_string(n.remote[1]-1);
        mode["associated_request"]=std::to_string(n.remote[2]);
      }
    }
  }
  bool p2_reset_permitted() const {
    using P=ems_m3b::Phase;
    if(p2_armed_ || p2_issued_ || p2_cancelled_ || accepted_request_ ||
       !candidate_ || candidate_->phase()!=P::Locked || !p2_inputs_ || !p2_transport_ready()) return false;
    const auto n=p2_inputs_();
    // Complete read-only batch terminal callbacks are checked by reset_completed().
    // Never clear actual communication faults, even if the current data look good.
    return n.bus[8] && !n.bus[2] && !n.bus[3] && !n.bus[4] &&
      p2_preflight_.values[0]==0;
  }
  static bool near_zero(const ems_p2::SourceWindow &w) {
    return ems_p2::near_zero_current(w.frame.rows[0].value) &&
           ems_p2::near_zero_current(w.frame.rows[12].value);
  }
  const char *p3_gate(const P2NativeInputs &n,Time t,ems_p2::SourceWindow &w) const {
    if(!candidate_ || !candidate_->discharge_available()) return "P3_PROVIDER_MISSING";
    if(!p2_.qualifies(w,true,false)) return "P3_PACK_OR_P1_HARD_LIMIT";
    if(const auto *why=ems_p3::baseline(n,p2_,w,t,true)) return why;
    const auto o=p3_source_.observe(w,n.wall,t);
    if(!o) return "P3_WAIT_FOR_MATCHING_JK_P1";
    if(const auto *block=ems_p3::limits(*o)) return block;
    if(o->valid_until_ms<=t+hub_->p2_trial_completion_ms()) return "P3_NEXT_SAMPLE_REQUIRED";
    return nullptr;
  }
  ems_m3b::DischargeRuntimeEvidence p3_sample(const ems_m3b::DischargeRequest &r) {
    ems_m3b::DischargeRuntimeEvidence v{};
    if(!p3_mode_ || !p2_armed_ || !p3_bound_ || !p3_bound_->matches(r) ||
       !p2_inputs_ || !candidate_ || !p2_transport_ready()) return v;
    const auto t=esphome::millis_64();
    const auto n=p2_inputs_();const auto phase=candidate_->phase();
    if(!(p2_scope_==r.identity.ticket.scope) || p2_expiry_!=r.finish_by_ms) return v;
    const ems_m3b::TrialInput i{phase,t,hub_->p2_trial_completion_ms(),
      candidate_->discharge_activated_at(),candidate_->discharge_output_at(),
      candidate_->last_raw_read_at(),candidate_->discharge_native_read_at(),p2_native_at_,
      candidate_->discharge_native_id(),candidate_->discharge_applied(),p2_soc_,p2_cancelled_};
    return ems_m3b::physical_discharge_evidence(r,i,n,p2_,p3_source_,p3_outcome_);
  }
  ems_m3b::Evidence p2_sample() {
    using P=ems_m3b::Phase;using O=ems_m3b::Evidence::Observation;
    ems_m3b::Evidence e{};
    const auto t=esphome::millis_64();
    p2_sample_reason_="P2_ARM_OR_OBSERVATION_EXPIRED";
    if (!p2_armed_ || p2_cancelled_ || !p2_inputs_ || t>=p2_expiry_) return e;
    const auto n=p2_inputs_();const auto phase=candidate_->phase();
    const bool passive=phase==P::ExpiryObservation;
    const bool remote_raw=n.remote[1] && n.remote[0]==1;
    const auto w=p2_.qualified_window(n.wall,t,n.heartbeat,!passive,
                         phase==P::Locked || (phase==P::Entry && !remote_raw));
    p2_sample_reason_="P2_NATIVE_OR_JK_P1_EVIDENCE_NOT_READY";
    if(!w) {p2_sample_reason_="P2_SOURCE_OR_PACK_P1_NOT_QUALIFIED";return e;}
    if(const auto *reason=ems_p2::native_gate_reason(n)) {p2_sample_reason_=reason;return e;}
    if(!p2_transport_ready()) {p2_sample_reason_="P2_TRANSPORT_NOT_READY";return e;}
    const bool baseline=phase==P::Locked || phase==P::Entry;
    if(phase==P::Locked) {
      p2_sample_reason_="P2_READ_1100_STALE_OR_NOT_NATIVE";
      if(!fresh_word(n,0,t) || n.remote[0]!=0) return e;
      p2_sample_reason_="P2_READ_1105_STALE_OR_NOT_POWER";
      if(!fresh_word(n,3,t) || n.remote[9]!=2) return e;
      p2_sample_reason_="P2_READ_1110_STALE_OR_CHANGED";
      if(!fresh_word(n,6,t) || n.remote[18]!=p2_soc_) return e;
      p2_sample_reason_="P2_BASELINE_NOT_STABLE";
      if(!p2_.stable_baseline(*w)) return e;
    }
    e.explicit_exit=p2_explicit_;e.request_counter=n.bus[0];e.mode_request=n.remote[2];
    const bool native_after=passive && p2_native_at_ &&
      candidate_->expiry_probe_read_at() && candidate_->expiry_probe_mode()==0 &&
      fresh_word(n,0,t) && n.remote[0]==0 && n.remote[2]==candidate_->result().request_id;
    e.context.scope=p2_scope_;e.context.authorized=true;e.context.owner_clear=true;
    e.context.checks_ok=e.context.local_ok=true;
    e.context.native_baseline=baseline || native_after;
    e.context.transport_drained=true; // boot fence clean, no failed/retired response epoch
    e.context.mode=native_after?Mode::Native:(remote_raw?Mode::Remote:
      (n.remote[1] && n.remote[0]==0?Mode::Native:Mode::Unknown));
    // The driver derives the one immutable physical entry deadline from
    // this fixed passive endpoint. The separate ARM window controls only
    // prepare/submit; neither it nor sensor packet age limits the full entry.
    e.context.policy_until=e.safe_until=p2_expiry_;
    e.context.observations_until=w->valid_until_ms;
    // Zero-only: bounds are not permission for any positive command.
    const double headroom=25-std::max({w->frame.rows[24].value,w->frame.rows[25].value,w->frame.rows[26].value});
    e.limits={std::max(0.0,headroom)*200,std::min({n.ccl,n.cap108,n.cap128}),p2_soc_/10.0};
    e.watchdog=60;e.completion_ms=hub_->p2_trial_completion_ms();
    e.expiry_observe_until=p2_expiry_;e.zero_trial_authorized=true;
    e.trial_transport_ready=true;
    // A queued future packet can never prove a physical measurement;
    // wait for its accepted UTC report before the observable success.
    e.observation_current=w->current && !p2_.pending();
    e.bounded_request=p2_bound_;
    // Requalify the stricter admission bound for the one mode-off write.
    // Pending clock handovers cannot authorize this action.
    e.exit_inputs_ready=p2_explicit_ && passive && e.observation_current &&
      fresh_word(n,0,t) && remote_raw && ems_p2::pack_values_ok(w->frame,true);
    if(passive && e.observation_current) {
      // Both independent JK report times must be later than the final raw
      // read, not simply the arrival time of a repeated HA snapshot.
      const auto age=uint64_t(std::ceil(std::max(w->age_s[0],w->age_s[12])*1000))+1000;
      if (remote_raw && t>age && t-age>candidate_->last_raw_read_at() && near_zero(*w)) {
        e.observation=O::Zero;e.observed_at=t-age;e.observed_request=p2_bound_;
      }
      if(native_after) {
        e.observation=O::ExpiryNative;e.observed_at=p2_native_at_;e.observed_request=p2_bound_;
      }
    }
    p2_sample_reason_="P2_EVIDENCE_VALID";
    return e;
  }
#endif
  #endif
  ems_p2::Receiver p2_;
  // Synchronous JSON rendering only. Always refilled before use, no references escape.
  ems_p2::SourceWindow report_window_{};
  ems_p3::Receiver p3_source_;
  const char *p3_source_reason_{"P3_NOT_RECEIVED"};
  uint64_t p2_rx_count_{},p2_accepted_count_{},p2_next_check_{};
  size_t p2_packet_bytes_{},p2_row_count_{};
  int64_t p2_rx_wall_{},p2_capture_{};
  int p2_bad_row_{-1};
  const char *p2_reason_{"NEVER_RECEIVED"};
  Hub *hub_{nullptr};
  Id boot_{};
  std::function<void(JsonObject,bool)> local_evidence_;
#ifdef USE_HOST
  Source source_{};
  std::string host_p2_token_=std::string(32,'a');
  std::unique_ptr<BenchRemoteDevice> device_;
#endif
  std::optional<Request> accepted_request_;
};
} // namespace ems_m1e
