// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Logic for a tuner control interface (currently the LDG RT-11 DB-9 profile). No GPIO access here: the caller samples the
// two LED inputs, calls update(), and drives the open-drain pins from tunePinLow() and
// bypassPinLow(). Control pins act on a momentary ground, and holding the tune pin low
// restarts the tuning cycle, so pulses are always bounded.
class TunerLink {
public:
    struct Timing {
        uint32_t settleMs = 300;       // carrier/relay settling before the tune pulse
        uint32_t pulseMs = 150;        // momentary ground on pin 2 or 3
        uint32_t startTimeoutMs = 2000; // tune LED must light after the pulse (RF needed)
        uint32_t maxTuneMs = 8000;     // manual says tuning takes 0.1 to 3 s
        uint32_t endConfirmMs = 100;   // tune LED must stay off this long
        uint32_t dutyWindowMs = 100;   // averaging window for the 1.5 LED
    };
    enum class Swr { Unknown, Below15, Between15And22, Above22 };
    enum class Result { None, Success, Failed };
    enum class State { Idle, Settling, Pulsing, WaitStart, Tuning, Confirming };

    TunerLink() = default;
    explicit TunerLink(const Timing& timing) : timing_(timing) {}

    bool requestTune(uint32_t now);
    bool requestBypass(uint32_t now);
    void abort();
    void update(uint32_t now, bool tuneLed, bool swrLed);

    bool tunePinLow() const { return tunePulse_; }
    bool bypassPinLow() const { return bypassPulse_; }
    bool busy() const { return state_ != State::Idle; }
    State state() const { return state_; }
    Swr swr() const { return swr_; }
    Result takeResult();
    static const char* stateName(State state);
    static const char* swrName(Swr swr);

private:
    static bool reached(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }
    void updateDuty(uint32_t now, bool swrLed);
    void finish(Result result);

    Timing timing_;
    State state_ = State::Idle;
    Swr swr_ = Swr::Unknown;
    Result result_ = Result::None;
    bool tunePulse_ = false;
    bool bypassPulse_ = false;
    uint32_t deadline_ = 0;
    uint32_t tuneStarted_ = 0;
    uint32_t bypassUntil_ = 0;
    uint32_t confirmFrom_ = 0;
    uint32_t windowStart_ = 0;
    uint32_t highCount_ = 0;
    uint32_t sampleCount_ = 0;
    bool windowActive_ = false;
};
