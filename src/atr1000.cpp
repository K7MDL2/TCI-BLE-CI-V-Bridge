// SPDX-License-Identifier: GPL-3.0-or-later
#include "atr1000.h"
#include <Preferences.h>
#include <WebSocketsClient.h>
#include <cstring>

namespace atr1000 {
namespace {

constexpr uint32_t kTimeoutMs = 5000;
constexpr uint32_t kPowerFreshMs = 1200;
constexpr uint32_t kBankTimeoutMs = 30000;
constexpr uint32_t kStatusFreshMs = 6000;
constexpr uint32_t kFrequencyIntervalMs = 200;

uint16_t frequencyKHz(uint64_t hz) {
    const uint64_t khz = hz / 1000;
    return khz && khz <= UINT16_MAX ? static_cast<uint16_t>(khz) : 0;
}

uint8_t calibrationBand(uint64_t hz) {
    const uint64_t mhz = hz / 1000000;
    return (mhz >= 1 && mhz <= 30) || (mhz >= 50 && mhz <= 54)
        ? static_cast<uint8_t>(mhz) : 0;
}

struct Input {
    bool enabled;
    bool frequencyOnly;
    bool wifi;
    bool tci;
    bool pttKnown;
    bool transmitting;
    uint64_t frequency;
    antenna_switch::Config bands;
    char host[64];
};

struct Shared {
    bool connected;
    bool frequencyOnly;
    bool bankValid;
    bool confirmed;
    bool bypassConfirmed;
    bool preserveBypass;
    bool recoveryError;
    uint8_t antenna;
    uint8_t count;
    uint8_t selected;
    uint16_t forwardTenths;
    uint16_t radioFrequencyKHz;
    uint8_t radioBand;
    uint32_t powerAt;
    uint32_t statusAt;
    Memory memories[kMaxMemories];
    char state[48];
};

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Input input{};
Shared shared{};

Input readInput() {
    Input result;
    portENTER_CRITICAL(&mux);
    result = input;
    portEXIT_CRITICAL(&mux);
    return result;
}

void publish(const Shared& value) {
    portENTER_CRITICAL(&mux);
    shared = value;
    portEXIT_CRITICAL(&mux);
}

enum class Phase {
    Idle, GetAntenna, WaitAntenna, GetStatus, WaitStatus, StartAfterStatus, GetList, WaitList,
    RefreshStatus, WaitRefreshStatus,
    CheckAntenna, WaitCheckAntenna, Ready, Preselect, WaitPreselect,
    Select, ConfirmStatus, WaitConfirmStatus, ConfirmRelay, WaitConfirmRelay,
    ConfirmAntenna, WaitConfirmAntenna, PollAntenna, WaitPollAntenna,
    PollStatus, WaitPollStatus, PollRadio, WaitPollRadio, WaitFrequency, SetBand, WaitBand,
    ModeStatus, WaitModeStatus, ModeRelay, WaitModeRelay,
    ModeAntenna, WaitModeAntenna, ModeDecision, BypassReady
};

enum class Resume : uint8_t { None, Tuned, Bypassed };

struct BypassJournal {
    uint8_t version;
    Resume resume;
    uint8_t antenna;
    char host[64];
};

class Client {
public:
    void run() {
        ws.onEvent([this](WStype_t type, uint8_t* data, size_t length) {
            event(type, data, length);
        });
        ws.setBinaryPayloadLimit(256);
        ws.setReconnectInterval(5000);
        for (;;) {
            const Input current = readInput();
            if (!current.enabled || !current.wifi || !current.host[0]) {
                if (started) ws.disconnect();
                started = false;
                state = {};
                phase = Phase::Idle;
                setState(!current.enabled ? "disabled" :
                         !current.wifi ? "waiting for Wi-Fi" : "tuner host not set");
                publish(state);
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }
            if (state.connected && state.frequencyOnly != current.frequencyOnly) {
                ws.disconnect();
                started = false;
                state = {};
                phase = Phase::Idle;
                publish(state);
            }
            if (!started || strcmp(host, current.host)) {
                if (started) ws.disconnect();
                loadJournal();
                strlcpy(host, current.host, sizeof(host));
                ws.begin(host, 60001, "/", "");
                started = true;
                phase = Phase::Idle;
                state = {};
                setState("connecting");
                publish(state);
            }
            // Connecting can block in the WebSocket library; it must not block TCI handling.
            if (state.connected || !current.transmitting) ws.loop();
            step(readInput());
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }

private:
    friend struct ClientTest;
    WebSocketsClient ws;
    bool started = false;
    char host[64] = {};
    Shared state{};
    Phase phase = Phase::Idle;
    uint32_t deadlineStart = 0;
    uint32_t listStart = 0;
    uint32_t lastPowerRequest = 0;
    uint32_t lastPoll = 0;
    uint32_t lastBankRead = 0;
    uint32_t lastFrequencySend = 0;
    uint8_t antenna = 0;
    uint8_t count = 0;
    uint8_t selected = 0;
    uint8_t target = 0;
    uint16_t frequencyTarget = 0;
    uint8_t bandTarget = 0;
    uint8_t radioTarget = 0;
    bool verifyAfterBand = false;
    BypassJournal journal{};
    bool journalError = false;
    bool modeBypassed = false;
    bool enforceBypass = false;
    uint32_t modeAt = 0;
    enum class ModeAction { None, Bypass, Restore } modeAction = ModeAction::None;
    bool seen[kMaxMemories] = {};
    size_t seenCount = 0;
    Memory records[kMaxMemories] = {};

    void setState(const char* text) { strlcpy(state.state, text, sizeof(state.state)); }

    void loadJournal() {
        journal = {};
        journalError = false;
        Preferences prefs;
        if (!prefs.begin("atr1000", false)) {
            journalError = true;
            Serial.println("ATR-1000: cannot read bypass recovery state");
            return;
        }
        const size_t size = prefs.getBytesLength("bypass");
        if (size && (size != sizeof(journal) ||
                     prefs.getBytes("bypass", &journal, sizeof(journal)) != sizeof(journal) ||
                     journal.version != 1 ||
                     (journal.resume != Resume::Tuned && journal.resume != Resume::Bypassed) ||
                     !std::memchr(journal.host, '\0', sizeof(journal.host)) || !journal.host[0])) {
            journalError = true;
            Serial.println("ATR-1000: invalid bypass recovery state");
        }
        prefs.end();
    }

    bool saveJournal(Resume resume) {
        Preferences prefs;
        if (!prefs.begin("atr1000", false)) return false;
        BypassJournal next{};
        next.version = 1;
        next.resume = resume;
        next.antenna = antenna;
        strlcpy(next.host, host, sizeof(next.host));
        const bool ok = resume == Resume::None
            ? prefs.remove("bypass")
            : prefs.putBytes("bypass", &next, sizeof(next)) == sizeof(next);
        prefs.end();
        if (ok) journal = next;
        return ok;
    }

    void fail(const char* message) {
        Serial.printf("ATR-1000: %s\n", message);
        state.confirmed = false;
        state.bankValid = false;
        state.connected = false;
        setState(message);
        publish(state);
        phase = Phase::Idle;
        ws.disconnect();
    }

    bool send(uint8_t command, const uint8_t* payload = nullptr, size_t length = 0) {
        uint8_t frame[6] = {0xff, command, static_cast<uint8_t>(length)};
        if (length > sizeof(frame) - 3 || (length && !payload)) {
            fail("invalid command payload");
            return false;
        }
        if (length) std::memcpy(frame + 3, payload, length);
        if (!ws.sendBIN(frame, 3 + length)) {
            fail("send failed");
            return false;
        }
        return true;
    }

    void waitFor(Phase next) {
        phase = next;
        deadlineStart = millis();
    }

    void event(WStype_t type, const uint8_t* data, size_t length) {
        if (type == WStype_CONNECTED) {
            state = {};
            state.connected = true;
            state.frequencyOnly = readInput().frequencyOnly;
            state.recoveryError = journalError;
            modeAction = ModeAction::None;
            verifyAfterBand = false;
            enforceBypass = journal.resume != Resume::None;
            phase = Phase::GetAntenna;
            setState("reading antenna");
            publish(state);
            return;
        }
        if (type == WStype_ERROR) {
            fail("WebSocket error");
            return;
        }
        if (type == WStype_DISCONNECTED) {
            state.connected = state.bankValid = state.confirmed = state.bypassConfirmed = false;
            modeAction = ModeAction::None;
            phase = Phase::Idle;
            setState("disconnected");
            publish(state);
            return;
        }
        if (type != WStype_BIN) return;
        // Current tuner firmware reports a one-byte length for this 15-byte calibration payload.
        if (length == 18 && data[0] == 0xff && data[1] == 0x21 && data[2] == 1) return;
        if (length < 3 || data[0] != 0xff || data[2] != length - 3) {
            fail("invalid tuner frame");
            return;
        }
        const uint8_t cmd = data[1];
        if (cmd == 0x02 && (length == 10 || length == 12 || length == 14)) {
            state.forwardTenths = data[6] | (static_cast<uint16_t>(data[7]) << 8);
            state.powerAt = millis();
            publish(state);
            return;
        }
        if (cmd == 0x22 && length == 24) {
            if (state.bankValid && data[3] != antenna) {
                if (phase != Phase::Ready && phase != Phase::WaitPollAntenna &&
                    phase != Phase::WaitPreselect) {
                    fail("antenna changed during operation");
                    return;
                }
                Serial.println("ATR-1000: antenna changed; reading new bank");
                state.bankValid = state.confirmed = state.bypassConfirmed = state.preserveBypass = false;
                state.antenna = data[3];
                state.count = state.selected = 0;
                state.radioFrequencyKHz = 0;
                state.radioBand = 0;
                verifyAfterBand = false;
                state.statusAt = state.powerAt = 0;
                setState("antenna changed; reading bank");
                phase = Phase::GetAntenna;
                publish(state);
                return;
            }
            if (phase == Phase::WaitAntenna) {
                antenna = data[3];
                state.antenna = antenna;
                publish(state);
                phase = state.frequencyOnly ? Phase::StartAfterStatus : Phase::GetStatus;
            } else if (phase == Phase::WaitCheckAntenna) {
                if (data[3] != antenna) { fail("antenna changed during discovery"); return; }
                bool unchanged = state.bankValid && state.antenna == antenna &&
                    state.count == count && state.selected == selected;
                for (size_t i = 0; unchanged && i < count; ++i) {
                    const Memory& before = state.memories[i];
                    const Memory& after = records[i];
                    unchanged = before.frequencyKHz == after.frequencyKHz &&
                        before.inductor == after.inductor && before.capacitor == after.capacitor &&
                        before.topology == after.topology;
                }
                state.antenna = antenna;
                state.count = count;
                state.selected = selected;
                std::memcpy(state.memories, records, sizeof(records));
                state.bankValid = true;
                state.confirmed = state.confirmed && unchanged;
                state.statusAt = millis();
                lastBankRead = millis();
                setState(state.confirmed ? "memory confirmed" : "bank loaded; awaiting confirmation");
                phase = Phase::Ready;
                publish(state);
            } else if (phase == Phase::WaitPreselect) {
                if (data[3] != antenna) { fail("antenna changed"); return; }
                phase = Phase::Select;
            } else if (phase == Phase::WaitConfirmAntenna) {
                if (data[3] != antenna) { fail("antenna changed during selection"); return; }
                state.selected = target;
                state.confirmed = true;
                state.radioFrequencyKHz = verifyAfterBand ? frequencyTarget : 0;
                state.radioBand = verifyAfterBand ? bandTarget : 0;
                state.statusAt = millis();
                setState(verifyAfterBand ? "memory, frequency and band confirmed" : "memory confirmed");
                verifyAfterBand = false;
                phase = Phase::Ready;
                publish(state);
            } else if (phase == Phase::WaitPollAntenna) {
                if (state.frequencyOnly) {
                    if (data[3] != antenna) {
                        antenna = state.antenna = data[3];
                        state.radioFrequencyKHz = 0;
                        state.radioBand = 0;
                        setState("antenna changed; checking frequency");
                    }
                    state.statusAt = millis();
                    phase = Phase::PollRadio;
                    publish(state);
                    return;
                }
                if (data[3] != antenna) { fail("antenna changed"); return; }
                phase = Phase::PollStatus;
            } else if (phase == Phase::WaitModeAntenna) {
                if (data[3] != antenna) { fail("antenna changed during bypass check"); return; }
                modeAt = millis();
                phase = Phase::ModeDecision;
            }
        } else if (cmd == 0x17 && length == 30) {
            const uint16_t reported = data[27] | (static_cast<uint16_t>(data[28]) << 8);
            if (phase == Phase::WaitFrequency && reported == frequencyTarget) {
                if (data[3] > 9) { fail("invalid tuner radio profile"); return; }
                radioTarget = data[3];
                phase = Phase::SetBand;
                setState("setting calibration band");
                publish(state);
            } else if (phase == Phase::WaitBand && data[3] == radioTarget &&
                       reported == frequencyTarget && data[29] == bandTarget) {
                if (state.frequencyOnly) {
                    state.radioFrequencyKHz = frequencyTarget;
                    state.radioBand = bandTarget;
                    state.statusAt = millis();
                    setState("frequency and band confirmed");
                    phase = Phase::Ready;
                } else {
                    target = state.selected;
                    verifyAfterBand = true;
                    setState("checking memory after band selection");
                    phase = Phase::ConfirmStatus;
                }
                publish(state);
            } else {
                if (verifyAfterBand &&
                    (data[3] != radioTarget || reported != frequencyTarget || data[29] != bandTarget))
                    verifyAfterBand = false;
                if (phase == Phase::SetBand && data[3] != radioTarget) {
                    phase = Phase::Ready;
                    setState("radio profile changed externally");
                }
                if (state.radioFrequencyKHz &&
                    (reported != state.radioFrequencyKHz || data[29] != state.radioBand)) {
                    state.radioFrequencyKHz = 0;
                    state.radioBand = 0;
                    setState("radio frequency or band changed");
                }
                if (phase == Phase::WaitPollRadio) phase = Phase::Ready;
                publish(state);
            }
        } else if (cmd == 0x06 && length == 7) {
            if (phase == Phase::WaitStatus) {
                if (data[3] > data[6]) {
                    fail("invalid memory count or selection"); return;
                }
                selected = data[3];
                count = data[6];
                phase = Phase::StartAfterStatus;
            } else if (phase == Phase::WaitRefreshStatus) {
                if (data[6] != count || data[3] > count) {
                    fail("memory count changed during discovery"); return;
                }
                selected = data[3];
                phase = Phase::CheckAntenna;
            } else if (phase == Phase::WaitConfirmStatus) {
                if (data[6] != count || data[3] != target) {
                    fail("memory selection not confirmed"); return;
                }
                selected = data[3];
                phase = Phase::ConfirmRelay;
            } else if (phase == Phase::WaitPollStatus) {
                if (data[6] != count) { fail("memory count changed"); return; }
                if (data[3] != selected) {
                    selected = data[3];
                    state.selected = selected;
                    state.confirmed = false;
                    setState("selection changed externally");
                    publish(state);
                }
                state.statusAt = millis();
                publish(state);
                phase = Phase::PollRadio;
            } else if (phase == Phase::WaitModeStatus) {
                if (data[3] > data[6]) { fail("invalid bypass memory status"); return; }
                if (count != data[6]) {
                    state.bankValid = state.confirmed = false;
                    count = data[6];
                }
                selected = data[3];
                state.selected = selected;
                state.count = count;
                if (selected && state.bypassConfirmed) {
                    state.bypassConfirmed = false;
                    publish(state);
                }
                phase = Phase::ModeRelay;
            }
        } else if (cmd == 0x07 && (length == 14 || length == 16)) {
            const uint8_t slot = data[3];
            if (!slot || slot > count || data[13] != antenna ||
                (length == 16 && data[14] != 0)) return;
            const Memory value{static_cast<uint16_t>(data[10] | (data[11] << 8)),
                               data[4], data[5], data[12]};
            if (phase == Phase::WaitList) {
                records[slot - 1] = value;
                if (!seen[slot - 1]) {
                    seen[slot - 1] = true;
                    ++seenCount;
                    deadlineStart = millis();
                }
                if (seenCount == count) phase = Phase::RefreshStatus;
            } else if (state.bankValid &&
                       (records[slot - 1].frequencyKHz != value.frequencyKHz ||
                        records[slot - 1].inductor != value.inductor ||
                        records[slot - 1].capacitor != value.capacitor ||
                        records[slot - 1].topology != value.topology)) {
                fail("memory changed; refreshing bank");
                return;
            }
        } else if (cmd == 0x05 && length == 10) {
            if (phase == Phase::WaitConfirmRelay) {
                const Memory& memory = records[target - 1];
                if (data[3] != memory.topology || data[4] != memory.inductor ||
                    data[5] != memory.capacitor) {
                    fail("relay readback mismatch"); return;
                }
                phase = Phase::ConfirmAntenna;
            } else if (phase == Phase::WaitModeRelay) {
                modeBypassed = selected == 0 && data[4] == 0 && data[5] == 0;
                if (!modeBypassed && state.bypassConfirmed) {
                    state.bypassConfirmed = false;
                    publish(state);
                }
                phase = Phase::ModeAntenna;
            }
        }
    }

    void decideMode(const Input& current, uint32_t now) {
        if (journalError ||
            (journal.resume != Resume::None &&
             (journal.antenna != antenna || std::strcmp(journal.host, host)))) {
            state.recoveryError = true;
            state.confirmed = state.bypassConfirmed = false;
            setState("bypass recovery needs original tuner/antenna");
            publish(state);
            return;
        }
        state.recoveryError = false;
        if (modeAction != ModeAction::None) {
            const bool expectedBypass = modeAction == ModeAction::Bypass;
            if (modeBypassed != expectedBypass) {
                fail("bypass state not confirmed");
                return;
            }
            if (modeAction == ModeAction::Bypass) enforceBypass = false;
            modeAction = ModeAction::None;
        }
        if (!current.tci || !current.pttKnown || !current.frequency) return;
        const bool outside = antenna_switch::findBand(current.bands, current.frequency) < 0;
        if (outside && journal.resume == Resume::None) {
            if (current.transmitting) return;
            if (!saveJournal(modeBypassed ? Resume::Bypassed : Resume::Tuned)) {
                fail("cannot save bypass recovery state");
                return;
            }
            enforceBypass = true;
            return;
        }
        const bool shouldBypass = outside;
        const bool shouldRestore = !outside && journal.resume == Resume::Tuned;
        const bool reaffirmBypass = enforceBypass && modeBypassed &&
            (outside || journal.resume == Resume::Bypassed);
        if ((shouldBypass && !modeBypassed) || reaffirmBypass || (shouldRestore && modeBypassed)) {
            state.confirmed = state.bypassConfirmed = false;
            setState("waiting for receive and zero RF before bypass change");
            publish(state);
            if (current.transmitting || !state.powerAt || now - state.powerAt > kPowerFreshMs ||
                state.forwardTenths) return;
            if (now - modeAt > kPowerFreshMs) {
                phase = Phase::ModeStatus;
                return;
            }
            const uint8_t value = (shouldBypass || reaffirmBypass) ? 0 : 1;
            if (send(0x03, &value, 1)) {
                modeAction = value == 0 ? ModeAction::Bypass : ModeAction::Restore;
                phase = Phase::ModeStatus;
            }
            return;
        }
        if (modeBypassed && (outside || journal.resume == Resume::Bypassed)) {
            state.confirmed = false;
            state.bypassConfirmed = true;
            state.preserveBypass = journal.resume == Resume::Bypassed;
            state.statusAt = now;
            setState("bypass confirmed");
            lastPoll = now;
            phase = Phase::BypassReady;
            publish(state);
            return;
        }
        if (journal.resume != Resume::None) {
            if (!saveJournal(Resume::None)) {
                fail("cannot clear bypass recovery state");
                return;
            }
        }
        state.bypassConfirmed = state.preserveBypass = false;
        state.bankValid = state.confirmed = false;
        setState("reading memory bank");
        publish(state);
        phase = Phase::GetAntenna;
    }

    void step(const Input& current) {
        if (!state.connected || !current.enabled || current.frequencyOnly != state.frequencyOnly) return;
        const uint32_t now = millis();
        if (now - lastPowerRequest >= 500) {
            if (!send(0x02)) return;
            lastPowerRequest = now;
        }
        if (phase == Phase::WaitAntenna || phase == Phase::WaitStatus ||
            phase == Phase::WaitList || phase == Phase::WaitCheckAntenna ||
            phase == Phase::WaitRefreshStatus ||
            phase == Phase::WaitPreselect || phase == Phase::WaitConfirmStatus ||
            phase == Phase::WaitConfirmRelay || phase == Phase::WaitConfirmAntenna ||
            phase == Phase::WaitPollAntenna || phase == Phase::WaitPollStatus ||
            phase == Phase::WaitPollRadio || phase == Phase::WaitFrequency ||
            phase == Phase::WaitBand ||
            phase == Phase::WaitModeStatus || phase == Phase::WaitModeRelay ||
            phase == Phase::WaitModeAntenna) {
            if (now - deadlineStart >= kTimeoutMs ||
                (phase == Phase::WaitList && now - listStart >= kBankTimeoutMs))
                fail("tuner response timeout");
            return;
        }
        const uint8_t desired = state.bankValid
            ? matchMemory(current.bands, current.frequency, records, count) : 0;
        switch (phase) {
        case Phase::GetAntenna:
            if (send(0x22)) waitFor(Phase::WaitAntenna);
            break;
        case Phase::GetStatus:
            if (send(0x06)) waitFor(Phase::WaitStatus);
            break;
        case Phase::StartAfterStatus:
            if (state.frequencyOnly) {
                if (journalError || journal.resume != Resume::None) {
                    state.recoveryError = true;
                    setState("bypass recovery pending; mode blocked");
                    phase = Phase::Idle;
                } else {
                    state.statusAt = now;
                    lastPoll = now;
                    setState("waiting for radio frequency");
                    phase = Phase::Ready;
                }
                publish(state);
            } else if (journalError || journal.resume != Resume::None ||
                (current.frequency && antenna_switch::findBand(current.bands, current.frequency) < 0))
                phase = Phase::ModeRelay;
            else phase = Phase::GetList;
            break;
        case Phase::GetList:
            if (!count || count > kMaxMemories) {
                fail("invalid memory count");
                break;
            }
            std::memset(seen, 0, sizeof(seen));
            std::memset(records, 0, sizeof(records));
            seenCount = 0;
            if (send(0x25)) {
                waitFor(Phase::WaitList);
                listStart = now;
            }
            break;
        case Phase::CheckAntenna:
            if (send(0x22)) waitFor(Phase::WaitCheckAntenna);
            break;
        case Phase::RefreshStatus:
            if (send(0x06)) waitFor(Phase::WaitRefreshStatus);
            break;
        case Phase::Ready:
            if (state.frequencyOnly && current.frequency &&
                (!frequencyKHz(current.frequency) || !calibrationBand(current.frequency))) {
                if (std::strcmp(state.state, "unsupported radio frequency")) {
                    state.radioFrequencyKHz = 0;
                    state.radioBand = 0;
                    setState("unsupported radio frequency");
                    publish(state);
                }
            } else if (!state.frequencyOnly && current.frequency &&
                antenna_switch::findBand(current.bands, current.frequency) < 0) {
                state.confirmed = false;
                publish(state);
                phase = Phase::ModeStatus;
            } else if (!state.frequencyOnly && current.tci && current.pttKnown && !current.transmitting && desired &&
                (!state.confirmed || state.selected != desired)) {
                target = desired;
                state.confirmed = false;
                setState("checking memory");
                publish(state);
                phase = Phase::Preselect;
            } else if (!state.frequencyOnly && !current.transmitting && now - lastBankRead >= 60000) {
                phase = Phase::GetAntenna;
            } else if (now - lastPoll >= 2000) {
                lastPoll = now;
                phase = Phase::PollAntenna;
            } else if (current.tci && current.pttKnown && !current.transmitting &&
                       (state.frequencyOnly || (desired && state.confirmed && state.selected == desired)) &&
                       (!frequencyKHz(current.frequency) || !calibrationBand(current.frequency) ||
                        frequencyKHz(current.frequency) != state.radioFrequencyKHz ||
                        calibrationBand(current.frequency) != state.radioBand)) {
                const uint16_t khz = frequencyKHz(current.frequency);
                const uint8_t band = calibrationBand(current.frequency);
                if (!khz || !band) {
                    setState("frequency outside tuner range");
                    publish(state);
                    break;
                }
                if (!state.powerAt || now - state.powerAt > kPowerFreshMs || state.forwardTenths) {
                    setState("waiting for fresh zero RF power");
                    publish(state);
                    break;
                }
                if (lastFrequencySend && now - lastFrequencySend < kFrequencyIntervalMs) break;
                const uint8_t payload[] = {0, static_cast<uint8_t>(khz),
                                           static_cast<uint8_t>(khz >> 8)};
                if (send(0x15, payload, sizeof(payload))) {
                    frequencyTarget = khz;
                    bandTarget = band;
                    state.radioFrequencyKHz = 0;
                    state.radioBand = 0;
                    lastFrequencySend = now;
                    setState("confirming radio frequency");
                    waitFor(Phase::WaitFrequency);
                    publish(state);
                }
            }
            break;
        case Phase::SetBand:
            if (!current.tci || !current.pttKnown || current.transmitting) break;
            if (frequencyKHz(current.frequency) != frequencyTarget ||
                calibrationBand(current.frequency) != bandTarget ||
                (!state.frequencyOnly && (!state.confirmed || state.selected != desired))) {
                phase = Phase::Ready;
                break;
            }
            if (!state.powerAt || now - state.powerAt > kPowerFreshMs || state.forwardTenths) {
                setState("waiting for fresh zero RF power");
                publish(state);
                break;
            }
            {
                const uint8_t payload[] = {radioTarget, bandTarget};
                if (send(0x1a, payload, sizeof(payload))) {
                    setState("confirming calibration band");
                    waitFor(Phase::WaitBand);
                    publish(state);
                }
            }
            break;
        case Phase::Preselect:
            if (send(0x22)) waitFor(Phase::WaitPreselect);
            break;
        case Phase::Select:
            if (!current.tci || !current.pttKnown || current.transmitting || desired != target) {
                phase = Phase::Ready;
                break;
            }
            if (now - deadlineStart > kPowerFreshMs) {
                phase = Phase::Preselect;
                break;
            }
            if (selected != target) {
                if (!state.powerAt || now - state.powerAt > kPowerFreshMs || state.forwardTenths) {
                    setState("waiting for fresh zero RF power");
                    publish(state);
                    break;
                }
                if (!send(0x08, &target, 1)) break;
            }
            phase = Phase::ConfirmStatus;
            break;
        case Phase::ConfirmStatus:
            if (send(0x06)) waitFor(Phase::WaitConfirmStatus);
            break;
        case Phase::ConfirmRelay:
            if (send(0x05)) waitFor(Phase::WaitConfirmRelay);
            break;
        case Phase::ConfirmAntenna:
            if (send(0x22)) waitFor(Phase::WaitConfirmAntenna);
            break;
        case Phase::PollAntenna:
            if (send(0x22)) waitFor(Phase::WaitPollAntenna);
            break;
        case Phase::PollStatus:
            if (send(0x06)) waitFor(Phase::WaitPollStatus);
            break;
        case Phase::PollRadio:
            if (send(0x17)) waitFor(Phase::WaitPollRadio);
            break;
        case Phase::ModeStatus:
            if (send(0x06)) waitFor(Phase::WaitModeStatus);
            break;
        case Phase::ModeRelay:
            if (send(0x05)) waitFor(Phase::WaitModeRelay);
            break;
        case Phase::ModeAntenna:
            if (send(0x22)) waitFor(Phase::WaitModeAntenna);
            break;
        case Phase::ModeDecision:
            if (now - modeAt > kPowerFreshMs) phase = Phase::ModeStatus;
            else decideMode(current, now);
            break;
        case Phase::BypassReady:
            if (current.frequency &&
                ((antenna_switch::findBand(current.bands, current.frequency) >= 0 &&
                  journal.resume != Resume::Bypassed) || now - lastPoll >= 2000)) {
                phase = Phase::ModeStatus;
            }
            break;
        default: break;
        }
    }
};

void task(void*) {
    Client client;
    client.run();
}

}  // namespace

bool begin() {
    return xTaskCreate(task, "atr1000", 8192, nullptr, 1, nullptr) == pdPASS;
}

void update(bool enabled, bool frequencyOnly, const char* host, bool wifiConnected, bool tciConnected,
            bool pttKnown, bool transmitting, uint64_t frequencyHz,
            const antenna_switch::Config& bands) {
    portENTER_CRITICAL(&mux);
    input.enabled = enabled;
    input.frequencyOnly = frequencyOnly;
    input.wifi = wifiConnected;
    input.tci = tciConnected;
    input.pttKnown = pttKnown;
    input.transmitting = transmitting;
    input.frequency = frequencyHz;
    input.bands = bands;
    strlcpy(input.host, host, sizeof(input.host));
    portEXIT_CRITICAL(&mux);
}

bool pttAllowed(uint64_t frequencyHz, const antenna_switch::Config& bands, bool frequencyOnly) {
    Shared snapshot;
    portENTER_CRITICAL(&mux);
    snapshot = shared;
    portEXIT_CRITICAL(&mux);
    if (!frequencyHz || !snapshot.connected || snapshot.frequencyOnly != frequencyOnly ||
        snapshot.recoveryError || !snapshot.statusAt ||
        millis() - snapshot.statusAt > kStatusFreshMs) return false;
    if (frequencyOnly)
        return frequencyKHz(frequencyHz) && snapshot.radioFrequencyKHz == frequencyKHz(frequencyHz) &&
            calibrationBand(frequencyHz) && snapshot.radioBand == calibrationBand(frequencyHz);
    if (snapshot.bypassConfirmed &&
        (snapshot.preserveBypass || antenna_switch::findBand(bands, frequencyHz) < 0))
        return true;
    return snapshot.bankValid && snapshot.confirmed && snapshot.selected &&
        frequencyKHz(frequencyHz) && snapshot.radioFrequencyKHz == frequencyKHz(frequencyHz) &&
        calibrationBand(frequencyHz) && snapshot.radioBand == calibrationBand(frequencyHz) &&
        matchMemory(bands, frequencyHz, snapshot.memories, snapshot.count) == snapshot.selected;
}

void status(Print& out) {
    Shared snapshot;
    portENTER_CRITICAL(&mux);
    snapshot = shared;
    portEXIT_CRITICAL(&mux);
    if (snapshot.frequencyOnly)
        out.printf("ATR-1000 state=%s antenna=%u memory=not monitored bypass=not controlled ",
                   snapshot.state, snapshot.antenna);
    else
        out.printf("ATR-1000 state=%s antenna=%u memories=%u selected=M%u confirmed=%u bypass=%s ",
                   snapshot.state, snapshot.antenna, snapshot.count, snapshot.selected,
                   snapshot.confirmed, snapshot.bypassConfirmed ? "confirmed" : "not confirmed");
    if (snapshot.powerAt && millis() - snapshot.powerAt <= kPowerFreshMs)
        out.printf("forward=%.1f W\n", snapshot.forwardTenths / 10.0);
    else out.println("forward=unknown/stale");
    if (snapshot.radioFrequencyKHz)
        out.printf("ATR-1000 radio frequency=%u kHz band=%u confirmed\n",
                   snapshot.radioFrequencyKHz, snapshot.radioBand);
    else out.println("ATR-1000 radio frequency=unconfirmed");
}

}  // namespace atr1000
