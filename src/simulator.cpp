// SPDX-License-Identifier: GPL-3.0-or-later
#include "simulator.h"
#include <cmath>

bool Simulator::rfPresent() const {
    return forward_ >= 0.05f;
}

bool Simulator::ampPath() const {
    return state_ == State::Off || state_ == State::Ready || state_ == State::WaitQuiet;
}

bool Simulator::paPtt() const {
    return ptt_ && (state_ == State::Off || state_ == State::Ready || state_ == State::WaitQuiet);
}

bool Simulator::setPower(bool on) {
    if (on == (state_ != State::Off)) return false;
    // Power changes in this model require quiet; unexpected power loss is not simulated.
    if (!quiet()) return false;
    state_ = on ? State::Ready : State::Off;
    return true;
}

bool Simulator::setPtt(bool on) {
    ptt_ = on;
    advance();
    return true;
}

bool Simulator::setPowerReadings(float forward, float reflected) {
    if (!std::isfinite(forward) || !std::isfinite(reflected) ||
        forward < 0 || reflected < 0 || reflected > forward) return false;
    forward_ = forward;
    reflected_ = reflected;
    advance();
    return true;
}

bool Simulator::startTune() {
    if (state_ != State::Ready) return false;
    state_ = State::WaitQuiet;
    advance();
    return true;
}

bool Simulator::cancelTune() {
    if (state_ != State::WaitQuiet) return false;
    state_ = State::Ready;
    return true;
}

bool Simulator::finishTune(bool success) {
    if (state_ != State::Tuning) return false;
    tuneSucceeded_ = success;
    state_ = State::WaitEndQuiet;
    advance();
    return true;
}

bool Simulator::resetFault() {
    if (state_ != State::Fault || !quiet()) return false;
    state_ = State::Ready;
    return true;
}

void Simulator::advance() {
    if (!quiet()) return;
    if (state_ == State::WaitQuiet) {
        state_ = State::Tuning;
    } else if (state_ == State::WaitEndQuiet) {
        state_ = tuneSucceeded_ ? State::Ready : State::Fault;
    }
}

const char* Simulator::stateName(State state) {
    switch (state) {
        case State::Off: return "off";
        case State::Ready: return "ready";
        case State::WaitQuiet: return "wait_quiet";
        case State::Tuning: return "tuning";
        case State::WaitEndQuiet: return "wait_end_quiet";
        case State::Fault: return "fault";
    }
    return "invalid";
}
