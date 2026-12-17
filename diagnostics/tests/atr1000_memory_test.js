const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { Tuner, runSequence } = require('../host/atr1000_memory_test');
const { capture } = require('../host/atr1000_memory_backup');
const { initialize } = require('../host/atr1000_memory_setup');

const examples = Array.from({ length: 20 }, (_, index) => ({
    slot: index + 1, frequency: 1825 + index, topology: index % 2,
    inductor: index + 1, capacitor: index + 21,
}));

class FakeSocket {
    constructor(count = 30) {
        this.readyState = 1;
        this.listeners = {};
        this.memories = Array.from({ length: count }, (_, index) => ({
            slot: index + 1, topology: 0, inductor: 0, capacitor: 0, frequency: 0,
        }));
        this.commands = [];
        this.slot = 0;
        this.antennaId = 9;
        this.antennaName = '80-10 EFHW';
        this.wrongSelection = false;
    }

    addEventListener(type, handler) {
        (this.listeners[type] ||= []).push(handler);
    }

    emit(bytes) {
        const data = Uint8Array.from(bytes).buffer;
        for (const listener of this.listeners.message || []) listener({ data });
    }

    send(data) {
        const frame = [...data];
        this.commands.push(frame);
        const command = frame[1];
        const payload = frame.slice(3);
        if (command === 7) {
            const [slot, topology, inductor, capacitor, low, high] = payload;
            this.memories[slot - 1] = {
                slot, topology, inductor, capacitor, frequency: low | high << 8,
            };
        } else if (command === 8) {
            if (!this.wrongSelection) this.slot = payload[0];
        } else if (command === 0x22) {
            const name = [...Buffer.from(this.antennaName, 'latin1')];
            queueMicrotask(() => this.emit([255, 0x22, 21, this.antennaId,
                ...name, ...Array(20 - name.length).fill(0)]));
        } else if (command === 0x25) {
            queueMicrotask(() => {
                for (const m of this.memories) {
                    this.emit([255, 7, 13, m.slot, m.inductor, m.capacitor,
                        0, 0, 0, 0, m.frequency & 255, m.frequency >> 8,
                        m.topology, this.antennaId, 0, 0]);
                }
            });
        } else if (command === 6) {
            queueMicrotask(() => this.emit([255, 6, 4, this.slot, 0, 0, this.memories.length]));
        } else if (command === 5) {
            const m = this.memories[this.slot - 1];
            queueMicrotask(() => this.emit([255, 5, 7, m.topology, m.inductor,
                m.capacitor, 0, 0, 0, 0]));
        } else {
            throw new Error(`Unexpected command ${command}`);
        }
    }
}

const antenna = { id: 9, name: '80-10 EFHW' };
const silent = () => {};
const labels = examples.map(item => item.frequency);

function populate(socket) {
    for (const item of examples) socket.memories[item.slot - 1] = { ...item };
}

test('CLI loads backup helpers without circular dependency warnings', () => {
    const script = path.resolve(__dirname, '../host/atr1000_memory_test.js');
    const result = spawnSync(process.execPath,
        [script, 'ws://unused:60001/', antenna.name, 'unexpected-argument'],
        { encoding: 'utf8' });
    assert.equal(result.status, 1);
    assert.match(result.stderr, /Usage/);
    assert.doesNotMatch(result.stderr, /circular dependency/);
});

test('selects existing memories without writes, with two-second spacing', async () => {
    const socket = new FakeSocket();
    populate(socket);
    const delays = [];
    await runSequence(new Tuner(socket), antenna, async ms => delays.push(ms), silent);
    assert.deepEqual(socket.memories.slice(0, 20), examples);
    assert.deepEqual(socket.commands.filter(c => c[1] === 8).map(c => c[3]),
        examples.map(item => item.slot));
    assert.deepEqual(delays, Array(19).fill(2000));
    assert.equal(socket.commands.some(c => c[1] === 7), false);
});

test('selects and verifies updated L/C values rather than overwriting them', async () => {
    const socket = new FakeSocket();
    populate(socket);
    const send = socket.send.bind(socket);
    let listRequests = 0;
    socket.send = frame => {
        if (frame[1] === 0x25 && ++listRequests === 2) {
            socket.memories[0].inductor = 2;
            socket.memories[0].capacitor = 5;
        }
        send(frame);
    };
    await runSequence(new Tuner(socket), antenna, async () => {}, silent);
    assert.equal(socket.memories[0].inductor, 2);
    assert.equal(socket.memories[0].capacitor, 5);
    assert.equal(socket.commands.some(c => c[1] === 7), false);
});

test('does not write when the selected antenna differs', async () => {
    const socket = new FakeSocket();
    socket.antennaName = 'Other';
    await assert.rejects(runSequence(new Tuner(socket), antenna, async () => {}, silent),
        /Antenna changed/);
    assert.equal(socket.commands.some(c => c[1] === 7 || c[1] === 8), false);
});

test('stops if a frequency label is duplicated in another slot', async () => {
    const socket = new FakeSocket();
    populate(socket);
    socket.memories[20].frequency = examples[0].frequency;
    await assert.rejects(runSequence(new Tuner(socket), antenna, async () => {}, silent),
        /does not uniquely identify a memory/);
    assert.equal(socket.commands.some(c => c[1] === 7 || c[1] === 8), false);
});

test('stops immediately when selection is not confirmed', async () => {
    const socket = new FakeSocket();
    populate(socket);
    socket.wrongSelection = true;
    await assert.rejects(runSequence(new Tuner(socket), antenna, async () => {}, silent),
        /Selection unconfirmed: expected M1, got M0/);
    assert.equal(socket.commands.filter(c => c[1] === 8).length, 1);
});

test('discovers labeled slots through M80 and skips unlabeled slots with L/C', async () => {
    const socket = new FakeSocket(80);
    socket.memories[0] = { slot: 1, frequency: 7075, topology: 0, inductor: 1, capacitor: 2 };
    socket.memories[40].inductor = 3;
    socket.memories[79] = { slot: 80, frequency: 14275, topology: 1, inductor: 4, capacitor: 5 };
    const selected = await runSequence(new Tuner(socket), antenna, async () => {}, silent);
    assert.equal(selected, 2);
    assert.deepEqual(socket.commands.filter(c => c[1] === 8).map(c => c[3]), [1, 80]);
    assert.equal(socket.commands.some(c => c[1] === 7), false);
});

test('does not select any slot when no frequency labels exist', async () => {
    const socket = new FakeSocket(20);
    socket.memories[0].inductor = 1;
    await assert.rejects(runSequence(new Tuner(socket), antenna, async () => {}, silent),
        /No frequency-labeled memories/);
    assert.equal(socket.commands.some(c => c[1] === 8), false);
});

test('name initialization preserves existing L/C and topology', async () => {
    const socket = new FakeSocket();
    populate(socket);
    for (const item of socket.memories.slice(0, 20)) item.frequency = 0;
    const tuner = new Tuner(socket);
    const snapshot = await capture(tuner, antenna.name);
    await initialize(tuner, snapshot, 'names', labels, silent);
    assert.deepEqual(socket.memories.slice(0, 20), examples);
    assert.equal(socket.commands.filter(c => c[1] === 7).length, 20);
    assert.equal(socket.commands.filter(c => c[1] === 7).some(c => c[3] > 20), false);
});

test('test reset refuses to touch a non-test antenna', async () => {
    const socket = new FakeSocket();
    const tuner = new Tuner(socket);
    const snapshot = await capture(tuner, antenna.name);
    await assert.rejects(initialize(tuner, snapshot, 'test-reset', labels, silent),
        /antenna named "Antenna2"/);
    assert.equal(socket.commands.some(c => c[1] === 7), false);
});

test('test reset clears and fills M1-M20 without changing later slots', async () => {
    const socket = new FakeSocket();
    socket.antennaName = 'Antenna2';
    socket.memories[20].inductor = 3;
    const tuner = new Tuner(socket);
    const snapshot = await capture(tuner, 'Antenna2');
    await initialize(tuner, snapshot, 'test-reset', labels, silent);
    assert.deepEqual(socket.memories.slice(0, 20), examples);
    assert.equal(socket.memories[20].inductor, 3);
    const writes = socket.commands.filter(c => c[1] === 7);
    assert.equal(writes.length, 40);
    assert.deepEqual(writes[0], [255, 7, 6, 1, 0, 0, 0, 0, 0]);
});

test('name initialization stops before overwriting a changed memory', async () => {
    const socket = new FakeSocket();
    const tuner = new Tuner(socket);
    const snapshot = await capture(tuner, antenna.name);
    socket.memories[0].inductor = 2;
    await assert.rejects(initialize(tuner, snapshot, 'names', labels, silent),
        /readback mismatch for inductor/);
    assert.equal(socket.commands.some(c => c[1] === 7), false);
});
