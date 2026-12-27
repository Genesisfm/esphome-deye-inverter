// P2 observation-only receiver. Never an admission/safety authority.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <algorithm>
namespace ems_p2 {
struct Role { const char *name; const char *unit; double min,max; int kind; };
inline constexpr std::array<Role,27> roles{{
  {"pack1_current","A",-400,400.0,0},
  {"pack1_temp_1","°C",-40,80.0,0},
  {"pack1_temp_2","°C",-40,80.0,0},
  {"pack1_alarm","",0,4294967295.0,3},
  {"pack1_cell_min","V",1,5.0,0},
  {"pack1_cell_max","V",1,5.0,0},
  {"pack1_celblok_age","s",0,30.0,1},
  {"pack1_celblok_online","",0,1.0,2},
  {"pack1_runtimeblok_age","s",0,30.0,1},
  {"pack1_runtimeblok_online","",0,1.0,2},
  {"pack1_charge_mos","",0,1.0,2},
  {"pack1_discharge_mos","",0,1.0,2},
  {"pack2_current","A",-400,400.0,0},
  {"pack2_temp_1","°C",-40,80.0,0},
  {"pack2_temp_2","°C",-40,80.0,0},
  {"pack2_alarm","",0,4294967295.0,3},
  {"pack2_cell_min","V",1,5.0,0},
  {"pack2_cell_max","V",1,5.0,0},
  {"pack2_celblok_age","s",0,30.0,1},
  {"pack2_celblok_online","",0,1.0,2},
  {"pack2_runtimeblok_age","s",0,30.0,1},
  {"pack2_runtimeblok_online","",0,1.0,2},
  {"pack2_charge_mos","",0,1.0,2},
  {"pack2_discharge_mos","",0,1.0,2},
  {"p1_l1","A",0,1000.0,0},
  {"p1_l2","A",0,1000.0,0},
  {"p1_l3","A",0,1000.0,0},
}};
struct Sample {double value{}; int64_t reported{}; bool valid{};};
struct Frame {std::string token; int64_t captured{}; std::array<Sample,roles.size()> rows{};};
inline bool token_valid(const std::string &s) {
  if(s.size()!=32) return false;
  for(char c:s) if(!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
  return true;
}
inline bool sample_valid(const Role &role, const Sample &s,int64_t capture) {
  return s.valid && s.reported>0 && s.reported<=capture && std::isfinite(s.value) &&
         s.value>=role.min && s.value<=role.max &&
         (role.kind!=2 || s.value==0 || s.value==1) &&
         (role.kind!=3 || std::floor(s.value)==s.value);
}
class Receiver {
 public:
  // Receiver time is monotonic. UTC is used for source age, not lease authority.
  // Never make an old reported sample younger on a repeated HA message.
  bool accept(const Frame &f,int64_t wall,uint64_t mono) {
    if (!token_valid(f.token) || f.captured<=0 || wall<=0 ||
        (f.captured>wall && f.captured-wall>1) ||
        wall-f.captured>=12 || f.captured<=highest_capture_ ||
        f.token==last_token_) return false;
    // The real HA/ESP second-granularity clocks can straddle a second
    // boundary. For diagnostic observations only, tolerate exactly one
    // second of lead, counting two seconds of age instead of negative age.
    // Keep the 12/30 s cutoffs, original reports and monotonic receive time.
    // This is NOT a qualified physical lease or authorization clock.
    initial_age_=wall<f.captured?2:wall-f.captured;
    highest_capture_=f.captured; last_token_=f.token;
    frame_=f; received_=mono; wall_at_receive_=wall; present_=true;
    return true;
  }
  void invalidate() {present_=false;}
  bool present() const {return present_;}
  const Frame &frame() const {return frame_;}
  // Conservatively account for elapsed receiver time even on a wall-clock setback.
  double age(size_t i,int64_t wall,uint64_t mono) const {
    if(!present_ || mono<received_ || wall<wall_at_receive_ ||
       !sample_valid(roles[i],frame_.rows[i],frame_.captured)) return -1;
    const auto &s=frame_.rows[i];
    double elapsed=std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0);
    return double(frame_.captured-s.reported)+initial_age_+elapsed+(roles[i].kind==1?s.value:0);
  }
  bool snapshot_current(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    return present_ && heartbeat==frame_.token && wall>=wall_at_receive_ &&
           mono>=received_ && double(initial_age_)+
           std::max(double(wall-wall_at_receive_),double(mono-received_)/1000.0)<12;
  }
  bool complete(int64_t wall,uint64_t mono,const std::string &heartbeat) const {
    if(!snapshot_current(wall,mono,heartbeat)) return false;
    for(size_t i=0;i<roles.size();++i) {
      const auto a=age(i,wall,mono);
      // Binary states follow the independent frame age; they need not change
      // value every report. Numeric source age follows existing #264/P1 policy.
      if(a<0 || (roles[i].kind!=2 && a>=30)) return false;
    }
    return true;
  }
 private:
  Frame frame_{};
  std::string last_token_;
  int64_t highest_capture_{},wall_at_receive_{},initial_age_{};
  uint64_t received_{};
  bool present_{};
};
} // namespace ems_p2
