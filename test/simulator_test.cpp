// SPDX-License-Identifier: GPL-3.0-or-later
#include "simulator.h"
#include <cassert>
#include <limits>

int main() {
    Simulator s;
    assert(s.state() == Simulator::State::Off && s.ampPath());
    assert(s.setPtt(true) && s.paPtt());
    assert(!s.setPower(true));
    assert(s.setPtt(false) && s.setPower(true));
    assert(s.setPtt(true) && s.setPowerReadings(5, 1));
    assert(s.startTune() && s.state() == Simulator::State::WaitQuiet);
    assert(s.ampPath() && s.paPtt());
    assert(s.setPtt(false) && s.state() == Simulator::State::WaitQuiet);
    assert(s.setPowerReadings(0, 0) && s.state() == Simulator::State::Tuning);
    assert(!s.ampPath() && !s.paPtt());
    assert(s.setPtt(true) && s.setPowerReadings(5, 0.2f));
    assert(!s.paPtt());
    assert(s.finishTune(true) && s.state() == Simulator::State::WaitEndQuiet);
    assert(s.setPowerReadings(0, 0) && s.state() == Simulator::State::WaitEndQuiet);
    assert(s.setPtt(false) && s.state() == Simulator::State::Ready && s.ampPath());
    assert(s.startTune() && s.finishTune(false));
    assert(s.fault() && !s.ampPath() && !s.paPtt());
    assert(s.setPtt(true) && !s.resetFault());
    assert(s.setPtt(false) && s.resetFault());
    assert(!s.setPowerReadings(1, 2));
    assert(!s.setPowerReadings(std::numeric_limits<float>::quiet_NaN(), 0));
    assert(s.setPtt(true) && s.startTune() && s.cancelTune() && s.state() == Simulator::State::Ready);
    assert(s.setPtt(false) && s.state() == Simulator::State::Ready && !s.cancelTune());
    assert(s.setPower(false) && !s.controlledPtt());
}
