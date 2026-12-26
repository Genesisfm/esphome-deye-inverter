#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>
#include <cinttypes>
#include <cstddef>
#define ESPHOME_LOG_LEVEL 0
#define ESPHOME_LOG_LEVEL_VERBOSE 5
#define ESP_LOGV(...) ((void)0)
inline constexpr uint32_t US_PER_MS=1000, US_PER_SEC=1000000;
inline uint64_t fake_us=100000;
inline bool arrive_during_delay=false, blocked=false;
inline void delayMicroseconds(int32_t n) { fake_us+=n; if(arrive_during_delay) blocked=true; }
inline void delay(int32_t n) { delayMicroseconds(n*1000); }
inline uint32_t micros() { return static_cast<uint32_t>(fake_us); }
namespace esphome::modbus {
enum class ExceptionCode { Dummy };
class ModbusClientHub;
class ModbusClientDevice {
 public:
  ModbusClientDevice(ModbusClientHub *hub,uint8_t addr):parent_(hub),address_(addr){}
  virtual ~ModbusClientDevice()=default;
  virtual bool authorize_before_wire(uint8_t,std::span<const uint8_t>,uint64_t){return true;}
  virtual void on_sent(uint8_t,std::span<const uint8_t>){}
  virtual void on_not_sent(uint8_t,std::span<const uint8_t>){}
  virtual void on_response(uint8_t,std::span<const uint8_t>,std::span<const uint8_t>){}
  virtual bool on_no_response(uint8_t,std::span<const uint8_t>){return false;}
  virtual void on_error(uint8_t,std::span<const uint8_t>,ExceptionCode){}
  bool queue_pdu(std::span<const uint8_t> pdu);
  void clear_tx_queue_for_device();
 protected:
  ModbusClientHub *parent_; uint8_t address_;
};
struct ModbusFrame {
  std::vector<uint8_t> data;
  ModbusFrame(uint8_t addr,std::span<const uint8_t> pdu):data{addr} {
    data.insert(data.end(),pdu.begin(),pdu.end());data.push_back(0);data.push_back(0);
  }
  size_t size() const{return data.size();}
  uint8_t address() const{return data[0];}
  std::span<const uint8_t> pdu() const{return std::span(data).subspan(1,data.size()-3);}
};
enum class FrameState { READY, WAITING, RETIRED };
struct ModbusDeviceCommand {
  ModbusClientDevice *device; ModbusFrame frame; FrameState state=FrameState::READY;
  void retire(){state=FrameState::RETIRED;}
  void silent_retire(){if(state!=FrameState::WAITING)retire();device=nullptr;}
  bool sent(){state=FrameState::WAITING;if(device)device->on_sent(frame.address(),frame.pdu());return true;}
  bool fire_and_forget(){return false;}
  void complete_broadcast(){}
};
struct Pin {void digital_write(bool){}};
struct UART {uint32_t get_baud_rate(){return 9600;}};
class Modbus {
 public:
  std::vector<uint8_t> wire;
  int32_t delay_until=0;
  bool tx_blocked(){return blocked;}
  int32_t tx_delay_remaining(){return std::max<int32_t>(0,delay_until-static_cast<int32_t>(fake_us));}
  void write_array(const uint8_t *data,size_t){wire.push_back(*data);}
  void flush(){}
 protected:
  bool send_frame_(const ModbusFrame &,ModbusClientDevice *device=nullptr,bool *denied=nullptr);
  Pin pin; Pin *flow_control_pin_=&pin;
  UART uart; UART *parent_=&uart;
  uint8_t bits_per_char_=10;
  uint32_t last_send_tx_offset_=0,last_send_=0;
};
class ModbusClientHub:public Modbus {
 public:
  std::deque<ModbusDeviceCommand> tx_buffer_;
  bool sweep_needed_=false,waiting_for_response_=false;
  void send_next_frame_();
  void clear_tx_queue_for_device(ModbusClientDevice *);
  ModbusDeviceCommand *select_next_ready_(){
    if(waiting_for_response_)return nullptr;
    for(auto &c:tx_buffer_)if(c.state==FrameState::READY)return &c;
    return nullptr;
  }
  void sweep() {
    for(auto &c:tx_buffer_)if(c.state==FrameState::RETIRED && c.device)
      c.device->on_not_sent(c.frame.address(),c.frame.pdu());
    std::erase_if(tx_buffer_,[](const auto &c){return c.state==FrameState::RETIRED;});
  }
  bool respond(bool timeout=false,bool wrong=false){
    for(auto &c:tx_buffer_)if(c.state==FrameState::WAITING){
      auto *d=c.device; c.retire(); waiting_for_response_=false;
      if(d){
        if(timeout)return d->on_no_response(c.frame.address(),c.frame.pdu());
        const uint8_t invalid[]={6,0,1,0,2};
        d->on_response(c.frame.address(),c.frame.pdu(),wrong?std::span<const uint8_t>(invalid):c.frame.pdu());
      }
      return false;
    }
    return false;
  }
};
inline bool ModbusClientDevice::queue_pdu(std::span<const uint8_t> pdu){
  parent_->tx_buffer_.push_back({this,ModbusFrame(address_,pdu)});return true;
}
inline void ModbusClientDevice::clear_tx_queue_for_device(){parent_->clear_tx_queue_for_device(this);}
}
