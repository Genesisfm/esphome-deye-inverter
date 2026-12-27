#!/usr/bin/env python3
"""M1c conditional RTU fence experiment, ONLY for isolated host/PTY source trees."""
import argparse
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from patch_esphome_2026_12_2 import patch, once


def fence(root):
    # Reuse M1a exact blob validation + pre-wire patch. Refuse any other source.
    patch(root)
    directory = Path(root) / "esphome/components/modbus"
    h = (directory / "modbus.h").read_text()
    c = (directory / "modbus.cpp").read_text()
    h = once(h, "  ModbusClientHub() = default;", """  ModbusClientHub() = default;
  // Bench-only: a synthetic complete-response limit, NOT an inverter setting.
  // This method is deliberately unavailable in non-host builds.
#if defined(USE_HOST) && defined(EMS_REMOTE_TRANSPORT_BENCH)
  bool enable_bench_response_fence(uint32_t max_complete_ms) {
    if (!max_complete_ms || bench_bound_ms_ || waiting_for_response_ ||
        !tx_buffer_.empty() || last_send_ != 0) return false;
    bench_bound_ms_ = max_complete_ms;
    return true;
  }
  uint64_t bench_fault_epoch() const { return bench_fault_epoch_; }
#endif
#ifndef USE_HOST
  // Explicit supervised P2 only. The configured RTU timeout is an acceptance
  // cutoff, NOT a proved upper bound on the inverter's physical reply time.
  bool enable_p2_trial_response_fence() {
    if (bench_bound_ms_ || waiting_for_response_ || !tx_buffer_.empty() ||
        !rx_buffer_.empty() || last_send_ != 0 || !send_wait_time_us_) return false;
    bench_bound_ms_ = (send_wait_time_us_ + 999) / 1000;
    return true;
  }
  uint64_t p2_trial_fault_epoch() const { return bench_fault_epoch_; }
  uint32_t p2_trial_completion_ms() const {
    // Per-frame software cutoff plus conservative queue/wire allowance.
    // Actual queue admission is rechecked immediately before the wire.
    return bench_bound_ms_ ? bench_bound_ms_ + 1000 : 0;
  }
#endif""")
    h = once(h, "  uint32_t send_wait_time_us_{2000000};", """  // Disabled unless the isolated host test explicitly supplies a synthetic
  // hard completion bound. Successful responses assume one reply per request.
  uint32_t bench_bound_ms_{0};
  uint64_t bench_complete_by_{0}, bench_drain_until_{0}, bench_fault_epoch_{0};
  bool bench_hard_expired_() const {
    return bench_bound_ms_ && bench_complete_by_ && millis_64() >= bench_complete_by_;
  }
  void bench_fault_() {
    if (bench_bound_ms_ && bench_fault_epoch_ != UINT64_MAX) ++bench_fault_epoch_;
  }

  uint32_t send_wait_time_us_{2000000};""")
    c = once(c, """  if (this->waiting_for_response_ &&
      this->last_receive_check_ - this->last_send_ > this->last_send_tx_offset_ + this->send_wait_time_us_) {""",
    """  if (this->waiting_for_response_ &&
      (this->last_receive_check_ - this->last_send_ > this->last_send_tx_offset_ + this->send_wait_time_us_ ||
       this->bench_hard_expired_())) {""")
    c = once(c, """  if (!this->rx_buffer_.empty() && this->rx_buffer_[0] == cmd->frame.address()) {""",
    """  if (!this->bench_hard_expired_() && !this->rx_buffer_.empty() &&
      this->rx_buffer_[0] == cmd->frame.address()) {""")
    c = once(c, """  this->waiting_for_response_ = false;
  this->sweep_needed_ = true;
  cmd->timed_out();""",
    """  if (this->bench_bound_ms_) {
    // Before callback/retry: withhold ALL transmissions until the old
    // complete-response horizon. RX processing and the queue remain active.
    this->bench_drain_until_ = this->bench_complete_by_;
    this->bench_fault_();
  }
  this->waiting_for_response_ = false;
  this->sweep_needed_ = true;
  cmd->timed_out();""")
    c = once(c, """bool ModbusClientHub::tx_blocked() { return this->waiting_for_response_ || this->Modbus::tx_blocked(); }""",
    """bool ModbusClientHub::tx_blocked() {
  return this->waiting_for_response_ ||
         (this->bench_bound_ms_ && millis_64() < this->bench_drain_until_) ||
         this->Modbus::tx_blocked();
}""")
    c = once(c, """void ModbusClientHub::process_modbus_server_frame(uint8_t address, std::span<const uint8_t> pdu) {""",
    """// Bench shape discrimination (not correlation when two shapes are equal).
static uint16_t bench_u16(std::span<const uint8_t> bytes, size_t offset) {
  return (uint16_t(bytes[offset]) << 8) | bytes[offset + 1];
}
static bool bench_request_supported(uint8_t address, std::span<const uint8_t> request) {
  if (!address || address > 247 || request.empty()) return false;
  if (request[0] == 3 || request[0] == 4)
    return request.size() == 5 && bench_u16(request, 3) > 0 && bench_u16(request, 3) <= 125;
  if (request[0] == 6) return request.size() == 5;
  if (request[0] == 16 && request.size() >= 6) {
    const auto count = bench_u16(request, 3);
    return count > 0 && count <= 123 && request[5] == count * 2u &&
           request.size() == 6u + count * 2u;
  }
  return false;
}
static bool bench_response_matches(uint8_t address, std::span<const uint8_t> request,
                                   std::span<const uint8_t> reply) {
  if (!bench_request_supported(address, request) || reply.empty()) return false;
  if (reply[0] == (request[0] | 0x80u)) return reply.size() == 2; // error, NOT success
  if (reply[0] != request[0]) return false;
  if (request[0] == 3 || request[0] == 4) {
    const size_t count = bench_u16(request, 3) * 2u;
    return reply.size() == count + 2u && reply[1] == count;
  }
  // FC06 echo incl. value; FC16 echo only start/count.
  return reply.size() == 5 && std::equal(reply.begin(), reply.end(), request.begin());
}

void ModbusClientHub::process_modbus_server_frame(uint8_t address, std::span<const uint8_t> pdu) {""")
    c = once(c, """  if (cmd == nullptr) {
    ESP_LOGW(TAG,
             "Received unexpected frame from address""",
    """  if (cmd == nullptr) {
    // During drain discard, never publish or attach to a later request.
    // Outside drain an unsolicited frame is observable evidence of distrust.
    if (this->bench_bound_ms_ && millis_64() >= this->bench_drain_until_)
      this->bench_fault_();
    ESP_LOGW(TAG,
             "Received unexpected frame from address""")
    c = once(c, """    cmd->interrupt();
    return;
  }

  if (cmd->state == FrameState::INTERRUPTED || cmd->state == FrameState::INTERRUPTED_RETIRED) {""",
    """    cmd->interrupt();
    this->bench_fault_();
    return;
  }

  if (this->bench_bound_ms_ &&
      (this->bench_hard_expired_() || !bench_response_matches(address, cmd->frame.pdu(), pdu))) {
    cmd->interrupt();
    this->bench_fault_();
    return;
  }

  if (cmd->state == FrameState::INTERRUPTED || cmd->state == FrameState::INTERRUPTED_RETIRED) {""")
    c = once(c, """  bool denied = false;
  if (!this->send_frame_(cmd->frame, cmd->device, &denied)) {""",
    """  if (this->bench_bound_ms_ && !bench_request_supported(cmd->frame.address(), cmd->frame.pdu())) {
    cmd->retire();
    this->sweep_needed_ = true;
    this->bench_fault_();
    return;
  }
  bool denied = false;
  if (!this->send_frame_(cmd->frame, cmd->device, &denied)) {""")
    c = once(c, """  cmd->sent();
  if (cmd->fire_and_forget()) {""",
    """  if (this->bench_bound_ms_) {
    // With no DE pin the driver may still be sending; conservatively include
    // the whole estimated offset. Extra ms covers truncated monotone clock.
    this->bench_complete_by_ = millis_64() + (uint64_t(this->last_send_tx_offset_) + 999) / 1000 +
                              this->bench_bound_ms_ + 1;
  }
  cmd->sent();
  if (cmd->fire_and_forget()) {""")
    c = once(c, """    if (cmd.frame.address() != address)
      continue;
    cmd.retire();""",
    """    if (cmd.frame.address() != address)
      continue;
    if (this->bench_bound_ms_ && cmd.waiting_state()) {
      this->bench_drain_until_ = this->bench_complete_by_;
      this->bench_fault_();
    }
    cmd.retire();""")
    c = once(c, """    if (cmd.device != device)
      continue;
    cmd.silent_retire();""",
    """    if (cmd.device != device)
      continue;
    if (this->bench_bound_ms_ && cmd.waiting_state()) {
      this->bench_drain_until_ = this->bench_complete_by_;
      this->bench_fault_();
    }
    cmd.silent_retire();""")
    c = once(c, """  if (cmd == nullptr) {
    this->waiting_for_response_ = false;
    return;
  }
  if (!this->bench_hard_expired_()""",
    """  if (cmd == nullptr) {
    if (this->bench_bound_ms_) {
      this->bench_drain_until_ = this->bench_complete_by_;
      this->bench_fault_();
    }
    this->waiting_for_response_ = false;
    return;
  }
  if (!this->bench_hard_expired_()""")
    # Keep normal physical idle/turnaround in tx_blocked() after the bound.
    # A same-shape reply beyond the declared bound CAN evade detection.
    (directory / "modbus.h").write_text(h)
    (directory / "modbus.cpp").write_text(c)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_tree")
    fence(parser.parse_args().source_tree)
