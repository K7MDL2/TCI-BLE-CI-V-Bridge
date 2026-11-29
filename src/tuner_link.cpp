// SPDX-License-Identifier: GPL-3.0-or-later
#include "tuner_link.h"

bool TunerLink::requestTune(uint32_t now) {
    if (busy() || bypassPulse_) return false;
    result_ = Result::None;
    state_ = State::Settling;
    deadline_ = now + timing_.settleMs;
    return true;
}

bool TunerLink::requestBypass(uint32_t now) {
    if (busy() || bypassPulse_) return false;
    bypassPulse_ = true;
    bypassUntil_ = now + timing_.pulseMs;
    return true;
}

void TunerLink::abort() {
    state_ = State::Idle;
    tunePulse_ = false;
    result_ = Result::None;
}

void TunerLink::finish(Result result) {
    state_ = State::Idle;
    tunePulse_ = false;
    result_ = result;
}

TunerLink::Result TunerLink::takeResult() {
    const Result result = result_;
    result_ = Result::None;
    return result;
}

void TunerLink::updateDuty(uint32_t now, bool swrLed) {
    if (!windowActive_) {
        windowActive_ = true;
        windowStart_ = now;
        highCount_ = 0;
        sampleCount_ = 0;
    }
    ++sampleCount_;
    if (swrLed) ++highCount_;
    if (now - windowStart_ < timing_.dutyWindowMs) return;
    windowActive_ = false;
    // Pin 6 is solid below 1.5:1, dim (modulated) from 1.5 to 2.2:1, and off above that.
    const uint32_t percent = highCount_ * 100 / sampleCount_;
    swr_ = percent >= 85 ? Swr::Below15 : percent >= 15 ? Swr::Between15And22 : Swr::Above22;
}

void TunerLink::update(uint32_t now, bool tuneLed, bool swrLed) {
    updateDuty(now, swrLed);
    if (bypassPulse_ && reached(now, bypassUntil_)) bypassPulse_ = false;

    switch (state_) {
        case State::Idle:
            break;
        case State::Settling:
            if (reached(now, deadline_)) {
                tunePulse_ = true;
                deadline_ = now + timing_.pulseMs;
                state_ = State::Pulsing;
            }
            break;
        case State::Pulsing:
            if (reached(now, deadline_)) {
                tunePulse_ = false;
                deadline_ = now + timing_.startTimeoutMs;
                state_ = State::WaitStart;
            }
            break;
        case State::WaitStart:
            if (tuneLed) {
                state_ = State::Tuning;
                tuneStarted_ = now;
            } else if (reached(now, deadline_)) {
                finish(Result::Failed);  // no RF, or the tuner ignored the pulse
            }
            break;
        case State::Tuning:
            if (!tuneLed) {
                state_ = State::Confirming;
                confirmFrom_ = now;
                windowActive_ = false;  // judge SWR only from samples after the cycle ended
                swr_ = Swr::Unknown;
            } else if (now - tuneStarted_ > timing_.maxTuneMs) {
                finish(Result::Failed);
            }
            break;
        case State::Confirming:
            if (tuneLed) {
                state_ = State::Tuning;
            } else if (reached(now, confirmFrom_ + timing_.endConfirmMs + 2 * timing_.dutyWindowMs)) {
                finish(swr_ == Swr::Below15 || swr_ == Swr::Between15And22 ? Result::Success : Result::Failed);
            }
            break;
    }
}

const char* TunerLink::stateName(State state) {
    switch (state) {
        case State::Idle: return "idle";
        case State::Settling: return "settling";
        case State::Pulsing: return "pulsing";
        case State::WaitStart: return "wait_start";
        case State::Tuning: return "tuning";
        case State::Confirming: return "confirming";
    }
    return "invalid";
}

const char* TunerLink::swrName(Swr swr) {
    switch (swr) {
        case Swr::Unknown: return "unknown";
        case Swr::Below15: return "<1.5";
        case Swr::Between15And22: return "1.5-2.2";
        case Swr::Above22: return ">2.2";
    }
    return "invalid";
}
