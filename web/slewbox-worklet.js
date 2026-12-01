export const RATE = 48000;
export const MAX_SECONDS = 600;
const TAU = 6.2831853071795864769;
const TABLE_SIZE = 2048;
const MASK = TABLE_SIZE - 1;
const VOICES = 16;
const GRAINS = 24;

export const PARAMS = Object.freeze({
    cutoffHz: [20, 12000, 1, "Cutoff (Hz)"],
    resonance: [0, 0.98, 0.01, "Resonance"],
    attackSec: [0, 5, 0.001, "Attack (s)"],
    decaySec: [0, 5, 0.001, "Decay (s)"],
    sustain: [0, 1, 0.01, "Sustain"],
    releaseSec: [0, 10, 0.001, "Release (s)"],
    detuneCents: [0, 100, 1, "Detune (cents)"],
    fmRatio: [0.125, 16, 0.001, "FM ratio"],
    fmIndex: [0, 20, 0.01, "FM index"],
    grainSizeMs: [8, 200, 1, "Grain size (ms)"],
    grainDensity: [1, 100, 1, "Grains / s"],
    drive: [0.1, 12, 0.01, "Drive"],
    gain: [0, 1, 0.01, "Gain"],
});

export const ENGINES = Object.freeze(["saw", "granular", "fm", "sub"]);
const VALUES = [
    [3600, 0.28, 0.012, 0.18, 0.65, 0.22, 9, 2, 3, 75, 32, 1.2, 0.65],
    [6200, 0.22, 0.08, 0.30, 0.76, 0.42, 31, 2, 3, 95, 45, 1.25, 0.75],
    [9200, 0.12, 0.003, 0.69, 0.17, 0.45, 0, 2.01, 4.6, 75, 32, 1.0, 0.55],
    [370, 0.25, 0.008, 0.19, 0.77, 0.18, 0, 2, 3, 75, 32, 1.35, 0.66],
];

export function preset(engine) {
    const values = VALUES[ENGINES.indexOf(engine)];
    if (!values) throw new Error("Unknown engine: " + engine);
    const patch = {engine};
    Object.keys(PARAMS).forEach((key, i) => { patch[key] = values[i]; });
    return patch;
}

export function validatePatch(input) {
    if (input === null || typeof input !== "object" || Array.isArray(input))
        throw new Error("Patch must be a JSON object");
    const patch = preset("saw");
    for (const [key, value] of Object.entries(input)) {
        if (key === "engine") {
            if (!ENGINES.includes(value)) throw new Error("Unknown engine");
        } else {
            if (!Object.hasOwn(PARAMS, key)) throw new Error("Unknown patch field: " + key);
            const [min, max] = PARAMS[key];
            if (!Number.isFinite(value) || value < min || value > max)
                throw new Error("Patch field out of range: " + key);
        }
        patch[key] = value;
    }
    return patch;
}

export const frameAt = seconds => Math.floor(seconds * RATE + 0.5);
const trim = s => s.replace(/^[ \t\r\n]+|[ \t\r\n]+$/g, "");
export function decimal(text) {
    const s = trim(text);
    if (!/^-?(?:0|[1-9][0-9]*)(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?$/.test(s) ||
        !Number.isFinite(Number(s))) throw new Error("Invalid decimal number");
    return Number(s);
}

export function parseSequence(text) {
    const items = text.split(",");
    if (items.length > 4096) throw new Error("Use at most 4096 notes");
    return items.map(item => {
        const parts = item.split(":");
        if (parts.length !== 3) throw new Error("Use pitch:start:duration for each note");
        const p = trim(parts[0]);
        if (!/^[0-9]+$/.test(p) || Number(p) > 127) throw new Error("MIDI notes must be 0 through 127");
        const start = decimal(parts[1]), duration = decimal(parts[2]);
        if (start < 0 || duration <= 0 || start + duration > MAX_SECONDS)
            throw new Error("Sequence notes must fit within 0 through 600 seconds");
        return {pitch: Number(p), start, duration};
    });
}

export function schedule(notes) {
    const events = [];
    notes.forEach(({pitch, start, duration}, i) => {
        const first = frameAt(start);
        const last = Math.max(first + 1, frameAt(start + duration));
        events.push({frame: first, id: i + 1, pitch, on: true});
        events.push({frame: last, id: i + 1, pitch, on: false});
    });
    events.sort((a, b) => a.frame - b.frame || Number(a.on) - Number(b.on) || a.id - b.id);
    return events;
}

export function sequenceFrames(events, patch) {
    if (!events.length) return 1;
    return Math.min(frameAt(MAX_SECONDS), events[events.length - 1].frame + frameAt(patch.releaseSec));
}

const wrap = x => x - Math.floor(x);
function polyBlep(phase, step) {
    if (phase < step) {
        const x = phase / step;
        return x + x - x * x - 1;
    }
    if (phase > 1 - step) {
        const x = (phase - 1) / step;
        return x * x + x + x + 1;
    }
    return 0;
}
const saw = (phase, step) => 2 * phase - 1 - polyBlep(phase, step);

const OFF = 0, ATTACK = 1, DECAY = 2, SUSTAIN = 3, RELEASE = 4;
class Envelope {
    stage = OFF;
    remaining = 0;
    value = 0;

    begin(p) { this.value = 0; this.stage = ATTACK; this.remaining = frameAt(p.attackSec); }
    stop(p) {
        this.remaining = frameAt(p.releaseSec);
        this.stage = this.remaining ? RELEASE : OFF;
        if (this.stage === OFF) this.value = 0;
    }

    tick(p) {
        for (;;) {
            if (this.stage === OFF) return 0;
            if (this.stage === SUSTAIN) return this.value = p.sustain;
            const target = this.stage === ATTACK ? 1 : this.stage === DECAY ? p.sustain : 0;
            if (this.remaining) {
                this.value += (target - this.value) / this.remaining;
                --this.remaining;
                if (this.stage === RELEASE && !this.remaining) this.stage = OFF;
                return this.value;
            }
            this.value = target;
            if (this.stage === ATTACK) {
                this.stage = DECAY;
                this.remaining = frameAt(p.decaySec);
            } else {
                this.stage = SUSTAIN;
            }
        }
    }
}

class Filter {
    low = 0;
    band = 0;
    previous = 0;

    reset() { this.low = this.band = this.previous = 0; }

    step(input, frequency, damping) {
        this.low += frequency * this.band;
        this.band += frequency * (input - this.low - damping * this.band);
        return this.low;
    }

    tick(input, frequency, damping) {
        const midway = this.step((this.previous + input) * 0.5, frequency, damping);
        this.previous = input;
        return (midway + this.step(input, frequency, damping)) * 0.5;
    }
}

class Voice {
    env = new Envelope();
    left = new Filter();
    right = new Filter();
    grains = Array.from({length: GRAINS}, () => ({phase: 0, step: 0, pan: 0, age: 0, length: 0}));
    id = 0;
    order = 0;
    rng = 0;
    velocity = 0;
    step = 0;
    a = 0;
    b = 0;
    sub = 0;
    fm = 0;
    fmDepth = 0;
    untilGrain = 0;
    grainL = 0;
    grainR = 0;

    resetGrains() {
        this.untilGrain = 0;
        for (let i = 0; i < GRAINS; ++i) this.grains[i].length = 0;
    }

    random() {
        this.rng ^= this.rng << 13;
        this.rng ^= this.rng >>> 17;
        this.rng ^= this.rng << 5;
        return (this.rng >>> 0) / 4294967296;
    }
}

function lookup(table, phase) {
    const index = phase * TABLE_SIZE;
    const i = Math.floor(index);
    const first = table[i & MASK];
    return first + (table[(i + 1) & MASK] - first) * (index - i);
}

class Synth {
    voices = Array.from({length: VOICES}, () => new Voice());
    table = new Float64Array(TABLE_SIZE);
    window = new Float64Array(TABLE_SIZE);
    order = 0;
    left = 0;
    right = 0;

    constructor(patch) {
        for (let i = 0; i < TABLE_SIZE; ++i) {
            const angle = TAU * i / TABLE_SIZE;
            this.table[i] = 0.74 * Math.sin(angle) + 0.18 * Math.sin(angle * 2) + 0.08 * Math.sin(angle * 3);
            this.window[i] = 0.5 - 0.5 * Math.cos(angle);
        }
        this.setPatch(patch);
    }

    setPatch(p) {
        if (this.patch && p.engine !== this.patch.engine)
            for (let i = 0; i < VOICES; ++i) this.voices[i].resetGrains();
        this.patch = p;
        this.coefficient = 2 * Math.sin(TAU * p.cutoffHz / (4 * RATE));
        this.damping = 1.6 - 1.5 * p.resonance;
        this.detune = Math.pow(2, p.detuneCents / 1200);
        this.grainFrames = frameAt(p.grainSizeMs / 1000);
        this.grainPeriod = RATE / p.grainDensity;
        this.grainGain = 1.5 / Math.sqrt(Math.max(1, this.grainFrames / this.grainPeriod));
    }

    noteOn(pitch, id, velocity) {
        let v = this.voices[0];
        for (let i = 0; i < VOICES; ++i) {
            const candidate = this.voices[i];
            if (candidate.env.stage === OFF) { v = candidate; break; }
            if (candidate.order < v.order) v = candidate;
        }
        v.id = id;
        v.order = ++this.order;
        v.rng = 0x9e3779b9 ^ Math.imul(pitch + 1, 0x85ebca6b);
        v.velocity = velocity;
        v.step = 440 * Math.pow(2, (pitch - 69) / 12) / RATE;
        v.a = v.b = v.sub = v.fm = 0;
        v.fmDepth = 1;
        v.env.begin(this.patch);
        v.left.reset();
        v.right.reset();
        v.resetGrains();
    }

    noteOff(id) {
        for (let i = 0; i < VOICES; ++i) {
            const v = this.voices[i];
            if (v.id === id && v.env.stage !== OFF && v.env.stage !== RELEASE)
                v.env.stop(this.patch);
        }
    }

    granular(v) {
        if (v.untilGrain <= 0) {
            for (let i = 0; i < GRAINS; ++i) {
                const g = v.grains[i];
                if (g.length) continue;
                g.phase = v.random();
                g.step = v.step * Math.pow(this.detune, 2 * v.random() - 1);
                g.pan = v.random();
                g.age = 0;
                g.length = this.grainFrames;
                break;
            }
            v.untilGrain += this.grainPeriod;
        }
        --v.untilGrain;
        let l = 0, r = 0;
        for (let i = 0; i < GRAINS; ++i) {
            const g = v.grains[i];
            if (!g.length) continue;
            const sample = lookup(this.table, g.phase) * lookup(this.window, g.age / g.length);
            l += sample * (1 - g.pan);
            r += sample * g.pan;
            g.phase = wrap(g.phase + g.step);
            if (++g.age === g.length) g.length = 0;
        }
        v.grainL = l * this.grainGain;
        v.grainR = r * this.grainGain;
    }

    tick() {
        const p = this.patch;
        let mixL = 0, mixR = 0;
        for (let i = 0; i < VOICES; ++i) {
            const v = this.voices[i];
            if (v.env.stage === OFF) continue;
            const level = v.env.tick(p) * v.velocity;
            if (v.env.stage === OFF) continue;
            let l = 0, r = 0;
            switch (p.engine) {
                case "saw": {
                    const stepA = v.step / this.detune, stepB = v.step * this.detune;
                    const a = saw(v.a, stepA), b = saw(v.b, stepB);
                    const sub = 0.22 * Math.sin(TAU * v.sub);
                    l = 0.57 * a + 0.21 * b + sub;
                    r = 0.21 * a + 0.57 * b + sub;
                    v.a = wrap(v.a + stepA); v.b = wrap(v.b + stepB);
                    v.sub = wrap(v.sub + 0.5 * v.step);
                    break;
                }
                case "granular":
                    this.granular(v);
                    l = v.grainL; r = v.grainR;
                    break;
                case "fm":
                    l = r = Math.sin(TAU * v.a + p.fmIndex * v.fmDepth * Math.sin(TAU * v.fm));
                    v.a = wrap(v.a + v.step);
                    v.fm = wrap(v.fm + v.step * p.fmRatio);
                    v.fmDepth *= 0.99986;
                    break;
                case "sub":
                    l = r = 0.83 * Math.sin(TAU * v.sub) + 0.17 * saw(v.a, v.step);
                    v.a = wrap(v.a + v.step);
                    v.sub = wrap(v.sub + 0.5 * v.step);
                    break;
            }
            mixL += Math.tanh(v.left.tick(l, this.coefficient, this.damping) * p.drive) * level;
            mixR += Math.tanh(v.right.tick(r, this.coefficient, this.damping) * p.drive) * level;
        }
        this.left = 0.97 * Math.tanh(mixL * p.gain);
        this.right = 0.97 * Math.tanh(mixR * p.gain);
    }
}

if (typeof registerProcessor === "function") {
    class SlewboxProcessor extends AudioWorkletProcessor {
        constructor(options) {
            super();
            if (sampleRate !== RATE) throw new Error("Slewbox requires a 48 kHz AudioContext");
            const configuration = options.processorOptions || {};
            this.synth = new Synth(validatePatch(configuration.patch ?? preset("saw")));
            this.events = configuration.events || [];
            this.frame = 0;
            this.eventIndex = 0;
            this.port.onmessage = ({data}) => {
                if (data.type === "patch") this.synth.setPatch(data.patch);
                if (data.type === "on") this.synth.noteOn(data.pitch, data.id, data.velocity);
                if (data.type === "off") this.synth.noteOff(data.id);
            };
        }

        process(_inputs, outputs) {
            const left = outputs[0][0], right = outputs[0][1];
            if (!left || !right) return true;
            const synth = this.synth;
            const events = this.events;
            let event = this.eventIndex, frame = this.frame;
            for (let i = 0; i < left.length; ++i, ++frame) {
                while (event < events.length && events[event].frame <= frame) {
                    const e = events[event++];
                    if (e.on) synth.noteOn(e.pitch, e.id, 1);
                    else synth.noteOff(e.id);
                }
                synth.tick();
                left[i] = synth.left;
                right[i] = synth.right;
            }
            this.eventIndex = event;
            this.frame = frame;
            return true;
        }
    }
    registerProcessor("slewbox", SlewboxProcessor);
}

export function wavPCM16(audio) {
    const size = audio.length * 4;
    if (size > 0xffffffff - 36) throw new RangeError("WAV exceeds the RIFF size limit");
    const buffer = new ArrayBuffer(44 + size);
    const wav = new DataView(buffer);
    const tag = (offset, text) => {
        for (let i = 0; i < 4; ++i) wav.setUint8(offset + i, text.charCodeAt(i));
    };
    tag(0, "RIFF"); wav.setUint32(4, 36 + size, true);
    tag(8, "WAVE"); tag(12, "fmt "); wav.setUint32(16, 16, true);
    wav.setUint16(20, 1, true); wav.setUint16(22, 2, true); wav.setUint32(24, RATE, true);
    wav.setUint32(28, RATE * 4, true); wav.setUint16(32, 4, true); wav.setUint16(34, 16, true);
    tag(36, "data"); wav.setUint32(40, size, true);
    const l = audio.getChannelData(0), r = audio.getChannelData(1);
    const pcm = sample => {
        const x = Number.isFinite(sample) ? Math.max(-1, Math.min(1, sample)) : 0;
        return x < 0 ? Math.ceil(x * 32768 - 0.5) : Math.floor(x * 32767 + 0.5);
    };
    for (let i = 0, offset = 44; i < audio.length; ++i, offset += 4) {
        wav.setInt16(offset, pcm(l[i]), true);
        wav.setInt16(offset + 2, pcm(r[i]), true);
    }
    return buffer;
}
