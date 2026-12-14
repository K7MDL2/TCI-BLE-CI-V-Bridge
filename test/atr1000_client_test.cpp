// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <initializer_list>
#include "../src/atr1000.cpp"

uint32_t testNow = 1000;
Print Serial;
uint8_t Preferences::bytes[128] = {};
size_t Preferences::length = 0;
bool Preferences::available = true;

namespace atr1000 {
namespace {
struct ClientTest {
    static void frame(Client& client, std::initializer_list<uint8_t> bytes) {
        client.event(WStype_BIN, bytes.begin(), bytes.size());
    }
    static void antenna(Client& client, uint8_t id = 1) {
        uint8_t data[24] = {0xff, 0x22, 21, id};
        client.event(WStype_BIN, data, sizeof(data));
    }
    static void status(Client& client, uint8_t selected, uint8_t count = 2) {
        frame(client, {0xff, 0x06, 4, selected, 0, 0, count});
    }
    static void record(Client& client, uint8_t slot, uint16_t khz, uint8_t antennaId = 1) {
        const uint8_t data[16] = {0xff, 0x07, 13, slot, slot, slot, 0, 0, 0, 0,
                                  static_cast<uint8_t>(khz), static_cast<uint8_t>(khz >> 8),
                                  0, antennaId, 0, 0};
        client.event(WStype_BIN, data, sizeof(data));
    }
    static void power(Client& client, uint8_t tenths) {
        frame(client, {0xff, 0x02, 7, 0, 0, 0, tenths, 0, 0, 0});
    }
    static void radio(Client& client, uint16_t khz, uint8_t id = 0, int band = -1) {
        uint8_t data[30] = {0xff, 0x17, 27};
        data[3] = id;
        data[27] = static_cast<uint8_t>(khz);
        data[28] = static_cast<uint8_t>(khz >> 8);
        data[29] = band < 0 ? static_cast<uint8_t>(khz / 1000) : static_cast<uint8_t>(band);
        client.event(WStype_BIN, data, sizeof(data));
    }
    static void confirmFrequency(Client& client, Input& input) {
        testNow += kFrequencyIntervalMs;
        client.lastPoll = client.lastBankRead = testNow;
        power(client, 0);
        client.step(input);
        const uint16_t khz = frequencyKHz(input.frequency);
        assert(client.phase == Phase::WaitFrequency);
        assert(client.ws.sent.back() == std::vector<uint8_t>(
            {0xff, 0x15, 3, 0, static_cast<uint8_t>(khz), static_cast<uint8_t>(khz >> 8)}));
        radio(client, khz, 7);
        assert(client.phase == Phase::SetBand && !pttAllowed(input.frequency, input.bands));
        client.step(input);
        assert(client.phase == Phase::WaitBand);
        assert(client.ws.sent.back() == std::vector<uint8_t>(
            {0xff, 0x1a, 2, 7, calibrationBand(input.frequency)}));
        radio(client, khz, 7, calibrationBand(input.frequency));
        assert(!pttAllowed(input.frequency, input.bands));
        client.step(input); status(client, client.state.selected, client.count);
        client.step(input);
        const Memory& memory = client.records[client.state.selected - 1];
        frame(client, {0xff, 0x05, 7, memory.topology, memory.inductor, memory.capacitor, 0, 0, 0, 0});
        client.step(input); antenna(client, client.antenna);
    }
    static size_t selections(const Client& client) {
        size_t count = 0;
        for (const auto& frame : client.ws.sent) if (frame[1] == 0x08) ++count;
        return count;
    }
    static size_t bypassCommands(const Client& client) {
        size_t count = 0;
        for (const auto& frame : client.ws.sent)
            if (frame[1] == 0x03 && frame.size() == 4) ++count;
        return count;
    }
    static void modeRead(Client& client, Input& input, uint8_t selected, uint8_t relay) {
        assert(client.phase == Phase::ModeStatus);
        client.step(input); status(client, selected);
        client.step(input); frame(client, {0xff, 0x05, 7, 0, relay, relay, 0, 0, 0, 0});
        client.step(input); antenna(client);
        assert(client.phase == Phase::ModeDecision);
    }
    static void run() {
        PttGate gate;
        assert(!gate.update(true, true, false));
        assert(!gate.update(true, true, true));
        assert(!gate.update(true, false, true));
        assert(gate.update(true, true, true));
        assert(gate.update(true, true, false));
        gate.update(true, false, false);
        assert(gate.update(false, true, false));

        Client client;
        Input input{};
        input.enabled = input.wifi = input.tci = input.pttKnown = true;
        input.bands = antenna_switch::defaultConfig();
        input.frequency = 14200000;
        client.event(WStype_CONNECTED, nullptr, 0);
        client.step(input); antenna(client);
        client.step(input); status(client, 1);
        client.step(input);
        client.step(input); record(client, 1, 14100); record(client, 2, 14275);
        client.step(input); status(client, 1);
        client.step(input); antenna(client);
        assert(client.state.bankValid && !client.state.confirmed);

        input.pttKnown = false;
        client.step(input);
        assert(client.phase == Phase::Ready && selections(client) == 0);
        input.pttKnown = true;
        client.step(input); client.step(input); antenna(client);
        client.step(input);
        assert(selections(client) == 0);  // Missing RF reading.
        power(client, 1);
        client.step(input);
        assert(selections(client) == 0);
        power(client, 0);
        input.transmitting = true;
        client.step(input);
        assert(selections(client) == 0);
        input.transmitting = false;
        client.step(input); client.step(input); antenna(client);
        testNow += kPowerFreshMs + 1;
        client.step(input);
        assert(selections(client) == 0);  // Stale antenna and RF readings.
        client.step(input); antenna(client); power(client, 0);
        client.step(input);
        assert(selections(client) == 1 && client.ws.sent.back()[3] == 2);
        client.step(input); status(client, 2);
        client.step(input);
        frame(client, {0xff, 0x05, 7, 0, 2, 2, 0, 0, 0, 0});
        client.step(input); antenna(client);
        assert(client.state.confirmed && client.state.selected == 2);
        assert(!pttAllowed(input.frequency, input.bands));
        power(client, 1);
        client.lastPoll = client.lastBankRead = testNow;
        client.step(input);
        assert(client.phase == Phase::Ready && !pttAllowed(input.frequency, input.bands));
        confirmFrequency(client, input);
        assert(pttAllowed(input.frequency, input.bands));
        assert(!pttAllowed(14100000, input.bands));
        frame(client, {0xff, 0x21, 1, 0, 14, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
        assert(client.state.connected && pttAllowed(input.frequency, input.bands));

        input.frequency = 14200999;
        assert(pttAllowed(input.frequency, input.bands));
        input.frequency = 14201000;
        assert(!pttAllowed(input.frequency, input.bands));
        const size_t sentBeforeTx = client.ws.sent.size();
        input.transmitting = true;
        client.step(input);
        assert(client.ws.sent.size() == sentBeforeTx);
        input.transmitting = false;
        confirmFrequency(client, input);
        assert(pttAllowed(input.frequency, input.bands));
        input.frequency = 14200000;
        confirmFrequency(client, input);

        input.frequency = 14202000;
        testNow += kFrequencyIntervalMs;
        client.lastPoll = client.lastBankRead = testNow;
        power(client, 0);
        client.step(input);
        assert(client.phase == Phase::WaitFrequency);
        radio(client, 14201);
        assert(client.phase == Phase::WaitFrequency && !pttAllowed(input.frequency, input.bands));
        input.frequency = 14203000;
        radio(client, 14202);
        assert(!pttAllowed(input.frequency, input.bands));
        client.step(input);
        assert(client.phase == Phase::Ready);
        confirmFrequency(client, input);
        assert(pttAllowed(input.frequency, input.bands));
        testNow += 2001;
        client.lastBankRead = testNow;
        client.step(input); client.step(input); antenna(client);
        client.step(input); status(client, 2);
        client.step(input);
        assert(client.phase == Phase::WaitPollRadio);
        radio(client, 14100);
        assert(client.phase == Phase::Ready);
        assert(!pttAllowed(input.frequency, input.bands));
        input.frequency = 14200000;
        confirmFrequency(client, input);

        testNow += 60001;
        client.step(input); client.step(input); antenna(client);
        client.step(input); status(client, 2);
        client.step(input);
        client.step(input); record(client, 1, 14100); record(client, 2, 14250);
        client.step(input); status(client, 2);
        client.step(input); antenna(client);
        assert(client.state.bankValid && !client.state.confirmed);
        client.phase = Phase::WaitPollAntenna;
        antenna(client, 2);
        assert(client.state.connected && !client.state.bankValid && !client.state.confirmed);
        assert(client.phase == Phase::GetAntenna && !pttAllowed(input.frequency, input.bands));
        client.step(input); antenna(client, 2);
        client.step(input); status(client, 0);
        client.step(input);
        client.step(input); record(client, 1, 14200, 2); record(client, 2, 14100, 2);
        client.step(input); status(client, 0);
        client.step(input); antenna(client, 2);
        assert(client.state.bankValid && client.state.antenna == 2 && !client.state.confirmed);
        client.lastPoll = testNow;
        input.transmitting = true;
        client.step(input);
        assert(selections(client) == 1);
        input.transmitting = false;
        client.step(input); client.step(input); antenna(client, 2);
        client.step(input);
        assert(selections(client) == 1);  // A fresh power report is required for the new antenna.
        power(client, 0);
        client.step(input);
        assert(selections(client) == 2 && client.ws.sent.back()[3] == 1);
        client.step(input); status(client, 1);
        client.step(input); frame(client, {0xff, 0x05, 7, 0, 1, 1, 0, 0, 0, 0});
        client.step(input); antenna(client, 2);
        assert(!pttAllowed(input.frequency, input.bands));
        confirmFrequency(client, input);
        assert(client.state.confirmed && pttAllowed(input.frequency, input.bands));

        Client frequencyTimeout;
        frequencyTimeout.state.connected = frequencyTimeout.state.bankValid =
            frequencyTimeout.state.confirmed = true;
        frequencyTimeout.state.selected = 1;
        frequencyTimeout.state.count = 1;
        frequencyTimeout.selected = frequencyTimeout.count = 1;
        frequencyTimeout.records[0].frequencyKHz = 14200;
        frequencyTimeout.phase = Phase::Ready;
        frequencyTimeout.lastPoll = frequencyTimeout.lastBankRead = testNow;
        power(frequencyTimeout, 0);
        frequencyTimeout.step(input);
        assert(frequencyTimeout.phase == Phase::WaitFrequency);
        radio(frequencyTimeout, 14100);
        testNow += kTimeoutMs;
        frequencyTimeout.step(input);
        assert(!frequencyTimeout.state.connected && !frequencyTimeout.state.confirmed);
        assert(frequencyKHz(65535999) == 65535 && !frequencyKHz(65536000));
        assert(calibrationBand(29999999) == 29 && calibrationBand(30000000) == 30);
        assert(!calibrationBand(31000000) && calibrationBand(50313000) == 50);
        assert(calibrationBand(54999999) == 54 && !calibrationBand(55000000));

        Client bandSafety;
        bandSafety.state.connected = bandSafety.state.bankValid = bandSafety.state.confirmed = true;
        bandSafety.state.selected = bandSafety.selected = 1;
        bandSafety.state.count = bandSafety.count = 1;
        bandSafety.records[0] = {14200, 1, 1, 0};
        bandSafety.frequencyTarget = 14200;
        bandSafety.bandTarget = 14;
        bandSafety.radioTarget = 7;
        bandSafety.phase = Phase::SetBand;
        power(bandSafety, 1);
        bandSafety.step(input);
        assert(bandSafety.phase == Phase::SetBand);
        power(bandSafety, 0);
        input.transmitting = true;
        bandSafety.step(input);
        assert(bandSafety.phase == Phase::SetBand);
        input.transmitting = false;
        bandSafety.step(input);
        assert(bandSafety.phase == Phase::WaitBand);
        radio(bandSafety, 14200, 7, 13);
        assert(bandSafety.phase == Phase::WaitBand);
        radio(bandSafety, 14200, 7, 14);
        bandSafety.step(input); status(bandSafety, 1, 1);
        bandSafety.step(input);
        frame(bandSafety, {0xff, 0x05, 7, 0, 0, 0, 0, 0, 0, 0});
        assert(!bandSafety.state.connected && !pttAllowed(input.frequency, input.bands));

        Client changedBeforeSelection;
        changedBeforeSelection.state.connected = changedBeforeSelection.state.bankValid = true;
        changedBeforeSelection.antenna = 1;
        changedBeforeSelection.phase = Phase::WaitPreselect;
        antenna(changedBeforeSelection, 2);
        assert(changedBeforeSelection.state.connected && !changedBeforeSelection.state.bankValid);
        assert(changedBeforeSelection.phase == Phase::GetAntenna && selections(changedBeforeSelection) == 0);

        Client changedDuringSelection;
        changedDuringSelection.state.connected = changedDuringSelection.state.bankValid =
            changedDuringSelection.state.confirmed = true;
        changedDuringSelection.antenna = 1;
        changedDuringSelection.phase = Phase::WaitConfirmStatus;
        antenna(changedDuringSelection, 2);
        assert(!changedDuringSelection.state.connected && !changedDuringSelection.state.confirmed);

        Client many;
        many.event(WStype_CONNECTED, nullptr, 0);
        many.step(input); antenna(many);
        many.step(input); status(many, 1, 80);
        many.step(input);
        many.step(input);
        for (uint8_t slot = 1; slot <= 80; ++slot) {
            testNow += 100;
            record(many, slot, static_cast<uint16_t>(14000 + slot));
            many.step(input);
        }
        assert(many.phase == Phase::WaitRefreshStatus);
        status(many, 1, 80);
        many.step(input);
        assert(many.phase == Phase::WaitCheckAntenna);
        antenna(many);
        assert(many.state.bankValid && many.state.count == 80);

        Client rejected;
        rejected.event(WStype_CONNECTED, nullptr, 0);
        rejected.step(input); antenna(rejected);
        rejected.step(input); status(rejected, 1);
        rejected.step(input);
        rejected.step(input); record(rejected, 1, 14100); record(rejected, 2, 14275);
        rejected.step(input); status(rejected, 1);
        rejected.step(input); antenna(rejected);
        rejected.step(input); rejected.step(input); antenna(rejected); power(rejected, 0);
        rejected.step(input);
        rejected.step(input); status(rejected, 1);
        assert(!rejected.state.connected && !rejected.state.confirmed);

        Client wrongRelay;
        wrongRelay.event(WStype_CONNECTED, nullptr, 0);
        wrongRelay.step(input); antenna(wrongRelay);
        wrongRelay.step(input); status(wrongRelay, 1);
        wrongRelay.step(input);
        wrongRelay.step(input); record(wrongRelay, 1, 14100); record(wrongRelay, 2, 14275);
        wrongRelay.step(input); status(wrongRelay, 1);
        wrongRelay.step(input); antenna(wrongRelay);
        wrongRelay.step(input); wrongRelay.step(input); antenna(wrongRelay); power(wrongRelay, 0);
        wrongRelay.step(input);
        wrongRelay.step(input); status(wrongRelay, 2);
        wrongRelay.step(input);
        frame(wrongRelay, {0xff, 0x05, 7, 0, 1, 1, 0, 0, 0, 0});
        assert(!wrongRelay.state.connected && !wrongRelay.state.confirmed);

        for (const auto& sent : client.ws.sent)
            assert(sent[1] == 0x02 || sent[1] == 0x05 || sent[1] == 0x06 ||
                   sent[1] == 0x08 || sent[1] == 0x15 || sent[1] == 0x17 || sent[1] == 0x1a ||
                   sent[1] == 0x22 || sent[1] == 0x25);

        Client bypass;
        strlcpy(bypass.host, "tuner", sizeof(bypass.host));
        bypass.antenna = 1;
        bypass.count = 2;
        bypass.selected = 1;
        bypass.state.connected = bypass.state.bankValid = bypass.state.confirmed = true;
        bypass.state.count = 2;
        bypass.state.selected = 1;
        bypass.state.statusAt = testNow;
        bypass.records[0].frequencyKHz = bypass.state.memories[0].frequencyKHz = 14100;
        bypass.phase = Phase::Ready;
        publish(bypass.state);
        input.frequency = 5000000;
        assert(!pttAllowed(input.frequency, input.bands));
        bypass.step(input);
        modeRead(bypass, input, 1, 1);
        bypass.step(input);
        assert(bypass.journal.resume == Resume::Tuned && Preferences::length);
        assert(bypassCommands(bypass) == 0);
        power(bypass, 1);
        bypass.step(input);
        assert(bypassCommands(bypass) == 0);
        power(bypass, 0);
        input.transmitting = true;
        bypass.step(input);
        assert(bypassCommands(bypass) == 0);
        input.transmitting = false;
        bypass.step(input);
        assert(bypassCommands(bypass) == 1 && bypass.ws.sent.back()[3] == 0);
        assert(!pttAllowed(input.frequency, input.bands));
        modeRead(bypass, input, 0, 0);
        bypass.step(input);
        assert(bypass.state.bypassConfirmed && pttAllowed(input.frequency, input.bands));
        assert(!pttAllowed(14200000, input.bands));

        Client wrongTuner;
        wrongTuner.loadJournal();
        strlcpy(wrongTuner.host, "different", sizeof(wrongTuner.host));
        wrongTuner.antenna = 1;
        wrongTuner.state.connected = true;
        wrongTuner.phase = Phase::ModeDecision;
        wrongTuner.modeAt = testNow;
        input.frequency = 14200000;
        wrongTuner.step(input);
        assert(wrongTuner.state.recoveryError && !pttAllowed(input.frequency, input.bands));
        assert(bypassCommands(wrongTuner) == 0 && Preferences::length);

        Client resumed;
        resumed.loadJournal();
        strlcpy(resumed.host, "tuner", sizeof(resumed.host));
        resumed.antenna = 1;
        resumed.count = 2;
        resumed.state.connected = true;
        resumed.phase = Phase::ModeStatus;
        modeRead(resumed, input, 0, 0);
        power(resumed, 0);
        resumed.step(input);
        assert(bypassCommands(resumed) == 1 && resumed.ws.sent.back()[3] == 1);
        modeRead(resumed, input, 1, 1);
        resumed.step(input);
        assert(resumed.journal.resume == Resume::None && Preferences::length == 0);
        assert(!pttAllowed(input.frequency, input.bands));

        Client alreadyBypassed;
        strlcpy(alreadyBypassed.host, "tuner", sizeof(alreadyBypassed.host));
        alreadyBypassed.antenna = 1;
        alreadyBypassed.count = 2;
        alreadyBypassed.state.connected = true;
        alreadyBypassed.phase = Phase::ModeStatus;
        input.frequency = 5000000;
        modeRead(alreadyBypassed, input, 0, 0);
        alreadyBypassed.step(input);
        power(alreadyBypassed, 0);
        alreadyBypassed.step(input);
        assert(bypassCommands(alreadyBypassed) == 1 && alreadyBypassed.ws.sent.back()[3] == 0);
        modeRead(alreadyBypassed, input, 0, 0);
        alreadyBypassed.step(input);
        assert(alreadyBypassed.journal.resume == Resume::Bypassed);
        assert(bypassCommands(alreadyBypassed) == 1);
        input.frequency = 14200000;
        assert(pttAllowed(input.frequency, input.bands));
        testNow += 2001;
        alreadyBypassed.step(input);
        modeRead(alreadyBypassed, input, 1, 1);
        alreadyBypassed.step(input);
        assert(alreadyBypassed.journal.resume == Resume::None && Preferences::length == 0);
        assert(bypassCommands(alreadyBypassed) == 1);

        Client emptyBank;
        strlcpy(emptyBank.host, "tuner", sizeof(emptyBank.host));
        input.frequency = 5000000;
        emptyBank.event(WStype_CONNECTED, nullptr, 0);
        emptyBank.step(input); antenna(emptyBank);
        emptyBank.step(input); status(emptyBank, 0, 0);
        emptyBank.step(input);
        emptyBank.step(input); frame(emptyBank, {0xff, 0x05, 7, 0, 0, 0, 0, 0, 0, 0});
        emptyBank.step(input); antenna(emptyBank);
        emptyBank.step(input);
        power(emptyBank, 0);
        emptyBank.step(input);
        assert(bypassCommands(emptyBank) == 1);
        emptyBank.step(input); status(emptyBank, 0, 0);
        emptyBank.step(input); frame(emptyBank, {0xff, 0x05, 7, 0, 0, 0, 0, 0, 0, 0});
        emptyBank.step(input); antenna(emptyBank);
        emptyBank.step(input);
        assert(emptyBank.state.bypassConfirmed && pttAllowed(input.frequency, input.bands));
        Preferences::length = 0;

        Client badAck;
        strlcpy(badAck.host, "tuner", sizeof(badAck.host));
        badAck.antenna = 1;
        badAck.count = 2;
        badAck.state.connected = true;
        badAck.phase = Phase::ModeStatus;
        modeRead(badAck, input, 1, 1);
        power(badAck, 0);
        badAck.step(input);
        badAck.step(input);
        assert(bypassCommands(badAck) == 1);
        modeRead(badAck, input, 1, 1);
        badAck.step(input);
        assert(!badAck.state.connected && !badAck.state.bypassConfirmed && Preferences::length);
        Preferences::length = 0;

        Client flashFailure;
        strlcpy(flashFailure.host, "tuner", sizeof(flashFailure.host));
        flashFailure.antenna = 1;
        flashFailure.count = 2;
        flashFailure.state.connected = true;
        flashFailure.phase = Phase::ModeStatus;
        modeRead(flashFailure, input, 1, 1);
        Preferences::available = false;
        flashFailure.step(input);
        Preferences::available = true;
        assert(!flashFailure.state.connected && bypassCommands(flashFailure) == 0);

        Preferences::length = 1;
        Client corrupt;
        corrupt.loadJournal();
        corrupt.state.connected = true;
        corrupt.phase = Phase::ModeDecision;
        corrupt.modeAt = testNow;
        corrupt.step(input);
        assert(corrupt.state.recoveryError && !pttAllowed(input.frequency, input.bands));
        Preferences::length = 0;

        input.frequencyOnly = true;
        atr1000::input.frequencyOnly = true;
        input.frequency = 5000000;
        Client frequencyOnly;
        frequencyOnly.event(WStype_CONNECTED, nullptr, 0);
        frequencyOnly.step(input); antenna(frequencyOnly);
        assert(frequencyOnly.phase == Phase::StartAfterStatus);
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready && !frequencyOnly.state.bankValid);
        frequencyOnly.lastPoll = testNow;
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready);  // No fresh zero-power report.
        power(frequencyOnly, 0);
        input.tci = false;
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready);
        input.tci = true;
        input.pttKnown = false;
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready);
        input.pttKnown = true;
        input.transmitting = true;
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready);
        input.transmitting = false;
        testNow += kPowerFreshMs + 1;
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::Ready);  // A stale zero-power report is insufficient.
        power(frequencyOnly, 0);
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::WaitFrequency);
        radio(frequencyOnly, 5000, 7);
        assert(!pttAllowed(input.frequency, input.bands, true));
        frequencyOnly.step(input);
        assert(frequencyOnly.phase == Phase::WaitBand);
        radio(frequencyOnly, 5000, 7, 4);
        assert(!pttAllowed(input.frequency, input.bands, true));
        radio(frequencyOnly, 5000, 7, 5);
        assert(pttAllowed(input.frequency, input.bands, true));
        assert(!pttAllowed(input.frequency, input.bands, false));
        assert(!pttAllowed(5001000, input.bands, true));

        input.frequency = 31000000;
        frequencyOnly.step(input);
        assert(!pttAllowed(input.frequency, input.bands, true));
        assert(!std::strcmp(frequencyOnly.state.state, "unsupported radio frequency"));
        input.frequency = 5000000;
        testNow += kFrequencyIntervalMs;
        frequencyOnly.lastPoll = testNow;
        power(frequencyOnly, 0);
        frequencyOnly.step(input); radio(frequencyOnly, 5000, 7);
        frequencyOnly.step(input); radio(frequencyOnly, 5000, 7, 5);
        assert(pttAllowed(input.frequency, input.bands, true));

        testNow += 2001;
        frequencyOnly.step(input); frequencyOnly.step(input); antenna(frequencyOnly, 2);
        assert(!pttAllowed(input.frequency, input.bands, true));
        frequencyOnly.step(input); radio(frequencyOnly, 5000, 7, 5);
        assert(!pttAllowed(input.frequency, input.bands, true));
        power(frequencyOnly, 0);
        frequencyOnly.lastPoll = testNow;
        frequencyOnly.step(input); radio(frequencyOnly, 5000, 7);
        frequencyOnly.step(input); radio(frequencyOnly, 5000, 7, 5);
        assert(pttAllowed(input.frequency, input.bands, true));
        for (const auto& sent : frequencyOnly.ws.sent)
            assert(sent[1] == 0x02 || sent[1] == 0x15 || sent[1] == 0x17 ||
                   sent[1] == 0x1a || sent[1] == 0x22);

        Client interrupted;
        interrupted.state.connected = true;
        interrupted.phase = Phase::Select;
        interrupted.step(input);
        assert(interrupted.ws.sent.empty());  // Old-mode commands cannot continue after a mode change.
        input.enabled = false;
        frequencyOnly.phase = Phase::SetBand;
        const size_t beforeDisable = frequencyOnly.ws.sent.size();
        frequencyOnly.step(input);
        assert(frequencyOnly.ws.sent.size() == beforeDisable);
        input.enabled = true;

        Client reconnect;
        reconnect.event(WStype_CONNECTED, nullptr, 0);
        assert(!pttAllowed(input.frequency, input.bands, true));
        reconnect.step(input); antenna(reconnect);
        reconnect.step(input);
        assert(reconnect.phase == Phase::Ready && !pttAllowed(input.frequency, input.bands, true));

        Client timeout;
        timeout.event(WStype_CONNECTED, nullptr, 0);
        timeout.step(input); antenna(timeout);
        timeout.step(input);
        timeout.lastPoll = testNow;
        power(timeout, 0);
        timeout.step(input);
        assert(timeout.phase == Phase::WaitFrequency);
        testNow += kTimeoutMs;
        timeout.step(input);
        assert(!timeout.state.connected && !pttAllowed(input.frequency, input.bands, true));

        Client pending;
        strlcpy(pending.host, "tuner", sizeof(pending.host));
        pending.antenna = 1;
        assert(pending.saveJournal(Resume::Tuned));
        const size_t savedJournal = Preferences::length;
        Client blocked;
        blocked.loadJournal();
        blocked.event(WStype_CONNECTED, nullptr, 0);
        blocked.step(input); antenna(blocked);
        blocked.step(input);
        assert(blocked.state.recoveryError && blocked.phase == Phase::Idle);
        assert(!pttAllowed(input.frequency, input.bands, true));
        assert(Preferences::length == savedJournal && selections(blocked) == 0 &&
               bypassCommands(blocked) == 0);
        Preferences::length = 0;
        atr1000::input.frequencyOnly = false;
    }
};
}  // namespace
}  // namespace atr1000

int main() { atr1000::ClientTest::run(); }
