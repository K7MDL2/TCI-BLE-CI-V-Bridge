// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class Simulator {
public:
    enum class State { Off, Ready, WaitQuiet, Tuning, WaitEndQuiet, Fault };

    bool setPower(bool on);
    bool setPtt(bool on);
    bool setPowerReadings(float forward, float reflected);
    bool startTune();
    bool cancelTune();
    bool finishTune(bool success);
    bool resetFault();

    State state() const { return state_; }
    bool ptt() const { return ptt_; }
    float forward() const { return forward_; }
    float reflected() const { return reflected_; }
    bool rfPresent() const;
    bool ampPath() const;
    bool paPtt() const;
    bool controlledPtt() const { return state_ != State::Off; }
    bool tuning() const { return state_ == State::Tuning || state_ == State::WaitEndQuiet; }
    bool fault() const { return state_ == State::Fault; }
    static const char* stateName(State state);

private:
    void advance();
    bool quiet() const { return !ptt_ && !rfPresent(); }

    State state_ = State::Off;
    bool ptt_ = false;
    float forward_ = 0;
    float reflected_ = 0;
    bool tuneSucceeded_ = false;
};
