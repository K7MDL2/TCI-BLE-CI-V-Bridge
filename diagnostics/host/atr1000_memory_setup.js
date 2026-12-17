// Explicit ATR-1000 name initialization and isolated test-bank reset.
const readline = require('node:readline/promises');
const { stdin, stdout } = require('node:process');
const { bands } = require('./atr1000_memory_plan');
const { connect, checkAntenna, assertMemory } = require('./atr1000_memory_test');
const { capture, validate, writeBackup } = require('./atr1000_memory_backup');

async function initialize(tuner, snapshot, mode, labels, log = console.log) {
    validate(snapshot);
    if (!['names', 'test-reset'].includes(mode)) throw new Error('Invalid initialization mode');
    if (mode === 'test-reset' && snapshot.antenna.name !== 'Antenna2') {
        throw new Error('Test reset requires the antenna named "Antenna2"');
    }
    if (snapshot.memories.length < labels.length) throw new Error('Not enough memory slots');
    if (new Set(labels).size !== labels.length) throw new Error('Duplicate initialization labels');
    const existing = new Map(snapshot.memories.map(item => [item.slot, item]));
    const outside = snapshot.memories.filter(item => item.slot > labels.length);
    if (outside.some(item => labels.includes(item.frequency))) {
        throw new Error('A desired frequency label already exists outside M1-M20');
    }

    await checkAntenna(tuner, snapshot.antenna);
    const status = await tuner.status();
    if (status.count !== snapshot.memories.length) throw new Error('Memory count changed');
    const written = [];
    for (let index = 0; index < labels.length; ++index) {
        const slot = index + 1;
        const original = existing.get(slot);
        await checkAntenna(tuner, snapshot.antenna);
        assertMemory(await tuner.memory(slot, snapshot.antenna.id), original);
        let current = original;
        if (mode === 'test-reset') {
            current = { slot, frequency: 0, topology: 0, inductor: 0, capacitor: 0 };
            tuner.writeMemory(current);
            assertMemory(await tuner.memory(slot, snapshot.antenna.id), current);
        }
        const desired = {
            slot, frequency: labels[index],
            topology: mode === 'names' ? current.topology : index % 2,
            inductor: mode === 'names' ? current.inductor : index + 1,
            capacitor: mode === 'names' ? current.capacitor : index + 21,
        };
        await checkAntenna(tuner, snapshot.antenna);
        if (mode === 'test-reset' || desired.frequency !== current.frequency) {
            tuner.writeMemory(desired);
            assertMemory(await tuner.memory(slot, snapshot.antenna.id), desired);
        }
        written.push(desired);
        log(`Verified M${slot}: ${(desired.frequency / 1000).toFixed(3)} MHz`);
    }
    await checkAntenna(tuner, snapshot.antenna);
    const final = new Map((await tuner.memories(status.count, snapshot.antenna.id))
        .map(item => [item.slot, item]));
    for (const item of written) {
        const actual = final.get(item.slot);
        if (!actual) throw new Error(`Missing final readback for M${item.slot}`);
        assertMemory(actual, item);
    }
    await checkAntenna(tuner, snapshot.antenna);
}

async function main() {
    const [mode, url, antennaName, backupPath, ...extra] = process.argv.slice(2);
    if (!['names', 'test-reset'].includes(mode) || !url || !url.startsWith('ws://') ||
        !antennaName || !backupPath || extra.length) {
        throw new Error('Usage: node atr1000_memory_setup.js names|test-reset ws://TUNER:60001/ "EXACT ANTENNA NAME" NEW_BACKUP_FILE');
    }
    if (mode === 'test-reset' && antennaName !== 'Antenna2') {
        throw new Error('Test reset requires the antenna named "Antenna2"');
    }
    if (typeof WebSocket !== 'function') throw new Error('Node.js 22 or later is required');
    console.log(mode === 'names'
        ? 'M1-M20 frequency names will be rewritten; L/C and topology will be preserved.'
        : 'WARNING: all M1-M20 names and L/C settings will be cleared and replaced with test values.');
    console.log('Disable RF and amplifier keying; prevent other clients from changing the tuner.');
    if (mode === 'test-reset') console.log('Test values are not tuned; do not transmit with them.');
    const confirmation = mode === 'names' ? 'INITIALIZE NAMES RF OFF' : 'RESET TEST RF OFF';
    const input = readline.createInterface({ input: stdin, output: stdout });
    let response;
    try {
        response = await input.question(`Type "${confirmation}" to continue: `);
    } finally {
        input.close();
    }
    if (response !== confirmation) throw new Error('Cancelled; no tuner commands sent');
    const tuner = await connect(url);
    try {
        const snapshot = await capture(tuner, antennaName);
        await writeBackup(snapshot, backupPath);
        console.log(`Saved pre-initialization backup to ${backupPath}`);
        await initialize(tuner, snapshot, mode, bands.flatMap(band => band.labels));
        console.log('Initialization complete.');
    } finally {
        tuner.socket.close();
    }
}

module.exports = { initialize };

if (require.main === module) {
    main().catch(error => {
        console.error(`ATR-1000 memory initialization failed: ${error.message}`);
        process.exitCode = 1;
    });
}
