// Actual native API boundary. Only USE_HOST builds can construct the dummy
// Modbus backend; ESP32 builds have no writer and no admission route.
#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/modbus/modbus.h"
#include "esphome/components/json/json_util.h"
#include "ems_remote_envelope_fixture.h"
#include "p2_observation.h"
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

class Runtime final : public esphome::Component {
 public:
  void set_hub(Hub *hub){ hub_=hub; }
  void set_local_evidence(std::function<void(JsonObject)> cb){ local_evidence_=std::move(cb); }
#if !defined(USE_HOST) && defined(EMS_M3B_FENCED_DRIVER)
  // Internal C++ integration point only, before setup. No YAML/API option for
  // installing authority. The installed qualified provider must independently
  // establish owner identity, native baseline, safety limits, bounded stop and
  // physical events. No request parameter or diagnostic flag supplies these.
  using QualifiedZeroProvider=std::function<ems_m3b::Evidence(const ems_p2::SourceWindow &)>;
  void set_qualified_zero_provider(QualifiedZeroProvider authority,
          std::function<int64_t()> wall,std::function<std::string()> heartbeat) {
    if (candidate_ || boot_) return;
    zero_authority_=std::move(authority);
    zero_wall_=std::move(wall);
    zero_heartbeat_=std::move(heartbeat);
  }
#endif
  float get_setup_priority() const override { return esphome::setup_priority::LATE; }
  void setup() override {
#ifdef USE_HOST
    std::random_device random;
    boot_=(Id(random())<<32)|Id(random());
    if (!boot_) return;
    source_.hub=hub_;
    if (!hub_->enable_bench_response_fence(1200)) return;
    source_.epoch=hub_->bench_fault_epoch();
    auto &v=source_.view;const auto t=esphome::millis_64();
    v.context.scope={9,1,41,{1,2,3,4,5}};
    v.context.authorized=v.context.checks_ok=v.context.local_ok=v.context.owner_clear=true;
    v.context.native_baseline=v.context.transport_drained=true;v.context.mode=Mode::Native;
    // All times/caps here are dummy PTY settings, not Deye policy.
    v.context.policy_until=v.context.observations_until=v.safe_until=t+60000;
    v.limits={900,20,90};v.timing_proven=v.correlation_proven=true;v.bounded_completion_ms=50;
#ifdef EMS_M3B_FENCED_DRIVER
    // Isolated host only. Dummy PTY, synthetic bounds and physical events.
    const char *expiry_case=std::getenv("EMS_P2_EXPIRY_CASE");
    candidate_=std::make_unique<ems_m3b::Driver>(hub_,126,boot_,[this]{return candidate_evidence();},
                   expiry_case && std::string_view(expiry_case)=="verified");
    if (!candidate_->confirm_native()) candidate_->revoke();
#else
    device_=std::make_unique<BenchRemoteDevice>(hub_,source_,boot_,true);
    if (!device_->confirm_native(true)) device_->revoke();
#endif
#else
    boot_=(Id(esp_random())<<32)|Id(esp_random());
    // Actual receiver boot identity, but no verified hardware register map,
    // independent timing bound, local authority or native watchdog proof.
    // Candidate driver has no trusted provider and cannot be armed by native API.
#ifdef EMS_M3B_FENCED_DRIVER
    if(boot_ && zero_authority_ && zero_wall_ && zero_heartbeat_) {
      candidate_=std::make_unique<ems_m3b::Driver>(hub_,1,boot_,[this] {
        const auto window=p2_source_window(zero_wall_(),zero_heartbeat_());
        if (!window) return ems_m3b::Evidence{};
        auto e=zero_authority_(*window);
        e.profile_verified=false; // commissioning path can never admit power control
        // Mandatory additional observation bound, not physical proof.
        e.context.observations_until=std::min(e.context.observations_until,window->valid_until_ms);
        return e;
      },true);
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
  // Same event-loop source used by future trusted provider, not a JSON
  // round trip or an API-supplied authorization boolean.
  std::optional<ems_p2::SourceWindow> p2_source_window(int64_t wall,const std::string &heartbeat) const {
    return p2_.source_window(wall,esphome::millis_64(),heartbeat);
  }
  void append_p2(JsonObject root,int64_t wall,const std::string &heartbeat) {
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
    o["snapshot_complete_current"]=p2_.complete(wall,now,heartbeat);
    // Diagnostic-only upper bound. Never grants a driver ticket.
    if(auto window=p2_.source_window(wall,now,heartbeat))
      o["source_window_until_ms"]=std::to_string(window->valid_until_ms);
    if(!p2_.present()) return;
    o["captured_epoch_s"]=p2_.frame().captured;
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
  void status(JsonObject root) {
    reply(root,true,"STATUS");
    if (local_evidence_) {
      auto local=root["local_observations"].to<JsonObject>();
      local_evidence_(local);
    }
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
    if (!zero || !candidate_ || !candidate_->available())
      return reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
    auto ticket=candidate_->issue_zero(scope);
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
    if (!zero || !candidate_ || !candidate_->available())
      return reply(root,false,"UNVERIFIED_PROTOCOL_OR_SAFETY");
    // The local provider must already bind the exact durable owner request.
    // Unlike the dummy path, never seed provider evidence from the API.
    if (!candidate_->submit_zero(e)) return reply(root,false,"NOT_ADMITTED");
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
    candidate_->revoke();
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
  void reply(JsonObject root,bool accepted,const char *reason) {
    root["version"]=1;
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
#else
    root["state"]=device_?state_name(device_->state()):"DISABLED";
#endif
    root["bus_fault_epoch"]=std::to_string(hub_->bench_fault_epoch());

#else
    #ifdef EMS_M3B_FENCED_DRIVER
    root["backend"]="CANDIDATE_DRIVER_LOCKED";
    root["candidate_provider_installed"]=candidate_ && candidate_->available();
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
    if(candidate_ && candidate_->passive_expiry_until())
      root["passive_expiry_until_ms"]=std::to_string(candidate_->passive_expiry_until());
    if(candidate_ && candidate_->expiry_probe_read_at()) {
      auto probe=root["expiry_probe"].to<JsonObject>();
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
    // Test-only provider for autonomous expiry. No physical source mapping.
    const char *expiry_case=std::getenv("EMS_P2_EXPIRY_CASE");
    if(expiry_case && candidate_request_.sequence) {
      if(!candidate_expiry_until_) candidate_expiry_until_=t+
          (std::string_view(expiry_case)=="verified"?25000:10000);
      e.expiry_observe_until=candidate_expiry_until_;
    }
    e.context.mode=(p==P::Locked||p==P::Entry||p==P::NativeObservation)?Mode::Native:Mode::Remote;
    // Explicit synthetic event, delayed after raw observation. Never built into ESP32.
    if(t>candidate_phase_at_+150){
      if(p==P::ZeroObservation)e.observation=O::Zero;
      if(p==P::EffectObservation)e.observation=O::Charge;
      if(p==P::NativeObservation)e.observation=O::Native;
      e.observed_at=t;e.observed_request=candidate_request_;
    }
    if(expiry_case && p==P::ExpiryObservation) {
      // Exercise passive observation after loss of write authority.
      e.safe_until=t; e.context.policy_until=t;
      if(std::string_view(expiry_case)=="verified") {
        // Host case: actual fixed FC03 response, then explicitly synthetic
        // physical evidence. Do not equate the response with physical proof.
        if(const auto read=candidate_->expiry_probe_read_at()) {
          e.context.mode=Mode::Native;
          e.expiry_mode_read_at=read;
          if(t>read+150) {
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
#endif
  #ifdef EMS_M3B_FENCED_DRIVER
  std::unique_ptr<ems_m3b::Driver> candidate_;
#ifndef USE_HOST
  QualifiedZeroProvider zero_authority_;
  std::function<int64_t()> zero_wall_;
  std::function<std::string()> zero_heartbeat_;
#endif
  #endif
  ems_p2::Receiver p2_;
  uint64_t p2_rx_count_{},p2_accepted_count_{},p2_next_check_{};
  size_t p2_packet_bytes_{},p2_row_count_{};
  int64_t p2_rx_wall_{},p2_capture_{};
  int p2_bad_row_{-1};
  const char *p2_reason_{"NEVER_RECEIVED"};
  Hub *hub_{nullptr};
  Id boot_{};
  std::function<void(JsonObject)> local_evidence_;
#ifdef USE_HOST
  Source source_{};
  std::unique_ptr<BenchRemoteDevice> device_;
#endif
  std::optional<Request> accepted_request_;
};
} // namespace ems_m1e
