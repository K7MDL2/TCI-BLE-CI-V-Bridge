// SPDX-License-Identifier: GPL-3.0-or-later
#include "tuner_link.h"
#include <cassert>

namespace {

// Steps the link at 5 ms like the firmware loop. The tuner is modelled by two callbacks
// that return the LED levels for the current time.
struct Bench {
    TunerLink link;
    uint32_t now = 1000;
    uint32_t tuneLowStart = 0;
    uint32_t tuneLowEnd = 0;

    template <typename TuneLed, typename SwrLed>
    void run(uint32_t ms, TuneLed tuneLed, SwrLed swrLed) {
        for (uint32_t end = now + ms; now < end; now += 5) link.update(now, tuneLed(now), swrLed(now));
    }
};

}  // namespace

int main() {
    // Good tune: pulse, tuner LED on for 1.5 s, then solid 1.5 LED.
    {
        Bench b;
        assert(b.link.requestTune(b.now) && !b.link.requestTune(b.now));
        uint32_t pulseStart = 0, pulseEnd = 0, tuneOn = 0;
        auto tuneLed = [&](uint32_t t) { return pulseEnd && t >= pulseEnd + 100 && t < pulseEnd + 1600; };
        auto swrLed = [&](uint32_t t) { return t >= pulseEnd + 1600 && pulseEnd != 0; };
        for (int i = 0; i < 600; ++i) {
            const bool low = b.link.tunePinLow();
            if (low && !pulseStart) pulseStart = b.now;
            if (!low && pulseStart && !pulseEnd) pulseEnd = b.now;
            b.run(5, tuneLed, swrLed);
            if (tuneLed(b.now)) tuneOn = b.now;
        }
        assert(pulseStart && pulseEnd);
        assert(pulseEnd - pulseStart >= 150 && pulseEnd - pulseStart < 200);
        assert(pulseStart - 1000 >= 300);
        assert(tuneOn != 0);
        assert(b.link.takeResult() == TunerLink::Result::Success);
        assert(!b.link.busy() && !b.link.tunePinLow());
    }

    // Tuner never lights the tune LED (no RF): the tune fails and the pin is released.
    {
        Bench b;
        assert(b.link.requestTune(b.now));
        b.run(4000, [](uint32_t) { return false; }, [](uint32_t) { return false; });
        assert(b.link.takeResult() == TunerLink::Result::Failed);
        assert(!b.link.busy() && !b.link.tunePinLow());
    }

    // Tune finishes with the 1.5 LED off: SWR is above 2.2, so it is a failure.
    {
        Bench b;
        assert(b.link.requestTune(b.now));
        uint32_t base = 0;
        auto tuneLed = [&](uint32_t t) { return base && t >= base && t < base + 1000; };
        for (int i = 0; i < 800 && !base; ++i) {
            if (b.link.state() == TunerLink::State::WaitStart) base = b.now + 50;
            b.run(5, tuneLed, [](uint32_t) { return false; });
        }
        b.run(3000, tuneLed, [](uint32_t) { return false; });
        assert(b.link.takeResult() == TunerLink::Result::Failed);
    }

    // A dim (modulated) 1.5 LED is classified as 1.5-2.2:1 and counts as success.
    {
        Bench b;
        assert(b.link.requestTune(b.now));
        uint32_t base = 0;
        auto tuneLed = [&](uint32_t t) { return base && t >= base && t < base + 500; };
        auto dim = [&](uint32_t t) { return base && t >= base + 500 && (t / 5) % 2 == 0; };
        for (int i = 0; i < 800 && !base; ++i) {
            if (b.link.state() == TunerLink::State::WaitStart) base = b.now + 50;
            b.run(5, tuneLed, dim);
        }
        b.run(3000, tuneLed, dim);
        assert(b.link.takeResult() == TunerLink::Result::Success);
        assert(b.link.swr() == TunerLink::Swr::Between15And22);
    }

    // The tune pin is never held low longer than the pulse, even if the tuner hangs.
    {
        Bench b;
        assert(b.link.requestTune(b.now));
        uint32_t lowMs = 0;
        for (int i = 0; i < 4000; ++i) {
            if (b.link.tunePinLow()) lowMs += 5;
            b.run(5, [](uint32_t) { return true; }, [](uint32_t) { return false; });
        }
        assert(lowMs <= 200);
        assert(b.link.takeResult() == TunerLink::Result::Failed);  // tune LED stuck on: max time
    }

    // Bypass is a bounded pulse, refused while tuning, and abort releases everything.
    {
        Bench b;
        assert(b.link.requestBypass(b.now) && b.link.bypassPinLow());
        b.run(300, [](uint32_t) { return false; }, [](uint32_t) { return false; });
        assert(!b.link.bypassPinLow());
        assert(b.link.requestTune(b.now) && !b.link.requestBypass(b.now));
        b.run(400, [](uint32_t) { return false; }, [](uint32_t) { return false; });
        assert(b.link.tunePinLow());
        b.link.abort();
        assert(!b.link.tunePinLow() && !b.link.busy());
    }
    return 0;
}
