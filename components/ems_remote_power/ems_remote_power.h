#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <cmath>

namespace ems_remote_power {
// Deye three-phase map p41, battery side strategy 2. Qualification is
// external to this protocol engine; never infer it from ACK or zero tests.
inline constexpr uint16_t WATCHDOG_S=60;
inline constexpr uint64_t LEASE_MS=15000;
inline constexpr int SUPERVISED_MAX_WORD=33;
inline constexpr const char *CONTRACT="sg05-15k-battery-power-v1";
struct Op {
  uint16_t reg{}, value{}, count{1};
  bool write{}, check{};
};
class Driver {
 public:
  bool submit(const std::string &owner, int seq, int word, uint64_t now,
              bool qualified, bool healthy, bool supervised_charge=false, bool grid_side=false) {
    // Separate one-shot authorization, never equivalent to full qualification.
    // The existing lease is not renewable in this scope. Any prior command
    // consumes this boot; no repeat on recovery, delayed frames or restart of EMS.
    if (qualified==supervised_charge || !healthy || (grid_side && (!qualified || word!=0)) ||
        (!owner_.empty() && grid_side_!=grid_side) || owner.empty() || owner.size()>64 ||
        seq<=seq_ || word < -1000 || word>1000 || stopping_ || fault_) return false;
    if (supervised_charge && (!owner_.empty() || seq_!=0 || word>=0 || word < -SUPERVISED_MAX_WORD))
      return false;
    if (!owner_.empty() && (owner_!=owner || seq<=seq_)) return false;
    if (busy()) {
      if (!qualified || supervised_charge || owner_!=owner) return false;
      const bool renew=pending_renewal_available(now);
      if (word!=wanted_) {
        if (!pending_reduction_available(now) ||
            (wanted_>0 ? (word<0 || word>=wanted_) : (word>0 || word<=wanted_))) return false;
        reduce_pending(word);
      } else if (!renew) return false;
      seq_=seq;
      if (renew) renew_lease(now);  // a smaller word alone is never progress
      return true;
    }
    if (owner_.empty()) {
      owner_=owner; grid_side_=grid_side; seq_=seq; wanted_=word; renew_lease(now); stop_reason_="NONE";
      mismatch_register_=mismatch_expected_=mismatch_actual_=0;
      queue_.push_back({1100,0,block_count(),false,false});
      state_="ENTERING"; return true;
    }
    if (state_!="ACTIVE") return false;
    // The API can run between supervision ticks. Never resurrect an
    // expired owner, even for an unchanged or smaller ACTIVE setpoint.
    if (!lease_live(now)) { request_stop("CONTROLLER_LEASE_EXPIRED"); return false; }
    seq_=seq; wanted_=word; renew_lease(now);
    // Across quarters, an unchanged target is not a Modbus setpoint.
    if (word!=confirmed_) {
      if ((word<0 && confirmed_>0) || (word>0 && confirmed_<0)) pair(1109,0);
      pair(1109,encode(word));
    }
    // Refresh only the watchdog, and only from a new, admitted normal
    // cycle. Exact physical refresh behavior is a qualification condition.
    if (now-watchdog_at_ >= uint64_t(WATCHDOG_S)*500) pair(1101,WATCHDOG_S);
    queue_.push_back({1100,0,block_count(),false,true});
    state_="APPLYING";
    return true;
  }
  // Explicit normal authority via the authenticated EMS command, scoped to
  // this in-memory owner and the existing lease. Never restore on boot.
  // A status sample cannot prove an FC16 is still queued when the service
  // runs. Compare and replace synchronously in the existing bus owner.
  bool reduce_queued(const std::string &owner,int seq,int word,uint64_t now,bool healthy) {
    if (owner.empty() || owner!=owner_ || seq<=0 || seq-1!=seq_ ||
        grid_side_ || !operator_normal_owner_ || stopping_ || fault_) return false;
    if (wanted_>0 ? (word<0 || word>=wanted_) : (word>0 || word<=wanted_)) return false;
    const auto covered=[word](int w) {
      return word<0 ? word<=w && w<=0 : 0<=w && w<=word;
    };
    if (!healthy || !pending_reduction_available(now) ||
        !covered(confirmed_) || !covered(unverified_word())) {
      request_stop("QUEUED_REDUCTION_LOST");
      return false;
    }
    return submit_operator_normal(owner,seq,word,now,healthy);
  }
  bool submit_operator_normal(const std::string &owner,int seq,int word,uint64_t now,bool healthy) {
    if (!submit(owner,seq,word,now,true,healthy)) return false;
    operator_normal_owner_=true;
    return true;
  }
  // Zero NET candidate, not battery HOLD. One ordinary owner and lease.
  // Never start at boot, never mix the two target domains for an owner.
  bool submit_operator_grid_zero(const std::string &owner,int seq,int word,uint64_t now,bool healthy) {
    if (!submit(owner,seq,word,now,true,healthy,false,true)) return false;
    operator_normal_owner_=true;
    return true;
  }
  bool grid_side_owner() const { return grid_side_; }
  uint16_t control_side() const { return control_side_; }
  bool operator_normal_owner() const { return operator_normal_owner_; }
  bool pending_renewal_available(uint64_t now) const {
    return pending_live(now) && progress()>lease_progress_;
  }
  bool pending_reduction_available(uint64_t now) const {
    return pending_live(now) && wanted_!=0;
  }
  // An old FC16 already handed to the bus remains a possible physical
  // command through its individual FC03. Keep checking its local bounds.
  int unverified_word() const {
    const Op p=op();
    return p.reg==1109 && (inflight_ || p.check) ? decode(p.value) : confirmed_;
  }
  uint16_t mismatch_register() const { return mismatch_register_; }
  uint16_t mismatch_expected() const { return mismatch_expected_; }
  uint16_t mismatch_actual() const { return mismatch_actual_; }
  const char *stop_reason() const { return stop_reason_; }
  bool stop(const std::string &owner,int seq) {
    if (owner.empty() || owner.size()>64 || seq<=0 ||
        (seq<=seq_ || (!owner_.empty() && owner_!=owner))) return false;
    if (state_=="UNCERTAIN" || stopping_) return false;
    if (owner_.empty()) { owner_=owner; activation_may_have_sent_=true; } // explicit durable-owner recovery after boot
    seq_=seq; request_stop("COMMAND_STOP"); return true;
  }
  // A foreign mode seen before our first activation after a verified native
  // release is not ours to stop. A fresh read may establish native again.
  // Never apply to cold entry, an uncertain own write, or another owner.
  bool foreign_native_observe_available() const {
    return released_native_ && !activation_may_have_sent_ && !busy() &&
           state_=="UNCERTAIN" && mode_==1 && std::string(stop_reason_)=="FOREIGN_MODE";
  }
  bool observe_native(const std::string &owner,int seq) {
    if(owner_!=owner || seq<=seq_ || busy()) return false;
    const bool foreign=foreign_native_observe_available();
    if (!foreign && (state_!="NATIVE" || mode_!=0)) return false;
    foreign_observing_=foreign;
    seq_=seq; stopping_=true; stop_started_=true; state_="STOPPING";
    queue_.push_back({1100,0,1,false,true}); return true;
  }
  bool release(const std::string &owner,int seq) {
    if(owner_!=owner || seq<=seq_ || busy() || state_!="NATIVE" || mode_!=0) return false;
    owner_.clear(); operator_normal_owner_=false; grid_side_=false; seq_=seq; wanted_=confirmed_=0; fault_=false; activation_may_have_sent_=false; released_native_=true; state_="IDLE"; return true;
  }
  // Existing local health/heartbeat and a distinct current controller
  // cycle must both remain valid. No positive replays after loss.
  void supervise(uint64_t now,bool healthy) {
    if (!owner_.empty() && !stopping_ && state_!="NATIVE" && state_!="UNCERTAIN" &&
        (!healthy || !lease_live(now)))
      request_stop(!healthy?"LOCAL_HEALTH":"CONTROLLER_LEASE_EXPIRED");
  }
  bool ready() const { return !inflight_ && !queue_.empty(); }
  bool busy() const { return inflight_ || !queue_.empty(); }
  Op op() const { return inflight_ ? current_ : queue_.empty() ? Op{} : queue_.front(); }
  bool begin() {
    if (!ready()) return false;
    current_=queue_.front(); queue_.pop_front(); inflight_=true;
    // Keep an already issued block read tied to its original target.
    if (current_.count==block_count() && current_.check) current_.value=encode(wanted_);
    return true;
  }
  void failed() {
    if (!inflight_) return;
    if (current_.write) ++uncertain_writes_;
    inflight_=false;
    if (foreign_observing_) { finish_foreign_observation(false); return; }
    if (stopping_ && !stop_started_) { start_stop(); return; }
    if (stopping_) { queue_.clear(); state_="UNCERTAIN"; fault_=true; return; }
    fault_=true; request_stop("MODBUS_FAILED");
  }
  void sent() {
    if(inflight_ && current_.write) {
      int i=reg_index(current_.reg); if(i>=0) ++attempts_[i];
      last_sent_reg_=current_.reg; last_sent_value_=current_.value;
      if(current_.reg==1100 && current_.value==1) { activation_may_have_sent_=true; released_native_=false; }
    }
  }
  uint16_t last_sent_reg()const{return last_sent_reg_;}
  uint16_t last_sent_value()const{return last_sent_value_;}
  uint64_t watchdog_at()const{return watchdog_at_;}
  uint64_t lease_at()const{return lease_at_;}
  uint64_t reg_attempt(size_t i)const{return attempts_.at(i);}
  uint64_t reg_ack(size_t i)const{return acks_.at(i);}
  void written(uint64_t now) {
    if (!inflight_ || !current_.write) { failed(); return; }
    ++ack_writes_; int i=reg_index(current_.reg); if(i>=0) ++acks_[i];
    if(current_.reg==1100 && current_.value==1) { activation_may_have_sent_=true; released_native_=false; }
    if (current_.reg==1101) watchdog_at_=now;
    inflight_=false;
    if (stopping_ && !stop_started_) { start_stop(); return; }
    finish();
  }
  template<class Values> void read(const Values &values,uint64_t now) {
    if (!inflight_ || current_.write || values.size()!=current_.count) { failed(); return; }
    const Op p=current_; inflight_=false;
    if (stopping_ && !stop_started_) { start_stop(); return; }
    if (p.count==block_count()) {
      mode_=values[0]; mode_at_=now; control_side_=values[4];
      if (stopping_) { stop_from_mode(); return; }
      if (p.check) {
        if (mismatch(1100,1,mode_) || mismatch(1101,WATCHDOG_S,values[1]) ||
            mismatch(1104,grid_side_?2:1,values[4]) ||
            (grid_side_ ? (mismatch(1106,0,values[6]) || mismatch(1111,0,values[11]))
                        : (mismatch(1105,2,values[5]) || mismatch(1109,p.value,values[9])))) {
          fault_=true; request_stop("READBACK_MISMATCH"); return;
        }
        confirmed_=decode(p.value); ++verified_reads_; finish(); return;
      }
      if (mode_!=0) { mismatch(1100,0,mode_); fault_=true; stop_reason_="FOREIGN_MODE"; state_="UNCERTAIN"; queue_.clear(); return; }
      // Stage from fresh words, not cached HA states. Activation last,
      // and the first nonzero command strictly after 1100=1 readback.
      if (values[1]!=WATCHDOG_S) pair(1101,WATCHDOG_S);
      else watchdog_at_=now;
      if (grid_side_) {
        // Candidate total-grid zero only; 1105 is a battery submode.
        // Set parameters while Remote is confirmed off; activation last.
        if (values[4]!=2) pair(1104,2);
        if (values[6]!=0) pair(1106,0);
        if (values[9]!=0) pair(1109,0); // leave no stale battery target
        if (values[11]!=0) pair(1111,0);
      } else {
        if (values[4]!=1) pair(1104,1);
        if (values[5]!=2) pair(1105,2);
        if (values[9]!=0) pair(1109,0);
      }
      pair(1100,1);
      if (!grid_side_ && wanted_) pair(1109,encode(wanted_));
      queue_.push_back({1100,0,block_count(),false,true});
      return;
    }
    const uint16_t raw=values[0];
    if (p.reg==1100) { mode_=raw; mode_at_=now; }
    if (foreign_observing_) {
      finish_foreign_observation(p.reg==1100 && raw==0);
      return;
    }
    if (stopping_ && !p.check) { stop_from_mode(); return; }
    if (!p.check || mismatch(p.reg,p.value,raw)) {
      fault_=true;
      if (stopping_) { queue_.clear(); state_="UNCERTAIN"; }
      else request_stop("READBACK_MISMATCH");
      return;
    }
    if (p.reg==1109) confirmed_=decode(raw);
    ++verified_reads_;
    finish();
  }
  const std::string &owner()const{return owner_;}
  const std::string &state()const{return state_;}
  int sequence()const{return seq_;}
  int wanted()const{return wanted_;}
  int confirmed()const{return confirmed_;}
  uint16_t mode()const{return mode_;}
  uint64_t mode_at()const{return mode_at_;}
  uint64_t writes()const{return ack_writes_;}
  uint64_t uncertain_writes()const{return uncertain_writes_;}
  uint64_t verified_reads()const{return verified_reads_;}
  bool stopping()const{return stopping_;}
 private:
  static int reg_index(uint16_t r) {
    const uint16_t regs[]={1100,1101,1104,1105,1109,1106,1111};
    for(int i=0;i<7;++i) if(regs[i]==r) return i;
    return -1;
  }
  uint16_t block_count() const { return grid_side_ ? 12 : 10; }
  static uint16_t encode(int word){return uint16_t(word);}
  static int decode(uint16_t raw) { return raw>=32768 ? int(raw)-65536 : int(raw); }
  bool lease_live(uint64_t now) const {
    return now>=lease_at_ && now-lease_at_<LEASE_MS;
  }
  bool pending_live(uint64_t now) const {
    return busy() && !stopping_ && !fault_ && (state_=="ENTERING" || state_=="APPLYING") &&
           lease_live(now);
  }
  bool mismatch(uint16_t reg,uint16_t expected,uint16_t actual) {
    if (reg==1101 ? (actual>0 && actual<=expected) : actual==expected) return false;
    if (!mismatch_register_) {
      mismatch_register_=reg; mismatch_expected_=expected; mismatch_actual_=actual;
    }
    return true;
  }
  void reduce_pending(int word) {
    wanted_=word;
    // Before the initial native snapshot has returned, staging will use wanted_.
    if (op().count==10 && !op().check) return;
    int before=unverified_word();
    for (auto it=queue_.begin(); it!=queue_.end(); ++it) {
      if (it->reg!=1109) continue;
      if (it->write && it->value!=0) {
        // Only an unstarted final FC16+FC03 pair can be replaced. Retain
        // any preceding zero stage, including on a direction reversal.
        if (word==before) queue_.erase(it,it+2);
        else it->value=(it+1)->value=encode(word);
        return;
      }
      before=decode(it->value);
    }
    // A started command must still verify against its original value.
    // Replace the queued final check, or append after an in-flight one.
    if (!queue_.empty()) queue_.pop_back();
    pair(1109,encode(word));
    queue_.push_back({1100,0,block_count(),false,true});
  }
  void pair(uint16_t reg,uint16_t value) {
    queue_.push_back({reg,value,1,true,false});
    queue_.push_back({reg,value,1,false,true});
  }
  uint64_t progress() const { return ack_writes_+verified_reads_; }
  void renew_lease(uint64_t now) { lease_at_=now; lease_progress_=progress(); }
  void request_stop(const char *reason) {
    if (state_=="UNCERTAIN" || stopping_) return;
    stop_reason_=reason;
    stopping_=true; stop_started_=false; state_="STOPPING"; queue_.clear();
    if (!inflight_) start_stop();
  }
  void start_stop() {
    queue_.clear(); stop_started_=true;
    queue_.push_back({1100,0,1,false,false});
  }
  void stop_from_mode() {
    if (mode_==0) { finish(); return; }
    if (mode_!=1 || !activation_may_have_sent_) { state_="UNCERTAIN"; fault_=true; return; }
    pair(1100,0);
  }
  void finish_foreign_observation(bool native) {
    foreign_observing_=false; stopping_=false; queue_.clear();
    if (native) { ++verified_reads_; state_="NATIVE"; }
    else { state_="UNCERTAIN"; fault_=true; }
  }
  void finish() {
    if (!queue_.empty()) return;
    if (stopping_) {
      if (mode_!=0) { state_="UNCERTAIN"; fault_=true; return; }
      state_="NATIVE"; stopping_=false; // owner retained until explicit release/new boot
    } else state_="ACTIVE";
  }
  std::array<uint64_t,7> attempts_{},acks_{};
  std::deque<Op> queue_;
  Op current_{};
  bool operator_normal_owner_{},released_native_{},foreign_observing_{},grid_side_{};
  const char *stop_reason_{"NONE"};
  uint64_t lease_progress_{};
  bool inflight_{},stopping_{},stop_started_{},fault_{},activation_may_have_sent_{};
  std::string owner_,state_{"IDLE"};
  int seq_{},wanted_{},confirmed_{};
  uint16_t mode_{65535},control_side_{65535},last_sent_reg_{},last_sent_value_{};
  uint16_t mismatch_register_{},mismatch_expected_{},mismatch_actual_{};
  uint64_t lease_at_{},watchdog_at_{},mode_at_{},ack_writes_{},uncertain_writes_{},verified_reads_{};
};
} // namespace ems_remote_power
