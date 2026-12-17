// Read-only backup and explicitly confirmed restore of one antenna's memories.
const fs = require('node:fs/promises');
const readline = require('node:readline/promises');
const { stdin, stdout } = require('node:process');
const { connect, checkAntenna, assertMemory } = require('./atr1000_memory_test');

const FORMAT = 'digibridge-atr1000-memory-backup-v1';

function validate(snapshot) {
    if (!snapshot || snapshot.format !== FORMAT ||
        !snapshot.antenna || typeof snapshot.antenna.name !== 'string' ||
        !snapshot.antenna.name || !Number.isInteger(snapshot.antenna.id) ||
        snapshot.antenna.id < 0 || snapshot.antenna.id > 255 ||
        !Array.isArray(snapshot.memories) ||
        snapshot.memories.length < 1 || snapshot.memories.length > 255) {
        throw new Error('Invalid memory backup');
    }
    const seen = new Set();
    for (const item of snapshot.memories) {
        if (!item || !Number.isInteger(item.slot) || item.slot < 1 ||
            item.slot > snapshot.memories.length || seen.has(item.slot) ||
            !Number.isInteger(item.frequency) || item.frequency < 0 || item.frequency > 65535 ||
            !Number.isInteger(item.topology) || item.topology < 0 || item.topology > 1 ||
            !Number.isInteger(item.inductor) || item.inductor < 0 || item.inductor > 127 ||
            !Number.isInteger(item.capacitor) || item.capacitor < 0 || item.capacitor > 127) {
            throw new Error(`Invalid memory record M${item?.slot ?? '?'}`);
        }
        seen.add(item.slot);
    }
}

async function capture(tuner, antennaName) {
    const antenna = await tuner.antenna();
    if (antenna.name !== antennaName) {
        throw new Error(`Wrong antenna: expected "${antennaName}", got "${antenna.name}"`);
    }
    const status = await tuner.status();
    if (!status.count) throw new Error('Tuner reported zero memory slots');
    const first = await tuner.memories(status.count, antenna.id);
    await checkAntenna(tuner, antenna);
    const second = await tuner.memories(status.count, antenna.id);
    await checkAntenna(tuner, antenna);
    const currentStatus = await tuner.status();
    if (currentStatus.count !== status.count) throw new Error('Memory count changed during backup');
    first.sort((a, b) => a.slot - b.slot);
    second.sort((a, b) => a.slot - b.slot);
    for (let i = 0; i < first.length; ++i) assertMemory(second[i], first[i]);
    const snapshot = {
        format: FORMAT,
        capturedAt: new Date().toISOString(),
        antenna,
        selectedMemory: currentStatus.slot,
        memories: second,
    };
    validate(snapshot);
    return snapshot;
}

async function restore(tuner, snapshot, log = console.log) {
    validate(snapshot);
    const { antenna, memories } = snapshot;
    await checkAntenna(tuner, antenna);
    const status = await tuner.status();
    if (status.count !== memories.length) {
        throw new Error(`Memory count changed: backup ${memories.length}, tuner ${status.count}`);
    }
    for (const item of [...memories].sort((a, b) => a.slot - b.slot)) {
        await checkAntenna(tuner, antenna);
        tuner.writeMemory(item);
        const actual = await tuner.memory(item.slot, antenna.id);
        assertMemory(actual, item);
        log(`Restored and verified M${item.slot}`);
    }
    await checkAntenna(tuner, antenna);
    const final = await tuner.memories(memories.length, antenna.id);
    await checkAntenna(tuner, antenna);
    const bySlot = new Map(final.map(item => [item.slot, item]));
    for (const item of memories) {
        const actual = bySlot.get(item.slot);
        if (!actual) throw new Error(`Missing final readback for M${item.slot}`);
        assertMemory(actual, item);
    }
}

async function writeBackup(snapshot, path) {
    validate(snapshot);
    const file = await fs.open(path, 'wx');
    try {
        await file.writeFile(JSON.stringify(snapshot, null, 2) + '\n');
        await file.sync();
    } finally {
        await file.close();
    }
}

async function copyToAntenna2(tuner, source, target, log = console.log) {
    validate(source);
    validate(target);
    if (source.antenna.name !== '80-10 EFHW' || target.antenna.name !== 'Antenna2' ||
        source.antenna.id === target.antenna.id) {
        throw new Error('Copy requires an 80-10 EFHW backup and a distinct Antenna2 target');
    }
    if (source.memories.length !== target.memories.length) throw new Error('Memory counts differ');
    await checkAntenna(tuner, target.antenna);
    const current = new Map((await tuner.memories(target.memories.length, target.antenna.id))
        .map(item => [item.slot, item]));
    for (const item of target.memories) {
        const actual = current.get(item.slot);
        if (!actual) throw new Error(`Missing target memory M${item.slot}`);
        assertMemory(actual, item);
    }
    await restore(tuner, { ...source, antenna: target.antenna }, log);
}

async function main() {
    const [mode, url, ...args] = process.argv.slice(2);
    if (typeof WebSocket !== 'function') throw new Error('Node.js 22 or later is required');
    if (!url || !url.startsWith('ws://') ||
        (mode === 'backup' || mode === 'copy-to-antenna2' ? args.length !== 2 :
            mode === 'restore' ? args.length !== 1 : true)) {
        throw new Error('Usage: backup ws://TUNER:60001/ "EXACT ANTENNA NAME" FILE\n' +
            '   or: restore ws://TUNER:60001/ FILE\n' +
            '   or: copy-to-antenna2 ws://TUNER:60001/ SOURCE_BACKUP NEW_TARGET_BACKUP');
    }
    let snapshot;
    if (mode === 'restore' || mode === 'copy-to-antenna2') {
        snapshot = JSON.parse(await fs.readFile(args[0], 'utf8'));
        validate(snapshot);
        if (mode === 'copy-to-antenna2' && snapshot.antenna.name !== '80-10 EFHW') {
            throw new Error('Copy requires an 80-10 EFHW backup');
        }
        console.log(mode === 'restore'
            ? `WARNING: restoring ${snapshot.memories.length} memories for "${snapshot.antenna.name}" overwrites tuner settings.`
            : `WARNING: copying ${snapshot.memories.length} memories to Antenna2 overwrites its memory bank.`);
        console.log('Disable RF and amplifier keying; prevent other clients from changing the tuner.');
        const confirmation = mode === 'restore'
            ? `RESTORE ${snapshot.antenna.name} RF OFF` : 'COPY TO ANTENNA2 RF OFF';
        const input = readline.createInterface({ input: stdin, output: stdout });
        let response;
        try {
            response = await input.question(`Type "${confirmation}" to continue: `);
        } finally {
            input.close();
        }
        if (response !== confirmation) throw new Error('Cancelled; no tuner commands sent');
    }
    const tuner = await connect(url);
    try {
        if (mode === 'backup') {
            snapshot = await capture(tuner, args[0]);
            await writeBackup(snapshot, args[1]);
            console.log(`Saved ${snapshot.memories.length} memories for ${snapshot.antenna.name} to ${args[1]}`);
        } else if (mode === 'restore') {
            await restore(tuner, snapshot);
            console.log('Restore complete; all saved memory records verified.');
        } else {
            const target = await capture(tuner, 'Antenna2');
            if (target.antenna.id === snapshot.antenna.id ||
                target.memories.length !== snapshot.memories.length) {
                throw new Error('Target antenna ID or memory count is incompatible');
            }
            await writeBackup(target, args[1]);
            console.log(`Saved Antenna2 backup to ${args[1]}`);
            await copyToAntenna2(tuner, snapshot, target);
            console.log('Copy complete; all Antenna2 memory records verified.');
        }
    } finally {
        tuner.socket.close();
    }
}

if (require.main === module) {
    main().catch(error => {
        console.error(`ATR-1000 memory backup failed: ${error.message}`);
        process.exitCode = 1;
    });
}

module.exports = { capture, restore, validate, writeBackup, copyToAntenna2 };
