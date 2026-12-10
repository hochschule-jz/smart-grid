#ifndef HOUSE_C_EV_REMOTE_CONTROL_H
#define HOUSE_C_EV_REMOTE_CONTROL_H

#include "navigation.h"
#include <string.h>

namespace EvCar {

enum class Command : uint8_t { None, Invalid, Start, Stop, Reset, Status, Heartbeat };
enum class Reply : uint8_t { Accepted, InvalidCommand, AlreadyStarted, ResetRequired };
enum class ControlMode : uint8_t { Idle, Active, Stopped, LinkLost };

constexpr uint16_t HeartbeatTimeoutMs = 2000;

class CommandLine {
 public:
  Command receive(char byte, uint32_t now) {
    if (length_ && now - lastByteAt_ >= 500) discard_ = true;
    lastByteAt_ = now;
    if (byte == '\n') {
      Command command = Command::None;
      if (discard_) {
        command = Command::Invalid;
      } else {
        if (length_ && line_[length_ - 1] == '\r') --length_;
        if (length_) {
          line_[length_] = '\0';
          command = parse();
        }
      }
      length_ = 0;
      discard_ = false;
      return command;
    }

    if (length_ == sizeof(line_) - 1 || ((byte < 'A' || byte > 'Z') && byte != '\r')) {
      discard_ = true;
    } else if (!discard_) {
      line_[length_++] = byte;
    }
    return Command::None;
  }

 private:
  Command parse() const {
    if (strcmp(line_, "START") == 0) return Command::Start;
    if (strcmp(line_, "STOP") == 0) return Command::Stop;
    if (strcmp(line_, "RESET") == 0) return Command::Reset;
    if (strcmp(line_, "STATUS") == 0) return Command::Status;
    if (strcmp(line_, "HEARTBEAT") == 0) return Command::Heartbeat;
    return Command::Invalid;
  }

  char line_[13];
  uint32_t lastByteAt_ = 0;
  uint8_t length_ = 0;
  bool discard_ = false;
};

class RemoteControl {
 public:
  RemoteControl(Navigator &navigator, const Config &config) : navigator_(navigator), config_(config) {}

  ControlMode mode() const { return mode_; }
  bool active() const {
    return mode_ == ControlMode::Active && navigator_.state() != State::Parked &&
           navigator_.state() != State::Error;
  }

  bool expire(uint32_t now) {
    if (!active() || now - lastHeartbeatAt_ < HeartbeatTimeoutMs) return false;
    mode_ = ControlMode::LinkLost;
    navigator_ = Navigator(config_);
    return true;
  }

  Reply run(Command command, uint32_t now) {
    switch (command) {
      case Command::Start:
        if (active()) return Reply::AlreadyStarted;
        if (mode_ != ControlMode::Idle || navigator_.state() != State::Ready) return Reply::ResetRequired;
        mode_ = ControlMode::Active;
        lastHeartbeatAt_ = now;
        return Reply::Accepted;
      case Command::Stop:
        if (mode_ != ControlMode::LinkLost) mode_ = ControlMode::Stopped;
        navigator_ = Navigator(config_);
        return Reply::Accepted;
      case Command::Reset:
        navigator_ = Navigator(config_);
        mode_ = ControlMode::Idle;
        return Reply::Accepted;
      case Command::Heartbeat:
        if (active()) lastHeartbeatAt_ = now;
        return Reply::Accepted;
      case Command::Status:
        return Reply::Accepted;
      default:
        return Reply::InvalidCommand;
    }
  }

 private:
  Navigator &navigator_;
  const Config &config_;
  ControlMode mode_ = ControlMode::Idle;
  uint32_t lastHeartbeatAt_ = 0;
};

}  // namespace EvCar

#endif
