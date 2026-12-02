import assert from "node:assert/strict";
import {execFileSync, spawnSync} from "node:child_process";
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {tmpdir} from "node:os";
import {join, resolve} from "node:path";

const cli = resolve(process.argv[2]);
const source = readFileSync(new URL("../web/slewbox-worklet.js", import.meta.url));
let Processor;
globalThis.sampleRate = 48000;
globalThis.AudioWorkletProcessor = class { port = {}; };
globalThis.registerProcessor = (name, processor) => {
    assert.equal(name, "slewbox");
    Processor = processor;
};
// Load the browser's ES module without changing the package type or copying it.
const {ENGINES, parseSequence, preset, schedule, sequenceFrames, wavPCM16} =
    await import("data:text/javascript;base64," + source.toString("base64"));

function renderWorklet(patch, sequence, frames) {
    const events = schedule(parseSequence(sequence));
    const length = frames ?? sequenceFrames(events, patch);
    const worklet = new Processor({processorOptions: {patch, events}});
    const left = new Float32Array(length), right = new Float32Array(length);
    const blocks = [128, 63, 257];
    for (let frame = 0, block = 0; frame < length; ++block) {
        const end = Math.min(length, frame + blocks[block % blocks.length]);
        assert.equal(worklet.process([], [[left.subarray(frame, end), right.subarray(frame, end)]]), true);
        frame = end;
    }
    return Buffer.from(wavPCM16({
        length,
        getChannelData: channel => channel === 0 ? left : right,
    }));
}

const dir = mkdtempSync(join(tmpdir(), "slewbox-test-"));
try {
    const patchFile = join(dir, "patch.json"), wavFile = join(dir, "render.wav");
    const sequence = "60:0:0.11,60:0.035:0.08,67:0.11:0.09,127:0.113:0.1";
    function compare(patch, seq, frames, expectedFrames, label) {
        writeFileSync(patchFile, JSON.stringify(patch));
        const args = ["render", "--patch", patchFile, "--seq", seq, "--out", wavFile, "--json"];
        if (frames !== undefined) args.push("--seconds", String(frames / sampleRate));
        const metadata = JSON.parse(execFileSync(cli, args, {encoding: "utf8"}));
        assert.equal(metadata.frames, expectedFrames, label);
        assert.equal(metadata.sampleRate, 48000, label);
        assert.equal(metadata.channels, 2, label);
        assert.ok(metadata.peak > 0 && metadata.peak < 1, label);
        const native = readFileSync(wavFile), web = renderWorklet(patch, seq, frames);
        assert.equal(native.length, 44 + expectedFrames * 4, label);
        assert.equal(web.length, native.length, label);
        assert.deepEqual(web.subarray(0, 44), native.subarray(0, 44), label);
        for (let offset = 44; offset < native.length; offset += 2) {
            const delta = Math.abs(native.readInt16LE(offset) - web.readInt16LE(offset));
            if (delta > 1) {
                assert.fail(`${label}: PCM sample ${(offset - 44) / 2} differs by ${delta}`);
            }
        }
        console.log(`${label}: ${expectedFrames} frames, WAV header and PCM parity passed`);
    }
    for (const engine of ENGINES) {
        const patch = preset(engine);
        compare(patch, sequence, 14400, 14400, engine);
    }

    const tiny = {...preset("saw"), attackSec: 0, releaseSec: 0.000032};
    compare(tiny, "60:0.0000125:0.000001", undefined, 4, "Automatic length");

    const heldNotes = Array.from({length: 16}, (_, i) => `${48 + i}:0:${i === 0 ? 0.03 : 0.09}`);
    const crowded = [...heldNotes, "72:0.02:0.06"].join(",");
    const oldestReleasedLater = ["48:0:0.05", ...heldNotes.slice(1), "72:0.02:0.06"].join(",");
    const patch = preset("saw");
    assert.deepEqual(renderWorklet(patch, crowded, 4800), renderWorklet(patch, oldestReleasedLater, 4800),
        "release for a stolen voice must leave its replacement playing");
    compare(patch, crowded, 4800, 4800, "Voice stealing");

    const invalid = spawnSync(cli, ["render", "--patch", "saw", "--seconds", "0.001", "--out", "--json"],
        {cwd: dir, encoding: "utf8"});
    assert.equal(invalid.status, 1);
    assert.match(invalid.stderr, /incomplete option: --out/);
    console.log("CLI missing value rejected");

    assert.throws(() => wavPCM16({length: 0x40000000}), /RIFF size limit/);
    console.log("Oversized WAV rejected");

    const clipping = [Float32Array.of(-2, 0.5, NaN), Float32Array.of(2, -0.5, Infinity)];
    const pcm = new DataView(wavPCM16({length: 3, getChannelData: ch => clipping[ch]}));
    assert.deepEqual(Array.from({length: 6}, (_, i) => pcm.getInt16(44 + 2 * i, true)),
        [-32768, 32767, 16384, -16384, 0, 0]);
    console.log("WAV clipping and nonfinite sample handling passed");
} finally {
    rmSync(dir, {recursive: true, force: true});
}
