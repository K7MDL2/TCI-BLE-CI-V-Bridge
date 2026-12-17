const test = require('node:test');
const assert = require('node:assert/strict');
const { capture, restore, validate, copyToAntenna2 } = require('../host/atr1000_memory_backup');

class FakeTuner {
    constructor() {
        this.currentAntenna = { id: 0, name: '80-10 EFHW' };
        this.items = [
            { slot: 1, frequency: 0, topology: 1, inductor: 3, capacitor: 4 },
            { slot: 2, frequency: 1830, topology: 0, inductor: 103, capacitor: 76 },
            { slot: 3, frequency: 0, topology: 0, inductor: 0, capacitor: 0 },
        ];
        this.writes = [];
        this.corruptFinal = false;
    }

    async antenna() { return { ...this.currentAntenna }; }
    async status() { return { slot: 0, count: this.items.length }; }
    async memories() {
        const values = this.items.map(item => ({ ...item }));
        if (this.corruptFinal) values[0].inductor++;
        return values;
    }
    async memory(slot) { return { ...this.items[slot - 1] }; }
    writeMemory(item) {
        this.writes.push(item.slot);
        this.items[item.slot - 1] = { ...item };
    }
}

test('capture preserves every slot, including nonempty zero-frequency records', async () => {
    const tuner = new FakeTuner();
    const backup = await capture(tuner, '80-10 EFHW');
    assert.deepEqual(backup.memories, tuner.items);
    assert.equal(backup.selectedMemory, 0);
    assert.deepEqual(tuner.writes, []);
});

test('restore writes the complete bank and verifies it', async () => {
    const tuner = new FakeTuner();
    const backup = await capture(tuner, '80-10 EFHW');
    tuner.items[0].inductor = 0;
    await restore(tuner, backup, () => {});
    assert.deepEqual(tuner.items, backup.memories);
    assert.deepEqual(tuner.writes, [1, 2, 3]);
});

test('restore refuses the wrong antenna before writing', async () => {
    const tuner = new FakeTuner();
    const backup = await capture(tuner, '80-10 EFHW');
    tuner.currentAntenna.id = 1;
    await assert.rejects(restore(tuner, backup, () => {}), /Antenna changed/);
    assert.deepEqual(tuner.writes, []);
});

test('restore reports a final readback mismatch', async () => {
    const tuner = new FakeTuner();
    const backup = await capture(tuner, '80-10 EFHW');
    tuner.corruptFinal = true;
    await assert.rejects(restore(tuner, backup, () => {}), /readback mismatch/);
});

test('rejects duplicate or invalid memory slots before restore', () => {
    const snapshot = {
        format: 'digibridge-atr1000-memory-backup-v1',
        antenna: { id: 0, name: '80-10 EFHW' },
        memories: [
            { slot: 1, frequency: 1, topology: 0, inductor: 0, capacitor: 0 },
            { slot: 1, frequency: 1, topology: 0, inductor: 0, capacitor: 0 },
        ],
    };
    assert.throws(() => validate(snapshot), /Invalid memory record/);
});

test('copies EFHW records to the separately selected Antenna2 bank', async () => {
    const tuner = new FakeTuner();
    const source = await capture(tuner, '80-10 EFHW');
    tuner.currentAntenna = { id: 1, name: 'Antenna2' };
    tuner.items = tuner.items.map(item => ({
        slot: item.slot, frequency: 0, topology: 0, inductor: 0, capacitor: 0,
    }));
    const target = await capture(tuner, 'Antenna2');
    await copyToAntenna2(tuner, source, target, () => {});
    assert.deepEqual(tuner.items, source.memories);
    assert.deepEqual(tuner.writes, [1, 2, 3]);
});

test('copy refuses to write when Antenna2 is no longer selected', async () => {
    const tuner = new FakeTuner();
    const source = await capture(tuner, '80-10 EFHW');
    tuner.currentAntenna = { id: 1, name: 'Antenna2' };
    const target = await capture(tuner, 'Antenna2');
    tuner.currentAntenna = { id: 0, name: '80-10 EFHW' };
    await assert.rejects(copyToAntenna2(tuner, source, target, () => {}), /Antenna changed/);
    assert.deepEqual(tuner.writes, []);
});
