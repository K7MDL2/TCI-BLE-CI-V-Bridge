// Standalone ATR-1000 bench diagnostic. Requires Node.js 22 or later.
const readline = require('node:readline/promises');
const { stdin, stdout } = require('node:process');

const TIMEOUT_MS = 8000;
const STEP_MS = 2000;
const CONFIRMATION = 'SELECT MEMORIES RF OFF';

const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

class Tuner {
    constructor(socket) {
        this.socket = socket;
        this.pending = null;
        this.failure = null;
        socket.binaryType = 'arraybuffer';
        socket.addEventListener('message', event => {
            if (!(event.data instanceof ArrayBuffer)) {
                this.fail(new Error('Received a non-binary tuner message'));
                return;
            }
            const frame = new Uint8Array(event.data);
            if (frame.length < 3 || frame[0] !== 0xff || frame[2] !== frame.length - 3) {
                this.fail(new Error('Received an invalid tuner frame'));
                return;
            }
            if (!this.pending) return;
            try {
                const value = this.pending.match(frame);
                if (value !== undefined) this.finish(null, value);
            } catch (error) {
                this.fail(error);
            }
        });
        socket.addEventListener('error', () => this.fail(new Error('Tuner WebSocket error')));
        socket.addEventListener('close', () => this.fail(new Error('Tuner WebSocket closed')));
    }

    finish(error, value) {
        if (!this.pending) return;
        const pending = this.pending;
        this.pending = null;
        clearTimeout(pending.timer);
        if (error) pending.reject(error);
        else pending.resolve(value);
    }

    fail(error) {
        this.failure = error;
        this.finish(error);
    }

    send(command, payload = []) {
        if (this.failure) throw this.failure;
        if (this.socket.readyState !== 1) throw new Error('Tuner WebSocket is not open');
        this.socket.send(Uint8Array.from([0xff, command, payload.length, ...payload]));
    }

    request(command, payload, match) {
        if (this.failure) return Promise.reject(this.failure);
        if (this.pending) return Promise.reject(new Error('Concurrent tuner requests are not supported'));
        return new Promise((resolve, reject) => {
            const timer = setTimeout(() => this.finish(new Error(
                `Timed out waiting for tuner response to command 0x${command.toString(16)}`
            )), TIMEOUT_MS);
            this.pending = { match, resolve, reject, timer };
            try {
                this.send(command, payload);
            } catch (error) {
                this.finish(error);
            }
        });
    }

    antenna() {
        return this.request(0x22, [], frame => {
            if (frame[1] !== 0x22 || frame.length !== 24) return;
            const bytes = frame.slice(4, 24);
            const zero = bytes.indexOf(0);
            const name = Buffer.from(zero < 0 ? bytes : bytes.slice(0, zero)).toString('latin1').trim();
            return { id: frame[3], name };
        });
    }

    memory(slot, antennaId) {
        return this.request(0x25, [], frame => {
            if (frame[1] !== 0x07 || ![14, 16].includes(frame.length) ||
                frame[3] !== slot || frame[13] !== antennaId ||
                (frame.length === 16 && frame[14] !== 0)) return;
            return {
                slot: frame[3], inductor: frame[4], capacitor: frame[5],
                frequency: frame[10] | (frame[11] << 8), topology: frame[12],
            };
        });
    }

    memories(count, antennaId) {
        const found = new Map();
        return this.request(0x25, [], frame => {
            if (frame[1] !== 0x07 || ![14, 16].includes(frame.length) ||
                frame[3] < 1 || frame[3] > count || frame[13] !== antennaId ||
                (frame.length === 16 && frame[14] !== 0)) return;
            found.set(frame[3], {
                slot: frame[3], inductor: frame[4], capacitor: frame[5],
                frequency: frame[10] | (frame[11] << 8), topology: frame[12],
                raw: Buffer.from(frame).toString('hex'),
            });
            if (found.size === count) return [...found.values()];
        });
    }

    writeMemory(item) {
        this.send(0x07, [item.slot, item.topology, item.inductor, item.capacitor,
            item.frequency & 0xff, item.frequency >> 8]);
    }

    select(slot) {
        this.send(0x08, [slot]);
    }

    status() {
        return this.request(0x06, [], frame => {
            if (frame[1] !== 0x06 || frame.length !== 7) return;
            return { slot: frame[3], count: frame[6] };
        });
    }

    relay() {
        return this.request(0x05, [], frame => {
            if (frame[1] !== 0x05 || frame.length !== 10) return;
            return { topology: frame[3], inductor: frame[4], capacitor: frame[5] };
        });
    }
}

async function checkAntenna(tuner, expected) {
    const actual = await tuner.antenna();
    if (actual.id !== expected.id || actual.name !== expected.name) {
        throw new Error(`Antenna changed: expected ${expected.name} (ID ${expected.id}), ` +
            `got ${actual.name} (ID ${actual.id})`);
    }
}

function assertMemory(actual, expected) {
    for (const key of ['slot', 'frequency', 'topology', 'inductor', 'capacitor']) {
        if (actual[key] !== expected[key]) {
            throw new Error(`M${expected.slot} readback mismatch for ${key}: ` +
                `expected ${expected[key]}, got ${actual[key]}`);
        }
    }
}

async function runSequence(tuner, antenna, delay = sleep, log = console.log) {
    const status = await tuner.status();
    if (!status.count) throw new Error('Tuner reported zero memory slots');
    await checkAntenna(tuner, antenna);
    const memories = await tuner.memories(status.count, antenna.id);
    await checkAntenna(tuner, antenna);
    const resolved = memories.filter(memory => memory.frequency > 0)
        .sort((a, b) => a.slot - b.slot);
    if (!resolved.length) throw new Error('No frequency-labeled memories found');
    const seen = new Set();
    for (const memory of resolved) {
        if (seen.has(memory.frequency)) {
            throw new Error(`Frequency label ${(memory.frequency / 1000).toFixed(3)} MHz ` +
                'does not uniquely identify a memory');
        }
        seen.add(memory.frequency);
    }
    for (let index = 0; index < resolved.length; ++index) {
        await checkAntenna(tuner, antenna);
        const actual = await tuner.memory(resolved[index].slot, antenna.id);
        if (actual.frequency !== resolved[index].frequency) {
            throw new Error(`M${actual.slot} frequency label changed before selection`);
        }
        tuner.select(actual.slot);
        const selected = await tuner.status();
        if (selected.slot !== actual.slot) {
            throw new Error(`Selection unconfirmed: expected M${actual.slot}, got M${selected.slot}`);
        }
        const relay = await tuner.relay();
        for (const key of ['topology', 'inductor', 'capacitor']) {
            if (relay[key] !== actual[key]) {
                throw new Error(`M${actual.slot} relay mismatch for ${key}: ` +
                    `expected ${actual[key]}, got ${relay[key]}`);
            }
        }
        await checkAntenna(tuner, antenna);
        log(`Confirmed ${(actual.frequency / 1000).toFixed(3)} MHz: M${actual.slot}, relay masks match`);
        if (index + 1 < resolved.length) await delay(STEP_MS);
    }
    return resolved.length;
}

async function connect(url) {
    const socket = new WebSocket(url);
    const tuner = new Tuner(socket);
    await new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
            socket.close();
            reject(new Error('Timed out connecting to tuner'));
        }, TIMEOUT_MS);
        socket.addEventListener('open', () => { clearTimeout(timer); resolve(); }, { once: true });
        socket.addEventListener('error', () => {
            clearTimeout(timer);
            reject(new Error('Failed to connect to tuner'));
        }, { once: true });
        socket.addEventListener('close', () => {
            clearTimeout(timer);
            reject(new Error('Tuner WebSocket closed while connecting'));
        }, { once: true });
    });
    return tuner;
}

async function main() {
    const [url, antennaName, ...extra] = process.argv.slice(2);
    if (!url || !antennaName || extra.length || !url.startsWith('ws://')) {
        throw new Error('Usage: node atr1000_memory_test.js ws://TUNER:60001/ "EXACT ANTENNA NAME"');
    }
    if (typeof WebSocket !== 'function') throw new Error('Node.js 22 or later is required');
    console.log('This selects each frequency-labeled memory; it does not edit memory values.');
    console.log('Disable RF and amplifier keying; do not operate the tuner from another client.');
    const input = readline.createInterface({ input: stdin, output: stdout });
    let response;
    try {
        response = await input.question(`Type "${CONFIRMATION}" to continue: `);
    } finally {
        input.close();
    }
    if (response !== CONFIRMATION) throw new Error('Cancelled; no tuner commands sent');
    const tuner = await connect(url);
    try {
        const antenna = await tuner.antenna();
        if (antenna.name !== antennaName) {
            throw new Error(`Wrong antenna: expected "${antennaName}", got "${antenna.name}"`);
        }
        console.log(`Antenna ${antenna.name} (ID ${antenna.id}); beginning selection test`);
        const selected = await runSequence(tuner, antenna);
        console.log(`All ${selected} memory selections confirmed.`);
    } finally {
        tuner.socket.close();
    }
}

module.exports = { Tuner, runSequence, STEP_MS, connect, checkAntenna, assertMemory };

if (require.main === module) {
    main().catch(error => {
        console.error(`ATR-1000 memory test failed: ${error.message}`);
        process.exitCode = 1;
    });
}
