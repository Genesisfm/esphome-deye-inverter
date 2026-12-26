#!/usr/bin/env python3
"""Apply only to a clean ESPHome 2026.12.2 source tree. No action on firmware or HA."""
import argparse
import hashlib
from pathlib import Path

EXPECTED = {
    "modbus.h": "220dcf8ab70e54e3002ee93dd9b7bc10624705d9",
    "modbus.cpp": "7fd9f23ee30ae9c9769c1aa3c1a1fc2817e87f25",
}

def git_blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()

def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("ESPHome source anchor absent or ambiguous: " + old[:80])
    return text.replace(old, new, 1)

def patch(root):
    directory = Path(root) / "esphome/components/modbus"
    original = {name: (directory / name).read_bytes() for name in EXPECTED}
    for name, data in original.items():
        if git_blob(data) != EXPECTED[name]:
            raise ValueError("Refusing non-pinned or already modified source: " + name)
    h = original["modbus.h"].decode()
    c = original["modbus.cpp"].decode()
    h = once(h, "class Modbus : public uart::UARTDevice, public Component {",
             "class ModbusClientDevice;\n\nclass Modbus : public uart::UARTDevice, public Component {")
    h = once(h, "  bool send_frame_(const ModbusFrame &frame);",
             "  bool send_frame_(const ModbusFrame &frame, ModbusClientDevice *device = nullptr,\n"
             "                   bool *denied = nullptr);")
    h = once(h, "  virtual void on_sent(std::span<const uint8_t> request_pdu) {}",
             """  virtual void on_sent(std::span<const uint8_t> request_pdu) {}
  // After turnaround and final tx_blocked(), immediately before UART/DE.
  // Nonblocking, loop-thread only; must not call hub methods, mutate the
  // queue or yield. wire_us is a minimum duration, NOT a worst-case bound.
  // Denial retires the READY entry; terminal on_not_sent follows in sweep.
  virtual bool authorize_before_wire(uint8_t, std::span<const uint8_t>, uint64_t) { return true; }""")
    c = once(c, "bool Modbus::send_frame_(const ModbusFrame &frame) {",
             "bool Modbus::send_frame_(const ModbusFrame &frame, ModbusClientDevice *device, bool *denied) {\n"
             "  if (denied != nullptr) *denied = false;")
    c = once(c, """  if (this->tx_blocked()) {
    return false;
  }

  if (this->flow_control_pin_ != nullptr) {""",
             """  if (this->tx_blocked()) {
    return false;
  }

  if (device != nullptr) {
    const uint64_t baud = std::max<uint32_t>(1u, this->parent_->get_baud_rate());
    const uint64_t wire_us = (uint64_t(frame.size()) * this->bits_per_char_ * US_PER_SEC + baud - 1) / baud;
    if (!device->authorize_before_wire(frame.address(), frame.pdu(), wire_us)) {
      if (denied != nullptr) *denied = true;
      return false;
    }
  }

  if (this->flow_control_pin_ != nullptr) {""")
    c = once(c, """  if (!this->send_frame_(cmd->frame)) {
    ESP_LOGV(TAG, "Send deferred for %" PRIu8 ": a frame arrived during the send delay, will retry",
             cmd->frame.address());
    return;
  }""",
             """  bool denied = false;
  if (!this->send_frame_(cmd->frame, cmd->device, &denied)) {
    if (denied) {
      // Only this command. No callbacks until sweep, no retry.
      cmd->retire();
      this->sweep_needed_ = true;
    } else {
      ESP_LOGV(TAG, "Send deferred for %" PRIu8 ": a frame arrived during the send delay, will retry",
               cmd->frame.address());
    }
    return;
  }""")
    for name, content in (("modbus.h", h), ("modbus.cpp", c)):
        (directory / name).write_bytes(content.encode())

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_tree")
    patch(parser.parse_args().source_tree)
